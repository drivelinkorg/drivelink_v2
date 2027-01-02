"""Updates of DriveLink on Ubuntu, with the real dpkg, apt and polkit (host/update/README.md, "On Ubuntu").

    sudo python3 host/test/ubuntu_update_smoke.py --debs build/deb --programs <folder>

Run as root in a clean ubuntu:26.04 or ubuntu:24.04 container (CI's linux-install job). Never on a development machine: it
installs and purges packages, adds an apt source and a user, and replaces systemctl.

--debs has this release's drivelink-cli and drivelink-agent. --programs has drivelink-cli-test and
drivelink-update-helper-test, which take the published test keys and a server on 127.0.0.1 and are never packaged.

The packages are relabelled as versions of both channels, and two made-up packages stand for the ROS ones. A signed index
for each channel and a signed apt repository come from this PC. Everything else is as on a user's PC: the packages' scripts
and polkit actions, apt with its preferences, and the password prompt in a terminal. Each installation replaces the
helper by the packaged one, so the one for tests is put back after it.
"""
import argparse
import contextlib
import functools
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import pty
import pwd
import re
import select
import shutil
import signal
import socket
import ssl
import subprocess
import sys
import tempfile
import termios
import threading
import time
from urllib.parse import quote

sys.path[:0] = [str(Path(__file__).resolve().parent), str(Path(__file__).resolve().parents[2] / 'tools')]
import channel_index
import ed25519
import package_record
from installed_packages_smoke import ACTIVE, ENV, STUB, Fail, calls, expect, find, installed_version, service_calls, sh, stub_off, stub_on

MAIN = ['0.3.3-main.1+g1111111', '0.3.3-main.2+g2222222', '0.3.3-main.3+g3333333']
OLD, NEW, NEWEST = MAIN
RELEASE = '0.3.2'
ROS = 'ros-test-drivelink', 'ros-test-drivelink-protocol'  # the first needs the second
HELPER = Path('/usr/libexec/drivelink-update-helper')
CLI = Path('/usr/bin/drivelink-cli-test')  # a copy that can update itself lies in /usr/bin
STATE = Path('/var/lib/drivelink/update')
SOURCE = Path('/etc/apt/sources.list.d/drivelink.sources')
BLOCK = Path('/etc/apt/preferences.d/drivelink-version-left')
CONF = Path('/etc/drivelink/agent.json')
USER, PASSWORD = 'tester', 'a password for this container'
SITE = 'drivelinkorg.github.io'  # of the apt repository, as host/update/src/debian.hpp has it
FILES = 'https://test.invalid'  # drivelink-cli-test gets these from this PC


def passed(text):
    print(f'PASS {text}', flush=True)


def os_release():
    return dict(line.split('=', 1) for line in Path('/etc/os-release').read_text('utf-8').replace('"', '').splitlines() if '=' in line)


class Publisher:
    """The server with the indexes, the packages and the apt repository."""

    def __init__(self, folder, cli, agent):
        self.folder = folder
        self.release = os_release()
        self.arch = sh('dpkg', '--print-architecture').stdout.strip()
        self.sequence = 0
        self.debs = {full: self.make(full, [cli, agent]) for full in (*MAIN, RELEASE)}
        sh('gpg', '--batch', '--passphrase', '', '--quick-gen-key', 'DriveLink test', 'ed25519', 'sign')
        self.key = sh('gpg', '--armor', '--export').stdout
        handler = functools.partial(SimpleHTTPRequestHandler, directory=folder)
        SimpleHTTPRequestHandler.log_message = lambda *_: None
        SimpleHTTPRequestHandler.protocol_version = 'HTTP/1.1'  # apt wants an orderly end of a TLS connection
        self.server = ThreadingHTTPServer(('127.0.0.1', 0), handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.base = f'http://127.0.0.1:{self.server.server_port}'
        self.serve_apt()

    def serve_apt(self):
        """The repository at its real address, which this container takes for its own."""
        certificate, key = self.folder / 'certificate.pem', self.folder / 'key.pem'
        sh('openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:prime256v1', '-nodes', '-days', '2',
           '-subj', f'/CN={SITE}', '-addext', f'subjectAltName=DNS:{SITE}', '-keyout', key, '-out', certificate)
        certificate.chmod(0o644)
        Path('/etc/apt/apt.conf.d/99drivelink-test').write_text(f'Acquire::https::{SITE}::CaInfo "{certificate}";\n', 'utf-8')
        with Path('/etc/hosts').open('a', encoding='utf-8') as hosts:
            hosts.write(f'127.0.0.1 {SITE}\n')
        server = ThreadingHTTPServer(('127.0.0.1', 443), functools.partial(SimpleHTTPRequestHandler, directory=self.folder / 'site'))
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = ssl.TLSVersion.TLSv1_2
        context.load_cert_chain(certificate, key)
        server.socket = context.wrap_socket(server.socket, server_side=True)
        threading.Thread(target=server.serve_forever, daemon=True).start()

    def package_version(self, full):
        return f'{full.replace("-", "~")}~ubuntu{self.release["VERSION_ID"]}'

    def make(self, full, debs):
        out = self.folder / 'files' / full
        out.mkdir(parents=True)
        wanted = self.package_version(full)
        for deb in debs:
            root = self.folder / 'relabel'
            sh('dpkg-deb', '-R', deb, root)
            control = (root / 'DEBIAN/control').read_text('utf-8')
            old = re.search(r'^Version: (.+)$', control, re.M)[1]
            for path in (root / 'DEBIAN').iterdir():
                if path.name != 'md5sums':
                    path.write_text(path.read_text('utf-8').replace(old, wanted), 'utf-8')
            self.build(root, out)
        for name, depends in zip(ROS, (f'{ROS[1]} (= {wanted})', 'libc6'), strict=True):
            root = self.folder / 'relabel'
            (root / 'DEBIAN').mkdir(parents=True)
            (root / 'DEBIAN/control').write_text(
                f'Package: {name}\nVersion: {wanted}\nArchitecture: {self.arch}\nMaintainer: Test <test@example.org>\n'
                f'Depends: {depends}\nDescription: stands for a ROS package\n', 'utf-8')
            self.build(root, out)
        return sorted(out.glob('*.deb'))

    def build(self, root, out):
        sh('dpkg-deb', '--root-owner-group', '-Zgzip', '-z1', '-b', root, out)
        shutil.rmtree(root)

    def entry(self, full, without_ros):
        debs = [deb for deb in self.debs[full] if not deb.name.startswith('ros-')]
        os.environ['DRIVELINK_COMMIT'] = (full.partition('+g')[2] + 40 * '0')[:40]  # for the record
        record = package_record.app(full, system='ubuntu', release=self.release['VERSION_ID'], arch=self.arch,
                                    files=[package_record.file_entry(deb, 'deb') for deb in debs])

        def download(deb):
            entry = package_record.file_entry(deb, 'deb')
            entry.pop('role')
            return {**entry, 'url': f'{FILES}/files/{quote(full)}/{quote(deb.name)}'}
        entry = {'version': full, 'commit': record['commit'], 'published': '2027-01-01T12:00:00Z', 'changelog': f'- {full}',
                 'packages': [{'record': record, 'downloads': [download(deb) for deb in debs]}]}
        return entry if without_ros else {**entry, 'ros': [download(deb) for deb in self.debs[full] if deb.name.startswith('ros-')]}

    def publish(self, channel, *versions, without_ros=False):
        """An index with these versions, newest first, and an apt suite with the first one."""
        self.sequence += 1
        text = json.dumps({'schema': channel_index.SCHEMA_VERSION, 'channel': channel, 'sequence': self.sequence,
                           'published': '2027-01-01T12:00:00Z', 'versions': [self.entry(full, without_ros) for full in versions]})
        secret = channel_index.SECRETS[channel]
        data = channel_index.envelope(text, ed25519.public_key(secret), ed25519.sign(secret, text.encode('utf-8')))
        channel_index.read(data, channel, channel_index.vector_keys())
        (self.folder / f'{channel}.json').write_bytes(data)
        suite = self.release['VERSION_CODENAME'] + ('-main' if channel == 'main' else '')
        root = self.folder / 'site/drivelink_v2'
        pool = root / 'pool' / channel
        shutil.rmtree(pool, ignore_errors=True)
        shutil.copytree(self.folder / 'files' / versions[0], pool)
        lists = root / 'dists' / suite / f'main/binary-{self.arch}'
        lists.mkdir(parents=True, exist_ok=True)
        run = functools.partial(subprocess.run, cwd=root, check=True, capture_output=True, text=True)
        (lists / 'Packages').write_text(run(['apt-ftparchive', 'packages', f'pool/{channel}']).stdout, 'utf-8')
        top = lists.parents[1]
        for stale in ('Release', 'InRelease'):
            (top / stale).unlink(missing_ok=True)
        options = [f'-oAPT::FTPArchive::Release::{key}={value}' for key, value in
                   (('Suite', suite), ('Codename', suite), ('Components', 'main'), ('Architectures', self.arch))]
        (top / 'Release').write_text(run(['apt-ftparchive', *options, 'release', f'dists/{suite}']).stdout, 'utf-8')
        sh('gpg', '--batch', '--clearsign', '-o', top / 'InRelease', top / 'Release')


class Pc:
    """This container as a user's PC."""

    def __init__(self, publisher, programs, work):
        self.publisher, self.helper = publisher, programs / 'drivelink-update-helper-test'
        shutil.copy(programs / 'drivelink-cli-test', CLI)
        CLI.chmod(0o755)
        settings = Path('/etc/drivelink-update-test')
        settings.mkdir()
        keys = work / 'keys.json'
        keys.write_text(json.dumps(channel_index.vector_keys()), 'utf-8')
        shutil.copy(keys, settings)
        for name in ('release.asc', 'main.asc'):
            (settings / name).write_text(publisher.key, 'utf-8')
        self.env = {**ENV, 'DRIVELINK_TEST_INDEX': publisher.base, 'DRIVELINK_TEST_KEYS': str(settings / 'keys.json'),
                    'DRIVELINK_TEST_PLAIN_HTTP': '1', 'DRIVELINK_TEST_FOLDER': str(work / 'root')}

    def test_helper(self):
        shutil.copy(self.helper, HELPER)
        HELPER.chmod(0o755)

    def app(self, *words):
        """`drivelink-cli app ...` as root, which needs no password."""
        self.test_helper()
        done = subprocess.run([CLI, '--json', 'app', *words], capture_output=True, text=True, env=self.env, timeout=300)
        return self.result(done.stdout, done.stderr)

    @staticmethod
    def result(out, err=''):
        lines = [line for line in out.splitlines() if line.startswith('{')]
        expect(lines, 'the CLI printed its result', out=out, err=err)
        result = json.loads(lines[-1])
        return result['data'] if result.get('ok') and 'data' in result else result

    def has(self, full, *packages):
        for package in packages or ('drivelink-cli', 'drivelink-agent'):
            expect(installed_version(package) == f'{self.publisher.package_version(full)} installed', f'{package} is {full}',
                   installed=installed_version(package))

    def suite(self):
        found = re.search(r'^Suites: (.+)$', SOURCE.read_text('utf-8'), re.M) if SOURCE.exists() else None
        return found[1].removeprefix(self.publisher.release['VERSION_CODENAME']) or 'release' if found else None

    def candidate(self):
        return re.search(r'Candidate: (\S+)', sh('apt-cache', 'policy', 'drivelink-cli').stdout)[1]


def updates(pc):
    """Forward, back, past the version that was left, and to the other channel and back."""
    publisher = pc.publisher
    version = publisher.package_version
    sh('apt-get', 'install', '-y', '--no-install-recommends', *publisher.debs[OLD])
    changed = json.dumps({**json.loads(CONF.read_text('utf-8')), 'port': 47621})
    CONF.write_text(changed, 'utf-8')
    ACTIVE.touch()
    calls()

    publisher.publish('main', NEW, OLD)
    state = pc.app('check', '--channel', 'main')
    expect((state['can_update'], state['available']['version'], state['apt_source']['channel'], state['previous']) ==
           (True, NEW, None, None), 'the newest version is offered', state=state)
    asked = pc.app('update', '--channel', 'main')
    expect(asked['code'] == 'needs_yes' and "apt source to the channel main" in asked['error'], 'the question names the source', got=asked)
    done = pc.app('update', '--channel', 'main', '--yes')
    expect(done.get('done') is True and 'systemctl restart drivelink-agent' in done.get('next', ''), 'it was installed', got=done)
    pc.has(NEW, 'drivelink-cli', 'drivelink-agent', *ROS)
    expect(service_calls(calls()) == [], 'nobody restarts the agent')
    expect(CONF.read_text('utf-8') == changed, "the agent's configuration stays")
    expect(pc.suite() == '-main' and not BLOCK.exists() and not (STATE / 'incoming').exists(), 'the source is set', suite=pc.suite())
    expect(pc.candidate() == version(NEW) and SITE in sh('apt-cache', 'policy', 'drivelink-cli').stdout,
           'apt trusts the source', policy=sh('apt-cache', 'policy', 'drivelink-cli').stdout)
    passed('an update replaces all packages at once, sets the source and leaves the agent alone')

    expect(pc.app('check')['previous'] == OLD, 'the version before is known')
    done = pc.app('rollback', '--yes')
    expect(done.get('to') == OLD and done.get('done') is True, 'it went back', got=done)
    pc.has(OLD, 'drivelink-cli', 'drivelink-agent', *ROS)
    sh('apt-get', 'upgrade', '-y')
    pc.has(OLD)
    expect(pc.app('check')['previous'] is None, 'there is no second step back')
    publisher.publish('main', NEWEST, NEW, OLD)
    sh('apt-get', 'update')
    sh('apt-get', 'upgrade', '-y')
    pc.has(NEWEST, 'drivelink-cli', 'drivelink-agent', *ROS)
    passed('apt keeps away from the version that was left, and installs the next one')

    expect(pc.app('check')['previous'] == OLD, "the version before an upgrade by apt is known")
    expect(pc.app('rollback', '--yes').get('done') is True, 'it goes back from an upgrade by apt')
    pc.has(OLD)
    publisher.publish('release', RELEASE)
    done = pc.app('update', '--channel', 'release', '--yes')
    expect(done.get('to') == RELEASE, 'an older release is installed when it is asked for', got=done)
    pc.has(RELEASE, 'drivelink-cli', 'drivelink-agent', *ROS)
    expect(pc.suite() == 'release' and not BLOCK.exists(), 'the source is the one of the release', suite=pc.suite())
    expect(pc.app('source', 'main')['apt_source']['channel'] == 'main' and pc.candidate() == version(NEWEST), 'the source alone')
    pc.has(RELEASE)
    passed('another channel, and the source alone')


def refusals(pc):
    """Nothing changes. What the helper refuses of a list or a file is in test_update_ubuntu.cpp."""
    before = SOURCE.read_text('utf-8')
    update = 'update', '--channel', 'main', '--yes'
    pc.publisher.publish('main', NEWEST, without_ros=True)
    expect(pc.app('check', '--channel', 'main')['available'] is None, 'a version without a list of its ROS packages is not offered')
    pc.publisher.publish('main', NEWEST, NEW)

    other = Path('/etc/apt/sources.list.d/mine.list')
    other.write_text('deb https://drivelinkorg.github.io/drivelink_v2 noble main\n', 'utf-8')
    refused = pc.app(*update)
    expect(refused.get('code') == 'apt_source' and str(other) in refused['error'], 'another file with our source is named', got=refused)
    other.unlink()

    # The packaged helper knows only DriveLink's own keys.
    root = pc.publisher.folder / 'shipped'
    sh('dpkg-deb', '-x', find(pc.publisher.folder / 'files' / NEW, 'drivelink-cli'), root)
    data = (pc.publisher.folder / 'main.json').read_bytes()
    done = subprocess.run([root / HELPER.relative_to('/'), 'install', NEWEST], input=b'index %d\n' % len(data) + data + b'end\n',
                          capture_output=True, timeout=60)
    expect(pc.result(done.stdout.decode()).get('code') == 'unknown_key', 'the packaged helper refuses the keys of a test', out=done.stdout)
    done = subprocess.run([root / HELPER.relative_to('/'), 'install', NEWEST], capture_output=True, timeout=60, user=USER)
    expect(pc.result(done.stdout.decode()).get('code') == 'denied', 'the helper needs the administrator', out=done.stdout)

    # Ctrl+C reaches the helper too. It ends with its input and leaves nothing behind.
    pc.test_helper()
    helper = subprocess.Popen([HELPER, 'install', NEWEST], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    expect(b'ready' in helper.stdout.readline(), 'the helper is ready')
    helper.stdin.write(b'index %d\n' % len(data) + data[:10])
    helper.stdin.flush()
    helper.send_signal(signal.SIGINT)
    out, _ = helper.communicate(timeout=30)
    expect(pc.result(out.decode()).get('code') == 'cancelled' and not (STATE / 'incoming').exists(), 'it was stopped', out=out)

    hold = sh('apt-mark', 'hold', 'drivelink-agent')
    refused = pc.app(*update)
    expect(refused.get('code') == 'apt' and 'held' in refused['error'].lower(), 'what apt said is shown', got=refused, hold=hold.stdout)
    sh('apt-mark', 'unhold', 'drivelink-agent')
    pc.has(RELEASE, 'drivelink-cli', 'drivelink-agent', *ROS)
    expect(SOURCE.read_text('utf-8') == before, "apt's source is as before")
    passed('refusals change nothing')


@contextlib.contextmanager
def polkit():
    """The parts of polkit that systemd starts on a PC."""
    Path('/run/dbus').mkdir(exist_ok=True)
    processes = [subprocess.Popen(['dbus-daemon', '--system', '--nofork', '--nopidfile'], stderr=subprocess.DEVNULL)]
    until(lambda: Path('/run/dbus/system_bus_socket').exists(), 'the system bus')
    processes.append(subprocess.Popen(['/usr/lib/polkit-1/polkitd', '--no-debug'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
    until(lambda: 'PolicyKit1' in sh('dbus-send', '--system', '--print-reply', '--dest=org.freedesktop.DBus', '/',
                                     'org.freedesktop.DBus.ListNames', check=False).stdout, 'polkitd')
    # From 26.04 on the checker of passwords isn't setuid: a socket unit starts it for each connection.
    server = None
    if Path('/usr/lib/systemd/system/polkit-agent-helper.socket').exists():
        Path('/run/polkit').mkdir(exist_ok=True)
        server = socket.socket(socket.AF_UNIX)
        server.bind('/run/polkit/agent-helper.socket')
        shutil.chown('/run/polkit/agent-helper.socket', USER)
        server.listen()

        def serve():
            with contextlib.suppress(OSError):
                while True:
                    connection, _ = server.accept()
                    with connection:
                        subprocess.Popen(['/usr/lib/polkit-1/polkit-agent-helper-1', '--socket-activated'], stdin=connection, stdout=connection)
        threading.Thread(target=serve, daemon=True).start()
    try:
        yield
    finally:
        if server:
            server.close()
        for process in reversed(processes):
            process.terminate()
            process.wait(10)


def until(condition, what, seconds=20):
    end = time.monotonic() + seconds
    while not condition():
        expect(time.monotonic() < end, f'waited {seconds} s for {what}')
        time.sleep(0.05)


def at_terminal(pc, work, answer, *words):
    """`drivelink-cli app ...` as a user with a terminal. `answer` is typed at the password prompt. DISPLAY is set and there is no
    desktop, as with ssh -X."""
    pc.test_helper()
    user = pwd.getpwnam(USER)
    out = work / 'out.json'
    process, terminal = pty.fork()
    if process == 0:
        os.initgroups(USER, user.pw_gid)
        os.setgid(user.pw_gid)
        os.setuid(user.pw_uid)
        os.dup2(os.open(user.pw_dir + '/out.json', os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), 1)
        os.execve(CLI, [CLI, '--json', 'app', *words], {**pc.env, 'HOME': user.pw_dir, 'USER': USER, 'DRIVELINK_TEST_FOLDER': user.pw_dir + '/dl',
                                                        'DISPLAY': ':0'})
    seen, typed, end = '', False, time.monotonic() + 120
    while time.monotonic() < end:
        if select.select([terminal], [], [], 0.2)[0]:
            try:
                seen += os.read(terminal, 4096).decode('utf-8', 'replace')
            except OSError:  # the terminal's last program ended
                break
        if not typed and re.search(r'password: *$', seen, re.I):
            typed = True
            if answer is None:
                os.kill(process, signal.SIGINT)
            else:
                os.write(terminal, answer.encode() + b'\n')
    else:
        os.kill(process, signal.SIGKILL)
    os.waitpid(process, 0)
    echo = termios.tcgetattr(terminal)[3] & termios.ECHO
    os.close(terminal)
    expect(echo, 'the terminal shows again what is typed')
    shutil.copy(user.pw_dir + '/out.json', out)
    expect(typed, 'polkit asked for a password in the terminal', seen=seen)
    return pc.result(out.read_text('utf-8'), seen), seen


def passwords(pc, work):
    subprocess.run(['chpasswd'], input=f'{USER}:{PASSWORD}\n', text=True, check=True)
    sh('gpasswd', '-d', 'ubuntu', 'sudo', check=False)  # with two administrators polkit asks first which one
    with polkit():
        refused, seen = at_terminal(pc, work, 'wrong', 'update', '--channel', 'main', '--yes')
        expect(refused.get('code') == 'denied', 'a wrong password changes nothing', got=refused, seen=seen)
        expect('install another version of DriveLink' in seen, 'the prompt says what it is for', seen=seen)
        stopped, seen = at_terminal(pc, work, None, 'update', '--channel', 'main', '--yes')
        expect(stopped.get('code') in ('cancelled', 'denied'), 'Ctrl+C at the prompt ends it', got=stopped, seen=seen)
        pc.has(RELEASE)
        source, seen = at_terminal(pc, work, PASSWORD, 'source', 'release')
        expect(source.get('apt_source', {}).get('channel') == 'release' and 'where apt gets DriveLink from' in seen,
               'the source has an action of its own', got=source, seen=seen)
        done, seen = at_terminal(pc, work, PASSWORD, 'update', '--channel', 'main', '--yes')
        expect(done.get('done') is True and done['to'] == NEWEST, 'the right one installs', got=done, seen=seen)
        pc.has(NEWEST, 'drivelink-cli', 'drivelink-agent', *ROS)
    passed('the password prompt: wrong, stopped and right')


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--debs', type=Path, required=True)
    parser.add_argument('--programs', type=Path, required=True)
    args = parser.parse_args()
    if not sys.platform.startswith('linux') or os.geteuid() != 0 or not (Path('/.dockerenv').exists() or os.environ.get('CI')):
        print('ubuntu_update_smoke: run it as root in a throwaway container', file=sys.stderr)
        return 2
    sh('apt-get', 'update')
    sh('apt-get', 'install', '-y', '--no-install-recommends', 'pkexec', 'polkitd', 'dbus', 'gnupg', 'apt-utils', 'openssl')
    try:
        with tempfile.TemporaryDirectory(prefix='drivelink-ubuntu-') as scratch:
            work = Path(scratch)
            work.chmod(0o755)
            publisher = Publisher(work, find(args.debs, 'drivelink-cli'), find(args.debs, 'drivelink-agent'))
            stub_on()
            real = Path('/usr/bin/systemctl')
            real.unlink(missing_ok=True)
            shutil.copy(STUB, real)  # the helper names it by its path
            pc = Pc(publisher, args.programs, work)
            updates(pc)
            sh('useradd', '--create-home', '--groups', 'sudo', USER)
            refusals(pc)
            passwords(pc, work)
            sh('apt-get', 'purge', '-y', 'drivelink-cli', 'drivelink-agent', *ROS)
            expect(not STATE.exists() and not BLOCK.exists(), 'purge removes what the helper wrote')
            passed('purge')
            stub_off()
    except Fail as failure:
        print(f'FAIL {failure}', file=sys.stderr)
        log = STATE / 'apt.log'
        print(log.read_text('utf-8', 'replace')[-3000:] if log.exists() else '', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
