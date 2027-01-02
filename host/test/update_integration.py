"""host/update against a local server that cuts, stalls, lies and redirects, and against real package zips.

update_probe is the library's consumer. Nothing here leaves this PC.
"""
import argparse
import contextlib
import copy
import hashlib
import http.server
import json
import os
from pathlib import Path
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import channel_index
import ed25519
import package_record

PROBE = None
os.environ['DRIVELINK_COMMIT'] = 40 * '5'  # of the made-up records: a CI container's git can't read the checkout
DATA = bytes((i * 31 + i // 257) & 255 for i in range(300_000))
HALF = len(DATA) // 2


def sha(data):
    return hashlib.sha256(data).hexdigest()


class Handler(http.server.BaseHTTPRequestHandler):
    """Each path is one way to answer. `server.seen` has every request."""
    protocol_version = 'HTTP/1.1'

    def log_message(self, *_):
        pass

    def answer(self, status, body=b'', length=None, **headers):
        self.send_response(status)
        self.send_header('Content-Length', str(len(body) if length is None else length))
        for name, value in headers.items():
            self.send_header(name.replace('_', '-'), value)
        self.end_headers()
        self.wfile.write(body)

    def part(self, data, end=None):
        """The rest of `data` from the offset asked for, cut at `end`. Returns whether a part was asked for."""
        asked = self.headers.get('Range')
        start = int(asked.removeprefix('bytes=').removesuffix('-')) if asked else 0
        body = data[start:end]
        extra = {'Content_Range': f'bytes {start}-{len(data) - 1}/{len(data)}'} if asked else {}
        self.answer(206 if asked else 200, body, len(data) - start, **extra)
        if len(body) < len(data) - start:
            self.close_connection = True
        return bool(asked)

    def do_GET(self):
        with self.server.lock:
            self.server.seen.append((self.path, dict(self.headers)))
            count = sum(path == self.path for path, _ in self.server.seen)
        with contextlib.suppress(ConnectionError):
            getattr(self, 'get_' + self.path.strip('/').split('/')[0])(count)

    def get_ok(self, _):
        self.part(DATA)

    def get_cut(self, count):
        self.part(DATA, None if count > 2 else HALF + count * 1000)  # further each time, then whole

    def get_dead(self, _):
        self.part(DATA, 0 if self.headers.get('Range') else HALF)  # never further than half

    def get_norange(self, count):
        self.answer(200, DATA[:HALF] if count == 1 else DATA, len(DATA))
        self.close_connection = True

    def get_refuserange(self, count):
        if self.headers.get('Range'):
            self.answer(416)
        else:
            self.answer(200, DATA)

    def get_otherrange(self, _):
        self.answer(206, DATA[:10], Content_Range=f'bytes 0-9/{len(DATA)}')

    def get_stall(self, _):
        self.send_response(200)
        self.send_header('Content-Length', str(len(DATA)))
        self.end_headers()
        self.wfile.write(DATA[:1000])
        self.server.released.wait(20)

    def get_silent(self, _):
        self.server.released.wait(20)

    def get_slow(self, _):
        self.send_response(200)
        self.send_header('Content-Length', str(len(DATA)))
        self.end_headers()
        for at in range(0, len(DATA), 30_000):
            self.wfile.write(DATA[at:at + 30_000])
            time.sleep(.05)

    def get_long(self, _):
        self.answer(200, DATA + b'x')

    def get_endless(self, _):  # says no length
        self.send_response(200)
        self.send_header('Transfer-Encoding', 'chunked')
        self.end_headers()
        for _ in range(len(DATA) // 50_000 + 3):
            self.wfile.write(b'c350\r\n' + bytes(50_000) + b'\r\n')
        self.wfile.write(b'0\r\n\r\n')

    def get_short(self, _):
        self.answer(200, DATA[:-1])

    def get_wrong(self, _):
        self.answer(200, DATA[:-1] + b'!')

    def get_busy(self, count):
        self.answer(200, DATA) if count > 2 else self.answer(503)

    def get_missing(self, _):
        self.answer(404, b'<html>not here</html>')

    def get_redirect(self, _):
        self.answer(302, b'elsewhere', Location=self.server.targets[self.path])

    def get_file(self, _):
        first = self.server.first.get(self.path)
        body = first.pop(0) if first else self.server.files.get(self.path)
        self.answer(404) if body is None else self.answer(200, body)


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, tls=None):
        super().__init__(('127.0.0.1', 0), Handler)
        self.seen, self.files, self.targets = [], {}, {}
        self.first = {}  # path -> answers that come before the one of `files`
        self.lock, self.released = threading.Lock(), threading.Event()
        if tls:
            self.socket = tls.wrap_socket(self.socket, server_side=True)
        self.base = f'{"https" if tls else "http"}://127.0.0.1:{self.server_port}'
        threading.Thread(target=self.serve_forever, kwargs={'poll_interval': .02}, daemon=True).start()

    def handle_error(self, request, client_address):
        pass  # a client that goes away is part of the tests

    def requests(self, path):
        return [headers for seen, headers in self.seen if seen == path]

    def stop(self):
        self.released.set()
        self.shutdown()
        self.server_close()


def start(*arguments, **options):
    command = [PROBE]
    limits = {key: options.pop(key) for key in ('preexec_fn', 'restore_signals') if key in options}
    for name, value in options.items():
        command += [f'--{name.replace("_", "-")}', str(value)]
    return subprocess.Popen([*command, *map(str, arguments)], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            text=True, encoding='utf-8', **limits)


def finish(process):
    out, err = process.communicate(timeout=40)
    if process.returncode not in (0, 1):
        raise AssertionError(f'update_probe exited with {process.returncode}: {err}')
    return json.loads(out)


def probe(*arguments, **options):
    return finish(start(*arguments, **options))


class Case(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix='drivelink-update-')
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.cache = self.folder / 'cache'
        self.server = Server()
        self.addCleanup(self.server.stop)

    def fetch(self, path, data=DATA, **options):
        return probe('fetch', self.server.base + path, len(data), sha(data), self.cache, **options)

    def cached(self, data=DATA):
        path = self.cache / sha(data)
        return path.read_bytes() if path.exists() else None

    def part(self):
        return self.cache / (sha(DATA) + '.part')

    def assertCode(self, result, code):
        self.assertEqual(result.get('error'), code, result)


class DownloadTest(Case):
    def test_a_file_is_loaded_once(self):
        self.assertEqual(self.fetch('/ok')['read'], len(DATA))
        self.assertEqual(self.cached(), DATA)
        self.fetch('/ok')
        self.assertEqual(len(self.server.requests('/ok')), 1)
        self.assertFalse(self.part().exists())

    def test_nothing_names_the_user_or_the_version(self):
        self.fetch('/ok')
        headers = {name.lower(): value for name, value in self.server.requests('/ok')[0].items()}
        self.assertEqual(headers['user-agent'], 'DriveLink')
        self.assertLessEqual(set(headers), {'user-agent', 'host', 'accept', 'connection'})

    def test_a_cut_download_goes_on_where_it_stopped(self):
        self.fetch('/cut')
        self.assertEqual(self.cached(), DATA)
        self.assertEqual([headers.get('Range') for headers in self.server.requests('/cut')],
                         [None, f'bytes={HALF + 1000}-', f'bytes={HALF + 2000}-'])

    def test_a_dead_connection_ends_and_keeps_its_part(self):
        self.assertCode(self.fetch('/dead'), 'network')
        self.assertIsNone(self.cached())
        self.assertEqual(self.part().read_bytes(), DATA[:HALF])
        self.fetch('/ok')  # a later call goes on from there
        self.assertEqual(self.server.requests('/ok')[0].get('Range'), f'bytes={HALF}-')
        self.assertEqual(self.cached(), DATA)

    def test_servers_without_ranges(self):
        for path in ('/norange', '/refuserange'):
            with self.subTest(path):
                shutil.rmtree(self.cache, ignore_errors=True)
                if path == '/refuserange':
                    self.cache.mkdir()
                    self.part().write_bytes(DATA[:HALF])
                self.fetch(path)
                self.assertEqual(self.cached(), DATA)

    def test_a_part_of_another_file_is_loaded_again(self):
        self.cache.mkdir()
        self.part().write_bytes(b'x' * HALF)
        self.fetch('/ok')
        self.assertEqual(self.cached(), DATA)
        self.assertEqual(len(self.server.requests('/ok')), 2)
        # One that is already too long, too.
        (self.cache / sha(DATA)).unlink()
        self.part().write_bytes(b'x' * (len(DATA) + 1))
        self.fetch('/ok')
        self.assertEqual(self.cached(), DATA)

    def test_wrong_answers(self):
        for path, code in {'/long': 'too_large', '/endless': 'too_large', '/short': 'wrong_file', '/wrong': 'wrong_file',
                           '/missing': 'server'}.items():
            with self.subTest(path):
                self.assertCode(self.fetch(path), code)
                self.assertIsNone(self.cached())
        self.cache.mkdir(exist_ok=True)
        self.part().write_bytes(DATA[:HALF])
        self.assertCode(self.fetch('/otherrange'), 'network')
        self.assertIsNone(self.cached())

    def test_a_busy_server_gets_another_try(self):
        self.fetch('/busy')
        self.assertEqual(self.cached(), DATA)
        self.assertEqual(len(self.server.requests('/busy')), 3)

    def test_a_server_that_stops_sending(self):
        for path in ('/stall', '/silent'):
            with self.subTest(path):
                began = time.monotonic()
                self.assertCode(self.fetch(path, attempts=1, stall=1000, connect=1000), 'network')
                self.assertLess(time.monotonic() - began, 10)

    def test_cancel_keeps_the_part(self):
        began = time.monotonic()
        self.assertCode(self.fetch('/stall', cancel_at=1000), 'cancelled')
        self.assertLess(time.monotonic() - began, 10)
        self.assertIsNone(self.cached())
        self.assertEqual(self.part().read_bytes(), DATA[:1000])

    def test_redirects(self):
        targets = self.server.targets
        targets.update({'/redirect/path': '/ok', '/redirect/full': self.server.base + '/redirect/path',
                        '/redirect/loop': '/redirect/loop', '/redirect/plain': 'http://example.invalid/x',
                        '/redirect/file': 'file:///etc/passwd', '/redirect/none': ''})
        self.fetch('/redirect/full')
        self.assertEqual(self.cached(), DATA)
        for path, code in {'loop': 'network', 'plain': 'address', 'file': 'address', 'none': 'address'}.items():
            with self.subTest(path):
                self.assertCode(probe('get', f'{self.server.base}/redirect/{path}', 100), code)

    def test_plain_http_is_refused_without_the_option(self):
        self.assertCode(self.fetch('/ok', http=0), 'address')
        self.assertEqual(self.server.seen, [])

    def test_no_server(self):
        self.server.stop()
        self.assertCode(self.fetch('/ok', attempts=1, connect=2000, stall=2000), 'network')

    @unittest.skipUnless(shutil.which('openssl'), 'needs openssl for a certificate')
    def test_a_certificate_that_nobody_trusts(self):
        key, certificate = self.folder / 'key.pem', self.folder / 'certificate.pem'
        config = self.folder / 'openssl.cnf'
        config.write_text('[req]\ndistinguished_name=name\nx509_extensions=ext\nprompt=no\n[name]\nCN=127.0.0.1\n'
                          '[ext]\nsubjectAltName=IP:127.0.0.1\n')
        subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '2', '-config', config,
                        '-keyout', key, '-out', certificate], check=True, capture_output=True)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = ssl.TLSVersion.TLSv1_2
        context.load_cert_chain(certificate, key)
        server = Server(context)
        self.addCleanup(server.stop)
        result = probe('get', server.base + '/ok', len(DATA))
        self.assertCode(result, 'network')
        self.assertIn('certificate', result['text'])  # not just any failure of the connection
        self.assertEqual(server.seen, [])


class CacheTest(Case):
    def test_a_changed_file_is_not_used(self):
        self.fetch('/ok')
        path = self.cache / sha(DATA)
        for changed in (DATA[:-1] + b'!', DATA[:-1], b''):
            path.write_bytes(changed)
            self.fetch('/ok')
            self.assertEqual(self.cached(), DATA)
        self.assertEqual(len(self.server.requests('/ok')), 4)

    def test_two_programs_load_a_file_once(self):
        arguments = ('fetch', self.server.base + '/slow', len(DATA), sha(DATA), self.cache)
        for process in [start(*arguments) for _ in range(3)]:
            self.assertEqual(finish(process).get('read'), len(DATA))
        self.assertEqual(len(self.server.requests('/slow')), 1)

    def test_a_full_disk(self):
        self.assertCode(self.fetch('/ok', free=1_000_000), 'storage')
        self.assertEqual(self.server.seen, [])

    @unittest.skipUnless(sys.platform.startswith('linux'), 'a limit on the size of files needs Linux')
    def test_a_write_that_fails(self):
        import resource

        def limit():
            resource.setrlimit(resource.RLIMIT_FSIZE, (100_000, 100_000))
        # Python ignores SIGXFSZ, and the probe inherits that: the write fails as on a full disk.
        self.assertCode(self.fetch('/ok', preexec_fn=limit, restore_signals=False), 'storage')
        self.assertIsNone(self.cached())

    def test_the_files_used_longest_ago_go_first(self):
        self.cache.mkdir()
        files = []
        for age in (5, 4, 3, 0):  # hours
            path = self.cache / sha(str(age).encode())
            path.write_bytes(bytes(100_000))
            os.utime(path, (time.time() - age * 3600 - 60,) * 2)
            files.append(path)
        self.fetch('/ok', limit=450_000)
        self.assertEqual([path.exists() for path in files], [False, False, False, True])
        self.assertEqual(self.cached(), DATA)
        # What was used in the last hour stays, also above the limit.
        self.fetch('/file', data=self.small())
        self.fetch('/file', data=self.small(), limit=1)
        self.assertTrue(files[3].exists())

    def small(self):
        self.server.files['/file'] = b'small'
        return b'small'


class IndexTest(Case):
    def setUp(self):
        super().setUp()
        self.keys = self.folder / 'keys.json'
        self.keys.write_text(json.dumps(channel_index.vector_keys()))
        self.state = self.folder / 'state'
        vector = json.loads((channel_index.VECTORS / 'main.json').read_text(encoding='utf-8'))
        self.list = json.loads(vector['payload'])

    def publish(self, sequence, key='main'):
        text = json.dumps({**self.list, 'sequence': sequence})
        secret = channel_index.SECRETS[key]
        self.server.files['/file'] = channel_index.envelope(text, ed25519.public_key(secret),
                                                            ed25519.sign(secret, text.encode()))

    def refresh(self, path='/file'):
        return probe('refresh', 'main', self.server.base + path, self.state, self.keys)

    def last(self):
        return probe('last', 'main', self.state, self.keys)['sequence']

    def test_the_last_good_index_stays(self):
        self.assertIsNone(self.last())
        self.publish(7)
        self.assertEqual(self.refresh()['versions'], 2)
        self.publish(6)
        self.assertCode(self.refresh(), 'sequence')
        self.assertCode(self.refresh('/missing'), 'server')
        self.server.files['/file'] = b'<html>sign in to this network</html>'
        self.assertCode(self.refresh(), 'envelope')
        self.assertEqual(self.last(), 7)
        self.publish(8)
        self.refresh()
        self.server.stop()  # offline
        self.assertEqual(self.last(), 8)

    def test_the_spare_key_retires_the_current_one(self):
        self.publish(7)
        self.refresh()
        self.publish(8, 'main spare')
        self.assertTrue(self.refresh()['spare_key'])
        self.publish(9)
        self.assertCode(self.refresh(), 'old_key')
        self.assertEqual(self.last(), 8)

    def test_an_index_that_is_too_large(self):
        self.server.files['/file'] = b' ' * (channel_index.MAX_BYTES + 1)
        self.assertCode(self.refresh(), 'too_large')


def record_of(name, role, mcu, board, methods, files, **extra):
    return package_record.firmware('0.3.3', image=name, role=role, mcu_name=mcu, boards=[board], methods=methods,
                                   description='A test package', files=files, **extra)


class PackageTest(Case):
    """Packages as tools/firmware_package.py writes them, one for each kind of controller."""

    CONTROLLERS = {
        'esp32s3': (('main', 'esp32s3', 'esp32s3_devkit', ['serial_rom', 'ota']), {'needs': {'flash_mb': 4}},
                    [('drivelink-bootloader.bin', 'bootloader', 0), ('drivelink-app.bin', 'app', 0x20000)]),
        'stm32h723': (('main', 'stm32h723', 'weact_mini_stm32h723', ['dfu', 'ota']), {'needs': {'loader_boot_abi': 1}},
                      [('loader.bin', 'loader', 0x08000000), ('app.bin', 'app', 0x08020000)]),
        'f411_spi': (('aux', 'stm32f411', 'weact_blackpill_f411_aux_spi', ['dfu', 'aux_update', 'aux_recover']),
                     {'bus': {'type': 'spi'}},
                     [('bootloader.bin', 'bootloader', 0x08000000), ('record.bin', 'record', 0x08008000),
                      ('app.bin', 'app', 0x08010000)]),
        's3aux_i2c': (('aux', 'esp32s3', 'esp32s3_aux_devkit_i2c', ['serial_rom']),
                      {'bus': {'type': 'i2c', 'clock_hz': 400000}}, [('aux.bin', 'app', 0x10000)]),
    }

    def package(self, name='stm32h723'):
        """(record, {file name: bytes}) of a made-up package."""
        target, extra, entries = self.CONTROLLERS[name]
        folder = self.folder / name
        folder.mkdir(exist_ok=True)
        files = []
        for file, role, address in entries:
            (folder / file).write_bytes(DATA[:20_000 + len(file)])
            files.append(package_record.file_entry(folder / file, role, address))
        record = record_of(name, *target, files, **extra)
        self.assertEqual(package_record.problems(record, folder), [])
        content = {file: (folder / file).read_bytes() for file, _, _ in entries}
        return record, {**content, 'package.json': json.dumps(record).encode(), 'LICENSE.txt': b'...'}

    def zip(self, files, *, method=zipfile.ZIP_DEFLATED):
        path = self.folder / 'package.zip'
        with zipfile.ZipFile(path, 'w', method) as archive:
            for name, data in files:
                archive.writestr(name, data)
        return path

    def test_a_package_of_every_controller(self):
        for name in self.CONTROLLERS:
            for method in (zipfile.ZIP_DEFLATED, zipfile.ZIP_STORED):
                with self.subTest(name, method=method):
                    record, files = self.package(name)
                    result = probe('package', self.zip(files.items(), method=method))
                    self.assertEqual(result, {'name': name, 'files': {
                        file['name']: file['size'] for file in record['files']}})

    def test_the_record_must_be_the_one_of_the_index(self):
        record, files = self.package()
        path, expected = self.zip(files.items()), self.folder / 'expected.json'
        expected.write_text(json.dumps(record))
        self.assertEqual(probe('package', path, expected)['name'], 'stm32h723')
        expected.write_text(json.dumps({**record, 'built': '2020-01-01T00:00:00Z'}))
        self.assertCode(probe('package', path, expected), 'package')

    def test_damaged_and_hostile_zips(self):
        record, files = self.package()
        app = record['files'][1]

        def with_file(**changes):
            changed = copy.deepcopy(record)
            changed['files'][1].update(changes)
            return {**files, 'package.json': json.dumps(changed).encode()}.items()

        def raw(change):
            data = bytearray(self.zip(files.items(), method=zipfile.ZIP_STORED).read_bytes())
            return change(data)
        cases = {
            'no zip': b'not a zip',
            'empty': b'',
            'no record': self.zip([item for item in files.items() if item[0] != 'package.json']).read_bytes(),
            'a file is missing': self.zip([item for item in files.items() if item[0] != 'app.bin']).read_bytes(),
            'a file has another size': self.zip({**files, 'app.bin': DATA[:100]}.items()).read_bytes(),
            'a file has other bytes': self.zip({**files, 'app.bin': b'!' * app['size']}.items()).read_bytes(),
            'its files unpack to gigabytes': self.zip(with_file(size=0xffffffff, address='0x08020000')).read_bytes(),
            'a record of a megabyte': self.zip({**files, 'package.json': b' ' * 1_000_000}.items()).read_bytes(),
            'too many files': self.zip([*files.items(), *((f'{i}.txt', b'') for i in range(80))]).read_bytes(),
            'cut': raw(lambda data: data[:-30]),
            'changed in the middle': raw(lambda data: data[:500] + bytes([data[500] ^ 1]) + data[501:]),
        }
        with self.assertWarns(UserWarning):  # zipfile's own, about the name
            cases['a file is there twice'] = self.zip([*files.items(), ('app.bin', DATA[:app['size']])]).read_bytes()
        for name, data in cases.items():
            with self.subTest(name):
                path = self.folder / 'bad.zip'
                path.write_bytes(data)
                self.assertCode(probe('package', path), 'package')

    def test_a_name_outside_the_package_goes_nowhere(self):
        _, files = self.package()
        result = probe('package', self.zip([*files.items(), ('../evil.bin', b'x')]))
        self.assertEqual(set(result['files']), {'app.bin', 'loader.bin'})
        self.assertFalse((self.folder.parent / 'evil.bin').exists())

    def test_records_are_read_as_the_python_tool_reads_them(self):
        """Each record gets the same verdict from both readers: right, wrong, or in need of a newer DriveLink."""
        main, _ = self.package('esp32s3')
        aux, _ = self.package('f411_spi')
        app = package_record.app('0.3.3', system='ubuntu', release='24.04', arch='arm64', files=[
            {'name': 'a.deb', 'role': 'deb', 'size': 5, 'sha256': 64 * 'a'}])
        records = [main, aux, app]

        def changed(record, change):
            record = copy.deepcopy(record)
            change(record)
            records.append(record)
        for record in (main, aux, app):
            for field in record:
                changed(record, lambda r, f=field: r.pop(f))
                changed(record, lambda r, f=field: r.update({f: None}))
                changed(record, lambda r, f=field: r.update({f: {'x': 1}}))
            for fields in ({'schema': '1'}, {'schema': '1.9'}, {'schema': '1.9', 'new': 1}, {'schema': '2.0'}, {'schema': '01.0'},
                           {'new': 1}, {'kind': 'app'}, {'kind': 'firmware'}, {'name': 'other'}, {'channel': 'main'},
                           {'commit': 40 * 'A'}, {'built': '2027-01-01'}, {'public': {'allowed': False}},
                           {'public': {'allowed': False, 'reason': ''}}, {'public': {'allowed': 1}}, {'files': []},
                           {'version': '0.3.3+g0000000', 'channel': 'dev'}, {'version': '0.3.3+g12', 'channel': 'dev'},
                           {'version': '0.3.3+g12+g0000000', 'channel': 'dev'},
                           {'version': '0.3.3-main.5+g0000000', 'channel': 'main', 'commit': 40 * '0'},
                           {'version': 40 * '1'}, {'methods': ['serial_rom', 'serial_rom']}, {'methods': ['can']},
                           {'schema': '1.9', 'methods': ['can']}, {'methods': ['aux_update']}, {'methods': ['ota']}):
                changed(record, lambda r, f=fields: r.update(f))
            for fields in ({'size': 0}, {'size': -1}, {'size': 2**32}, {'size': 2**70}, {'size': 1.0}, {'size': True},
                           {'name': '../x'}, {'name': 'x' * 255}, {'name': 'x' * 256}, {'name': 'µ'}, {'sha256': 64 * 'g'},
                           {'sha256': 63 * 'a'}, {'address': '0x0'}, {'address': '0xffffffff'}, {'role': 'other'}):
                changed(record, lambda r, f=fields: r['files'][0].update(f))
            changed(record, lambda r: r['files'].append(r['files'][0]))
            changed(record, lambda r: r['files'].append({**r['files'][0], 'name': 'z'}))
            changed(record, lambda r: r['files'].append({**r['files'][0], 'name': 'z', 'role': 'merged'}))
            changed(record, lambda r: r['target'].update(image='other'))
            changed(record, lambda r: r['target'].update(image='µ'))
            changed(record, lambda r: r['target'].pop('bus', None))
            changed(record, lambda r: r['target'].update(role='aux'))
            changed(record, lambda r: r['target'].update(os='windows'))
            changed(record, lambda r: r['speaks'].update(core=256))
            changed(record, lambda r: r['speaks'].pop('aux_link'))
            changed(record, lambda r: r['speaks'].pop('core', None))
        changed(main, lambda r: r['needs'].update(psram='other'))
        changed(main, lambda r: r['stores']['layout'].update(reads=[]))
        changed(main, lambda r: r['stores']['layout'].update(reads=[2, 2]))

        def verdict(record):
            schema = record.get('schema')
            if isinstance(schema, str) and schema.split('.')[0] != '1':
                return 'newer'
            if package_record.schema_problems(record):
                return 'newer' if package_record.is_later_minor(schema, package_record.SCHEMA_VERSION) else 'record'
            return 'record' if package_record.problems(record) else 'ok'
        texts = self.folder / 'records.json'
        texts.write_text(json.dumps([json.dumps(record) for record in records]), encoding='utf-8')
        results = probe('records', texts)['results']
        expected = [verdict(record) for record in records]
        self.assertGreater(min(expected.count(name) for name in ('ok', 'record', 'newer')), 5)
        for record, result, should in zip(records, results, expected, strict=True):
            self.assertEqual(result, should, json.dumps(record))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--probe', required=True)
    args, rest = parser.parse_known_args()
    PROBE = args.probe
    unittest.main(argv=[sys.argv[0], *rest])
