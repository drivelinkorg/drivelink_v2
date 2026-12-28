"""tools/pinned_download.py, without a network."""
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import pinned_download


SHA256 = hashlib.sha256(b'data').hexdigest()


def response(length):
    answer = mock.MagicMock(length=length)
    answer.__enter__.return_value = answer
    answer.read.side_effect = [b'data', b'']
    return answer


class PinnedDownloadTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.target = Path(folder.name) / 'x'

    def fetch(self, *answers, sha256=SHA256):
        with mock.patch.object(pinned_download.time, 'sleep'), \
                mock.patch.object(pinned_download.urllib.request, 'urlopen', side_effect=answers) as calls:
            pinned_download.fetch('https://example.test/x', self.target, sha256, 'tools/x.json')
        return calls.call_count

    def test_a_download_that_was_cut_is_tried_again(self):
        self.assertEqual(self.fetch(response(5), response(0)), 2)
        self.assertEqual(self.target.read_bytes(), b'data')

    def test_it_gives_up_after_three_tries(self):
        with self.assertRaisesRegex(pinned_download.DownloadError, r'example\.test/x: no route'):
            self.fetch(*[OSError('no route')] * 3)

    def test_another_hash_is_refused(self):
        with self.assertRaisesRegex(pinned_download.DownloadError, r'x has the SHA-256 \w+, not the one in tools/x\.json'):
            self.fetch(response(0), sha256='0' * 64)


if __name__ == '__main__':
    unittest.main()
