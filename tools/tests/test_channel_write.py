"""Writing a channel index: a build's packages, adding and withdrawing versions, the signature."""
import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from _channels import COMMIT, VERSION, TestSigner, build, entry
import channel_index
import channel_write
import ed25519
from channel_write import Failure, add, newest, signed, withdraw

KEYS = channel_index.vector_keys()
OPENSSL = os.name != 'nt' and shutil.which('openssl')


def listed(data):
    return [item['version'] for item in data['versions']]


class CollectTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.out = Path(folder.name) / 'out'
        self.dist = build(Path(folder.name) / 'dist')

    def collect(self, **change):
        return channel_write.collect(**{'dist': self.dist, 'full': VERSION, 'commit': COMMIT,
                                        'changelog': '- One\n', 'out': self.out, **change})

    def test_the_files_and_the_entry(self):
        extra = self.dist / 'docs.zip'
        extra.write_bytes(b'docs')
        found, private = self.collect(extra=[extra])
        self.assertEqual(private, ['stm32h723'])
        names = [package['record']['name'] for package in found['packages']]
        self.assertEqual(names[:3], ['esp32s3', 'esp32s3-r2-xip', 'esp32s3-r8-xip'])
        self.assertEqual(len(names), 8)
        files = {path.name for path in (self.out / 'files').iterdir()}
        self.assertEqual(len([name for name in files if name.endswith('.deb')]), 30)
        self.assertEqual({file['name'] for file in found['ros']}, {name for name in files if name.startswith('ros-')})
        self.assertEqual(len(found['ros']), 20)
        self.assertEqual(len([name for name in files if name.startswith('drivelink-symbols-')]), 3)
        self.assertLessEqual({'docs.zip', f'DriveLink-{VERSION}-setup.exe', 'SHA256SUMS'}, files)
        self.assertFalse([name for name in files if 'stm32' in name or name.endswith('.json')])
        sums = (self.out / 'files/SHA256SUMS').read_text(encoding='utf-8').splitlines()
        self.assertEqual({line.split('  ')[1] for line in sums}, files - {'SHA256SUMS'})
        # With addresses, a reader takes it.
        by_hash = {line.split('  ')[0]: 'https://example.com/file' for line in sums}
        data = add(None, channel_write.with_addresses(found, by_hash), 'main')
        signed(data, TestSigner(), KEYS)
        self.assertEqual({file['url'] for file in data['versions'][0]['ros']}, {'https://example.com/file'})
        with self.assertRaisesRegex(Failure, 'no file'):
            channel_write.with_addresses(found, {})

    def test_what_is_refused(self):
        firmware = self.dist / 'drivelink-firmware'
        installer = self.dist / 'drivelink-windows-installer'
        zipped = firmware / f'drivelink-firmware-{VERSION}-esp32s3.zip'

        def changed_file():
            with zipfile.ZipFile(zipped) as archive:
                record = archive.read('package.json')
            with zipfile.ZipFile(zipped, 'w') as archive:
                archive.writestr('package.json', record)
                archive.writestr('app.bin', b'another app')
        cases = {
            'differs from the record': changed_file,
            'no public firmware package': zipped.unlink,
            'esp32s3.zip is missing': lambda: (firmware / f'drivelink-symbols-{VERSION}-esp32s3.zip').unlink(),
            'Debian packages: missing .*ros-jazzy-drivelink_': lambda: next(
                self.dist.rglob('ros-jazzy-drivelink_*_arm64.deb')).unlink(),
            'unexpected .*other.deb': lambda: (installer / 'other.deb').write_bytes(b'x'),
            'size or SHA-256': lambda: next(installer.glob('*.exe')).write_bytes(b'other'),
            'apps: missing .*windows-amd64': lambda: next(installer.glob('*.json')).unlink(),
        }
        for message, damage in cases.items():
            with self.subTest(message):
                shutil.rmtree(self.dist)
                shutil.rmtree(self.out, ignore_errors=True)
                build(self.dist)
                damage()
                with self.assertRaisesRegex(Failure, message):
                    self.collect()

    def test_another_build_or_no_text(self):
        with self.assertRaisesRegex(Failure, 'not 0.3.3-main.3001'):
            self.collect(full='0.3.3-main.3001+gabc1234')
        with self.assertRaisesRegex(Failure, 'not a version of a channel'):
            self.collect(full='0.3.2+gabc1234')
        with self.assertRaisesRegex(Failure, 'changelog is empty'):
            self.collect(changelog=' \n')


class ListTest(unittest.TestCase):
    def test_add(self):
        data = add(None, entry(10), 'main')
        self.assertEqual((data['sequence'], listed(data)), (1, ['0.3.3-main.10+g000000a']))
        data = add(data, entry(12), 'main')
        self.assertEqual(data['sequence'], 2)
        self.assertEqual([item.split('+')[0] for item in listed(data)], ['0.3.3-main.12', '0.3.3-main.10'])

    def test_an_older_version_never_follows_a_newer_one(self):
        # apt, the guide and the web flasher come with the index, and would go back.
        for channel in ('main', 'release'):
            data = add(add(None, entry(10, channel), channel), entry(12, channel), channel)
            for count in (10, 11):
                with self.assertRaisesRegex(Failure, 'is published and newer than'):
                    add(data, entry(count, channel), channel)
            # Once the newer one is withdrawn, this is the newest.
            data = add(withdraw(data, entry(12, channel)['version'], 'Bad'), entry(11, channel), channel)
            self.assertEqual(listed(data), [entry(count, channel)['version'] for count in (12, 11, 10)])

    def test_main_keeps_14_and_release_all(self):
        data = None
        for count in range(1, 21):
            data = add(data, entry(count), 'main')
        self.assertEqual(listed(data), [entry(count)['version'] for count in range(20, 6, -1)])
        for item in listed(data):
            data = withdraw(data, item, 'Bad')
        with self.assertRaisesRegex(Failure, 'older than the 14'):
            add(data, entry(2), 'main')
        data = None
        for count in range(1, 21):
            data = add(data, entry(count, 'release'), 'release')
        self.assertEqual(len(listed(data)), 20)

    def test_the_same_build_again(self):
        data = add(None, entry(10), 'main')
        again = add(data, {**entry(10), 'published': '2027-02-02T00:00:00Z', 'changelog': '- No merged pull request\n'}, 'main')
        self.assertEqual((again['sequence'], again['versions']), (2, data['versions']))
        other = entry(10)
        other['packages'][0]['downloads'][0]['sha256'] = 64 * '9'
        with self.assertRaisesRegex(Failure, 'other packages'):
            add(data, other, 'main')
        with self.assertRaisesRegex(Failure, 'was withdrawn: Bad'):
            add(withdraw(data, entry(10)['version'], 'Bad'), entry(10), 'main')

    def test_withdraw(self):
        data = add(add(None, entry(10), 'main'), entry(11), 'main')
        self.assertEqual(newest(data), entry(11)['version'])
        data = withdraw(data, entry(11)['version'], ' Motors stay on. ')
        self.assertEqual(data['versions'][0]['withdrawn'], {'reason': 'Motors stay on.'})
        self.assertEqual((data['sequence'], len(data['versions'])), (3, 2))
        self.assertEqual(newest(data), entry(10)['version'])
        self.assertIsNone(newest(withdraw(data, entry(10)['version'], 'Bad too')))
        self.assertIsNone(newest(None))
        for wrong in ((data, '0.3.3-main.9+g0000009', 'x'), (None, entry(10)['version'], 'x')):
            with self.assertRaisesRegex(Failure, 'not in the index'):
                withdraw(*wrong)
        with self.assertRaisesRegex(Failure, 'needs a reason'):
            withdraw(data, entry(10)['version'], ' ')


class SignatureTest(unittest.TestCase):
    def test_what_a_reader_would_refuse_is_not_written(self):
        data = add(None, entry(10), 'main')
        found = signed(data, TestSigner(), KEYS)
        self.assertEqual(channel_index.read(found, 'main', KEYS).data, data)
        with self.assertRaisesRegex(Failure, 'unknown_key'):
            signed(data, TestSigner('release'), KEYS)
        with self.assertRaisesRegex(Failure, 'sequence'):
            signed(data, TestSigner(), KEYS, last_sequence=2)
        data['versions'][0]['packages'][0]['record']['schema'] = '2.0'
        with self.assertRaisesRegex(Failure, 'could not use'):
            signed(data, TestSigner(), KEYS)

    @unittest.skipUnless(OPENSSL, 'signing with OpenSSL needs /dev/stdin')
    def test_openssl_signs_like_ed25519_py(self):
        secret = channel_index.SECRETS['main']
        der = bytes.fromhex('302e020100300506032b657004220420') + secret
        pem = channel_write._openssl('pkey', '-inform', 'DER', key=der)
        signer = channel_write.Signer(pem)
        self.assertEqual(signer.public, ed25519.public_key(secret))
        for message in (b'x', 'a list with a µ'.encode()):
            self.assertEqual(signer.sign(message), ed25519.sign(secret, message))

    @unittest.skipUnless(OPENSSL, 'signing with OpenSSL needs /dev/stdin')
    def test_another_kind_of_key(self):
        pem = channel_write._openssl('genpkey', '-algorithm', 'ed448')
        with self.assertRaisesRegex(Failure, 'not an Ed25519 key'):
            channel_write.Signer(pem)
        with self.assertRaises(Failure) as caught:
            channel_write.Signer(b'no key at all')
        self.assertNotIn('no key at all', str(caught.exception))

    @unittest.skipUnless(OPENSSL, 'signing with OpenSSL needs /dev/stdin')
    def test_the_commands(self):
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name)
            (folder / 'entry.json').write_text(json.dumps(entry(10)), encoding='utf-8')
            output = io.StringIO()

            def run(*args, **environ):
                with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output), \
                        mock.patch.dict(os.environ, environ):
                    return channel_write.main([str(arg) for arg in args])
            common = ['--channel', 'main', '--current', folder / 'main.json']
            index, keys = folder / 'main.json', folder / 'keys.json'
            self.assertEqual(run('add', *common, '--entry', folder / 'entry.json', '--out', index,
                                 '--throwaway-key', '--keys-out', keys), 0, output.getvalue())
            self.assertEqual(run('newest', *common, '--keys', keys), 0)
            self.assertIn('\n0.3.3-main.10+g000000a\n', output.getvalue())
            # The old index isn't signed with the keys of the repository, and a key must be there.
            self.assertEqual(run('newest', *common), 1)
            self.assertEqual(run('withdraw', *common, '--keys', keys, '--version', entry(10)['version'], '--reason', 'x',
                                 '--out', folder / 'new.json', '--key-env', 'NO_KEY_HERE'), 1)
            self.assertIn('unset or empty', output.getvalue())


if __name__ == '__main__':
    unittest.main()
