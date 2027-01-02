"""packaging/channels/create_keys.sh and packaging/apt/create_signing_key.sh, with a made-up gh and a gpg that doesn't ask for the passphrase."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import channel_write

# Writes its arguments to a log and a secret's value to a file; holds the rules of the environments.
GH = '''#!/bin/sh
echo "$*" >> "$FAKE/log"
case "$*" in
*"-X PUT"*) cat > /dev/null ;;
*"-X POST"*main-channel*) echo "branch main" > "$FAKE/rules-main-channel" ;;
*environments/apt-repo/*) cat "$FAKE/rules-apt-repo" ;;
*environments/main-channel/*) cat "$FAKE/rules-main-channel" 2>/dev/null || true ;;
"secret set ${NO_SECRET:-none} "*) exit 1 ;;
"secret set"*) cat > "$FAKE/$5-$3" ;;
*) exit 1 ;;
esac
'''
GPG = '''#!/bin/sh
case "$*" in
*--symmetric*) exec "$REAL_GPG" --batch --passphrase secret "$@" ;;
*--decrypt*) exec "$REAL_GPG" --batch --passphrase "${OPEN_WITH:-secret}" "$@" ;;
*--export-secret-keys*) [ -z "${NO_EXPORT:-}" ] || exit 2 ;;
esac
exec "$REAL_GPG" "$@"
'''


@unittest.skipUnless(os.name != 'nt' and shutil.which('gpg') and shutil.which('openssl'), 'needs Linux, gpg and openssl')
class CreateKeysTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.base = Path(folder.name)
        self.root, self.fake, programs = (self.base / name for name in ('repo', 'fake', 'bin'))
        for path in ('packaging/channels', 'packaging/apt'):
            (self.root / path).mkdir(parents=True)
        self.keys = self.root / 'packaging/channels/keys.json'
        self.keys.write_text('{"release": {"current": null}}\n', encoding='utf-8')
        self.fake.mkdir()
        programs.mkdir()
        for name, text in (('gh', GH), ('gpg', GPG)):
            (programs / name).write_text(text, encoding='utf-8')
            (programs / name).chmod(0o755)
        (self.fake / 'rules-apt-repo').write_text('tag v*\n', encoding='utf-8')
        self.env = {**os.environ, 'FAKE': str(self.fake), 'REAL_GPG': shutil.which('gpg'),
                    'PATH': f'{programs}{os.pathsep}{os.environ["PATH"]}'}

    def run_script(self, *args, script='channels/create_keys.sh', **env):
        return subprocess.run(['sh', ROOT / 'packaging' / script, self.base / 'backup', *args], cwd=self.root,
                              env={**self.env, **env}, capture_output=True, text=True)

    def stored(self):
        return sorted(path.name for path in self.fake.glob('*-*_SIGNING_KEY'))

    def test_the_keys_fit_each_other(self):
        done = self.run_script()
        self.assertEqual(done.returncode, 0, done.stderr)
        keys = json.loads(self.keys.read_text(encoding='utf-8'))
        public = [keys[channel][role] for channel in ('release', 'main') for role in ('current', 'spare')]
        self.assertEqual(len(set(public)), 4)
        self.assertEqual(self.stored(), ['apt-repo-INDEX_SIGNING_KEY', 'main-channel-APT_SIGNING_KEY',
                                         'main-channel-INDEX_SIGNING_KEY'])
        for channel, environment in (('release', 'apt-repo'), ('main', 'main-channel')):
            secret = (self.fake / f'{environment}-INDEX_SIGNING_KEY').read_bytes()
            self.assertEqual(channel_write.Signer(secret).public.hex(), keys[channel]['current'])
        # The backup holds all of them, in the order of keys.json.
        text = subprocess.run(['gpg', '--homedir', self.fake, '--batch', '--pinentry-mode', 'loopback', '--passphrase',
                               'secret', '--decrypt', self.base / 'backup'], capture_output=True, text=True).stdout
        blocks = [part.split('-----END PRIVATE KEY-----')[0] for part in text.split('-----BEGIN PRIVATE KEY-----')[1:]]
        self.assertEqual([channel_write.Signer(f'-----BEGIN PRIVATE KEY-----{block}-----END PRIVATE KEY-----\n'.encode())
                          .public.hex() for block in blocks], public)
        self.assertIn('BEGIN PGP PRIVATE KEY BLOCK', text)
        fingerprint = (self.root / 'packaging/apt/FINGERPRINT-MAIN').read_text(encoding='utf-8')
        self.assertRegex(fingerprint, r'\A[0-9A-F]{40}\n\Z')
        self.assertIn('PUBLIC KEY', (self.root / 'packaging/apt/drivelink-main-archive-keyring.asc').read_text('utf-8'))
        # No secret in an argument or in the output.
        self.assertNotIn('PRIVATE', (self.fake / 'log').read_text(encoding='utf-8') + done.stdout + done.stderr)
        again = self.run_script()
        self.assertEqual(again.returncode, 2)

    def test_nothing_is_stored_when_something_is_wrong(self):
        before = self.keys.read_text(encoding='utf-8')
        done = self.run_script(NO_EXPORT='1')
        self.assertNotEqual(done.returncode, 0)
        self.assertEqual((self.stored(), (self.base / 'backup').exists()), ([], False))
        cases = {"doesn't open": ({'OPEN_WITH': 'other'}, 'tag v*\n'),
                 'must admit v* tags only': ({}, 'tag v*\nbranch main\n')}
        for message, (env, rules) in cases.items():
            (self.base / 'backup').unlink(missing_ok=True)
            (self.fake / 'rules-apt-repo').write_text(rules, encoding='utf-8')
            done = self.run_script(**env)
            self.assertEqual(done.returncode, 1, message)
            self.assertIn(message, done.stderr)
            self.assertEqual(self.stored(), [])
            self.assertEqual(self.keys.read_text(encoding='utf-8'), before)

    def test_a_run_that_was_cut_can_be_repeated(self):
        before = self.keys.read_text(encoding='utf-8')
        done = self.run_script(NO_SECRET='APT_SIGNING_KEY')
        self.assertNotEqual(done.returncode, 0)
        self.assertEqual(len(self.stored()), 2)
        self.assertIn(f'Then delete {self.base / "backup"}', done.stderr)
        self.assertEqual(self.keys.read_text(encoding='utf-8'), before)
        self.assertEqual(list((self.root / 'packaging/apt').iterdir()), [])
        (self.base / 'backup').rename(self.base / 'first')
        self.assertEqual(self.run_script().returncode, 0)
        secret = (self.fake / 'main-channel-INDEX_SIGNING_KEY').read_bytes()
        self.assertEqual(channel_write.Signer(secret).public.hex(),
                         json.loads(self.keys.read_text(encoding='utf-8'))['main']['current'])

    def test_a_new_apt_key(self):
        apt = self.root / 'packaging/apt'
        script = 'apt/create_signing_key.sh'
        shutil.copy(ROOT / 'packaging' / script, apt)
        for args, secret, public, fingerprint in (
                ((), 'apt-repo-APT_SIGNING_KEY', 'drivelink-archive-keyring.asc', 'FINGERPRINT'),
                (('main',), 'main-channel-APT_SIGNING_KEY', 'drivelink-main-archive-keyring.asc', 'FINGERPRINT-MAIN')):
            (self.base / 'backup').unlink(missing_ok=True)
            done = self.run_script(*args, script=script)
            self.assertEqual(done.returncode, 0, done.stderr)
            self.assertIn(secret, self.stored())
            shown = subprocess.run(['gpg', '--homedir', self.fake, '--show-keys', '--with-colons', apt / public],
                                   capture_output=True, text=True).stdout
            self.assertIn(f'fpr:::::::::{(apt / fingerprint).read_text("utf-8").strip()}:', shown)
        self.assertEqual(self.stored(), ['apt-repo-APT_SIGNING_KEY', 'main-channel-APT_SIGNING_KEY'])
        self.assertEqual(self.run_script('Main', script=script).returncode, 2)


if __name__ == '__main__':
    unittest.main()
