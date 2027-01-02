"""The channel index: its reader, the signature and the test vectors for other readers."""
import base64
import contextlib
import io
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import channel_index
import ed25519

# RFC 8032, section 7.1: secret key, public key, message, signature.
RFC_8032 = [
    ('9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60',
     'd75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a', '',
     'e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe2'
     '4655141438e7a100b'),
    ('4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb',
     '3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c', '72',
     '92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aee'
     'b00d291612bb0c00'),
]


class SchemaTest(unittest.TestCase):
    def test_a_pattern_without_an_end_has_a_maximum_length(self):
        # A reader's pattern matcher may need stack for each character: host/update uses std::regex.
        def walk(schema, at):
            if isinstance(schema, dict):
                if isinstance(schema.get('pattern'), str) and re.search(r'[*+](?![^\[]*\])', schema['pattern']):
                    self.assertIn('maxLength', schema, at)
                    self.seen += 1
                for name, part in schema.items():
                    walk(part, f'{at}.{name}')
            elif isinstance(schema, list):
                for part in schema:
                    walk(part, at)
        self.seen = 0
        for name in ('package', 'index'):
            path = channel_index.CHANNELS / f'{name}.schema.json'
            walk(json.loads(path.read_text(encoding='utf-8')), name)
        self.assertGreaterEqual(self.seen, 9)


class Ed25519Test(unittest.TestCase):
    def test_the_vectors_of_the_rfc(self):
        for texts in RFC_8032:
            secret, public, message, signature = map(bytes.fromhex, texts)
            self.assertEqual(ed25519.public_key(secret), public)
            self.assertEqual(ed25519.sign(secret, message), signature)
            self.assertTrue(ed25519.verify(public, message, signature))

    def test_wrong_signatures(self):
        _, public, message, signature = map(bytes.fromhex, RFC_8032[1])
        number = int.from_bytes(signature[32:], 'little')
        wrong = {
            'message': (public, message + b'x', signature),
            'key': (bytes.fromhex(RFC_8032[0][1]), message, signature),
            'first half': (public, message, bytes([signature[0] ^ 1]) + signature[1:]),
            'second half': (public, message, signature[:-1] + bytes([signature[-1] ^ 1])),
            'a second form of the same number': (public, message,
                                                 signature[:32] + (number + ed25519.ORDER).to_bytes(32, 'little')),
            'length': (public, message, signature[:-1]),
            'a key that is no point': (b'\xff' * 32, message, signature),
        }
        for name, arguments in wrong.items():
            self.assertFalse(ed25519.verify(*arguments), name)

    @unittest.skipUnless(shutil.which('openssl'), 'needs openssl')
    def test_openssl_makes_the_same_signature(self):
        # DU3 signs with OpenSSL.
        secret = channel_index.SECRETS['main']
        with tempfile.TemporaryDirectory() as folder:
            key, message = Path(folder) / 'key.der', Path(folder) / 'message'
            # codeql[py/clear-text-storage-sensitive-data] a published test key of RFC 8032
            key.write_bytes(bytes.fromhex('302e020100300506032b657004220420') + secret)
            message.write_bytes('the payload, with a µ'.encode('utf-8'))
            done = subprocess.run(['openssl', 'pkeyutl', '-sign', '-rawin', '-inkey', str(key), '-keyform', 'DER',
                                   '-in', str(message)], capture_output=True)
            if done.returncode and b'rawin' in done.stderr:
                self.skipTest('this openssl is too old for Ed25519')
            self.assertEqual(done.returncode, 0, done.stderr)
            self.assertEqual(done.stdout, ed25519.sign(secret, message.read_bytes()))


class VectorTest(unittest.TestCase):
    def setUp(self):
        self.listing = json.loads((channel_index.VECTORS / 'vectors.json').read_text(encoding='utf-8'))

    def test_the_files_are_what_the_tool_makes(self):
        with contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(channel_index.main(['vectors']), 0, err.getvalue())

    def test_the_reader_says_what_the_list_says(self):
        for case in self.listing['cases']:
            with self.subTest(case['file']):
                data = (channel_index.VECTORS / case['file']).read_bytes()
                try:
                    index = channel_index.read(data, case['channel'], self.listing['keys'], case['last_sequence'],
                                               case['spare_seen'])
                except channel_index.Refused as error:
                    self.assertEqual(error.code, case['result'], error)
                    continue
                self.assertEqual(('ok', index.key, [list(item) for item in index.unreadable]),
                                 (case['result'], case['key'], case['unreadable']))
                self.assertEqual([entry['version'] for entry in index.data['versions'] if 'withdrawn' in entry],
                                 case.get('withdrawn', []))

    def test_every_refusal_has_a_vector(self):
        # Each code of the README but no_key, which depends on the reader's keys.
        self.assertEqual({case['result'] for case in self.listing['cases']},
                         {'ok', 'envelope', 'newer', 'unknown_key', 'old_key', 'signature', 'schema', 'channel', 'sequence',
                          'content'})
        readme = (channel_index.CHANNELS / 'README.md').read_text(encoding='utf-8')
        for code in {case['result'] for case in self.listing['cases']} - {'ok'} | {'no_key'}:
            self.assertIn(f'`{code}`', readme)


class ReaderTest(unittest.TestCase):
    def setUp(self):
        self.files = channel_index.vector_files()
        self.keys = channel_index.vector_keys()

    def refusal(self, data, **changes):
        with self.assertRaises(channel_index.Refused) as caught:
            channel_index.read(data, **{**dict(channel='main', keys=self.keys), **changes})
        return caught.exception.code

    def test_a_channel_without_a_key_is_not_offered(self):
        keys = json.loads(channel_index.KEYS.read_text(encoding='utf-8'))
        self.assertEqual(set(keys), {'release', 'main'})
        self.assertTrue(all(set(pair) == {'current', 'spare'} for pair in keys.values()))
        empty = {channel: {'current': None, 'spare': None} for channel in keys}
        self.assertEqual(self.refusal(self.files['main.json'], keys=empty), 'no_key')

    def test_a_broken_envelope(self):
        good = json.loads(self.files['main.json'])
        signature = good['signature']
        for name, change in {'an extra field': dict(extra=1), 'no text': dict(payload=5), 'a list': dict(signature=[]),
                             'short': dict(signature={**signature, 'value': base64.b64encode(b'x').decode()}),
                             'not base64': dict(signature={**signature, 'value': '*'}),
                             'format as text': dict(format='1')}.items():
            self.assertEqual(self.refusal(json.dumps({**good, **change}).encode()), 'envelope', name)
        self.assertEqual(self.refusal(b'[]'), 'envelope')
        self.assertEqual(self.refusal(b'[' * 200000), 'envelope')
        self.assertEqual(self.refusal(b' ' * (channel_index.MAX_BYTES + 1)), 'envelope')

    def test_the_signature_comes_before_the_content(self):
        # Broken content with a wrong signature says so about the signature: nothing else was looked at.
        data = json.loads(self.files['bad-schema.json'])
        data['signature']['value'] = json.loads(self.files['main.json'])['signature']['value']
        self.assertEqual(self.refusal(json.dumps(data).encode()), 'signature')

    def test_command(self):
        with tempfile.TemporaryDirectory() as folder:
            file, keys = Path(folder) / 'main.json', Path(folder) / 'keys.json'
            file.write_bytes(self.files['main.json'])
            keys.write_text(json.dumps(self.keys), encoding='utf-8')
            argv = ['check', str(file), '--channel', 'main', '--keys', str(keys)]
            with contextlib.redirect_stdout(io.StringIO()) as out, contextlib.redirect_stderr(io.StringIO()) as err:
                self.assertEqual(channel_index.main(argv), 0)
                self.assertEqual(channel_index.main([*argv, '--last-sequence', '8']), 1)
                spare = channel_index.key_id(bytes.fromhex(self.keys['main']['spare']))
                self.assertEqual(channel_index.main([*argv, '--spare-seen', spare]), 1)
        self.assertIn('main 7, 2 versions, signed with the current key', out.getvalue())
        self.assertIn('refused (sequence)', err.getvalue())
        self.assertIn('refused (old_key)', err.getvalue())


if __name__ == '__main__':
    unittest.main()
