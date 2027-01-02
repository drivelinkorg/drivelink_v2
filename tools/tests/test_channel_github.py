"""Publishing a version on GitHub, with a made-up GitHub."""
import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import types
import unittest
from unittest import mock
import urllib.error

sys.path.insert(0, str(Path(__file__).resolve().parent))
from _channels import COMMIT, VERSION, build, entry
import channel_github
import channel_write
import guide
from channel_github import Failure


class FakeGitHub:
    """Releases and tags in memory. `create` stands in for `gh release create`."""
    repo = 'owner/name'

    def __init__(self, *tags):
        self.releases, self.tags, self.calls = [], set(), []
        for tag in tags:
            self.add(tag, {})
            self.tags.add(tag)

    def add(self, tag, files, draft=False):
        place = 'untagged-1' if draft else tag
        self.releases.append({'id': len(self.calls) + len(self.releases) + 1, 'tag_name': tag, 'draft': draft, 'assets': [
            {'name': name, 'digest': f'sha256:{digest}', 'state': 'uploaded',
             'browser_download_url': f'https://example.com/{place}/{name}'} for name, digest in files.items()]})
        return self.releases[-1]

    def create(self, *args):
        self.calls.append(args)
        text = args[args.index('--notes-file') + 1]
        files = [arg for arg in args if isinstance(arg, Path) and arg != text]
        self.notes = text.read_text(encoding='utf-8')
        self.add(args[2], {path.name: channel_write.sha256(path) for path in files}, draft=True)

    def pages(self, path):
        return [{'ref': f'refs/tags/{tag}'} for tag in self.tags] if path.startswith('git/') else list(self.releases)

    def post(self, path, body):
        assert path == 'releases/generate-notes'
        self.calls.append(body)
        return types.SimpleNamespace(data={'body': "## What's Changed"})

    def patch(self, path, body):
        self.calls.append(body)
        found = next(item for item in self.releases if path == f'releases/{item["id"]}')
        found['draft'] = body['draft']
        self.tags.add(found['tag_name'])
        for asset in found['assets']:
            asset['browser_download_url'] = asset['browser_download_url'].replace('untagged-1', found['tag_name'])

    def request(self, method, path):
        assert method == 'DELETE'
        if path.startswith('git/refs/tags/'):
            self.tags.remove(path.removeprefix('git/refs/tags/'))
        else:
            self.releases = [item for item in self.releases if path != f'releases/{item["id"]}']


def index(*counts):
    data = None
    for count in counts:
        data = channel_write.add(data, entry(count), 'main')
    return data


class RepoTest(unittest.TestCase):
    """A repository with a few commits on main."""
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.git('init', '-q', '-b', 'main')
        self.git('config', 'user.name', 'Test')
        self.git('config', 'user.email', 'test@example.com')
        (self.root / 'VERSION').write_text('0.3.2\n', encoding='utf-8')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'Start')
        self.git('tag', 'v0.3.2')
        self.commits = [self.merge(number) for number in (1, 2, 3)]

    def git(self, *args):
        return subprocess.run(['git', '-C', str(self.root), *args], check=True, capture_output=True, text=True).stdout.strip()

    def merge(self, number):
        self.git('commit', '-q', '--allow-empty', '-m', f'Merge pull request #{number} from a/b', '-m', f'Change {number}')
        return self.git('rev-parse', 'HEAD')

    def listed(self, *commits):
        return {'versions': [{'version': channel_github.version_at(commit, self.root), 'commit': commit}
                             for commit in commits]}


class FindTest(RepoTest):
    def find(self, commit, data, published=True, **event):
        github = mock.Mock()
        github.get.return_value.data = {'workflow_runs': [{'id': 5, 'head_sha': commit}]}
        return channel_github.find(github, data, published, self.root, **event)

    def test_what_is_published(self):
        one, two, three = self.commits
        run, commit, full, reason = self.find(three, None)
        self.assertEqual((run, commit, full, reason), (5, three, f'0.3.3-main.4+g{three[:7]}', None))
        self.assertIsNone(self.find(three, self.listed(two, one))[3])
        self.assertIsNone(self.find(three, self.listed(two, one), event='schedule')[3])
        self.assertIn('by hand', self.find(three, None, event='schedule')[3])
        self.assertEqual(self.find(two, self.listed(two, one))[3], 'it is published')
        self.assertIn('is newer', self.find(one, self.listed(two))[3])
        # A run that wrote the index and didn't deploy it is done again.
        self.assertIsNone(self.find(two, self.listed(two), published=False)[3])

    def test_it_waits_when_the_workflows_changed(self):
        (self.root / '.github/workflows').mkdir(parents=True)
        (self.root / '.github/workflows/ci.yml').write_text('x', encoding='utf-8')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'New workflow')
        self.assertIn('waiting until the CI of a newer commit', self.find(self.commits[2], None)[3])
        self.assertIsNone(self.find(self.git('rev-parse', 'HEAD'), None)[3])

    def test_no_green_run(self):
        github = mock.Mock()
        github.get.return_value.data = {'workflow_runs': []}
        with self.assertRaisesRegex(Failure, 'no CI run'):
            channel_github.find(github, None, False, self.root)

    def test_the_changelog(self):
        one, _, three = self.commits
        self.assertEqual(channel_github.changelog(self.listed(one), three, self.root), '- Change 3 (#3)\n- Change 2 (#2)\n')
        self.assertEqual(channel_github.changelog(None, one, self.root), '- Change 1 (#1)\n')   # since the last release
        self.assertEqual(channel_github.changelog(self.listed(three), three, self.root), '- No merged pull request\n')
        with mock.patch.object(channel_github, 'CHANGELOG_LINES', 1):
            self.assertEqual(channel_github.changelog(None, three, self.root), '- Change 3 (#3)\n- and 2 more\n')


class PublishTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.base = Path(folder.name)
        self.entry, _ = channel_write.collect(build(self.base / 'dist'), VERSION, COMMIT, '- One\n', self.base / 'out')
        self.files = self.base / 'out/files'
        self.addCleanup(mock.patch.stopall)
        mock.patch.object(channel_github.time, 'sleep').start()

    def publish(self, github, given=None):
        with contextlib.redirect_stdout(io.StringIO()):
            return channel_github.publish(github, given or self.entry, self.files, github.create)

    def test_a_pre_release_with_the_addresses_of_its_files(self):
        github = FakeGitHub()
        found = self.publish(github)
        for package in found['packages']:
            for file in package['downloads']:
                self.assertEqual(file['url'], f'https://example.com/main.3000/{file["name"]}')
        create, patch = github.calls
        self.assertEqual(create[:3], ('release', 'create', 'main.3000'))
        self.assertLessEqual({'--draft', '--prerelease', '--target', COMMIT}, set(create))
        self.assertEqual(patch, {'draft': False, 'make_latest': 'false'})
        self.assertIn('- One', github.notes)
        # Again: nothing is made, and the answer is the same.
        self.assertEqual(self.publish(github), found)
        self.assertEqual(len(github.calls), 2)

    def test_after_a_cut_run(self):
        github = FakeGitHub()
        github.add('main.3000', {'half.deb': 64 * '1'}, draft=True)
        self.publish(github)
        self.assertEqual([(item['tag_name'], item['draft']) for item in github.releases], [('main.3000', False)])

    def test_other_files_are_never_listed(self):
        github = FakeGitHub()
        github.add('main.3000', {'other.deb': 64 * '1'})
        with self.assertRaisesRegex(Failure, 'not the ones of this build'):
            self.publish(github)
        github = FakeGitHub()
        create = github.create

        def lose_one(*args):
            create(*args)
            github.releases[-1]['assets'].pop()
        github.create = lose_one
        with self.assertRaisesRegex(Failure, 'not the ones of this build'):
            self.publish(github)
        self.assertTrue(github.releases[-1]['draft'])

    def test_the_text_of_a_release_starts_at_the_release_before(self):
        github = FakeGitHub('v0.3.1', 'v0.3.2', 'main.2990', 'v0.5.0')
        given = {**self.entry, 'version': '0.4.0', 'changelog': 'Motors start sooner.\n'}
        self.publish(github, given)
        self.assertIn({'tag_name': 'v0.4.0', 'previous_tag_name': 'v0.3.2'}, github.calls)
        self.assertEqual(github.notes, "Motors start sooner.\n\n## What's Changed")
        self.assertIn('--verify-tag', github.calls[1])
        self.assertEqual(github.calls[2], {'draft': False, 'make_latest': 'legacy'})

    def test_debs_get_their_names_back(self):
        data = {'versions': [channel_github.likely_addresses(self.entry, self.files)]}
        damage = []

        def download(*args):
            folder = Path(args[args.index('--dir') + 1])
            (folder / 'SHA256SUMS').write_bytes((self.files / 'SHA256SUMS').read_bytes())
            for path in self.files.glob('*.deb'):
                (folder / path.name.replace('~', '.')).write_bytes(path.read_bytes() + b''.join(damage))
        channel_github.debs(data, VERSION, self.base / 'debs', download)
        self.assertEqual({path.name for path in (self.base / 'debs').iterdir()}, channel_write.deb_names(VERSION))
        # This checkout knows a package that the older version didn't have.
        with mock.patch.object(channel_write, 'deb_names', return_value={'new.deb'}):
            channel_github.debs(data, VERSION, self.base / 'older', download)

        def lose_one(*args):
            download(*args)
            next(Path(args[args.index('--dir') + 1]).glob('ros-*.deb')).unlink()
        with self.assertRaisesRegex(Failure, 'lacks ros-'):
            channel_github.debs(data, VERSION, self.base / 'fewer', lose_one)
        damage.append(b'x')
        with self.assertRaisesRegex(Failure, 'not in its SHA256SUMS'):
            channel_github.debs(data, VERSION, self.base / 'more', download)
        with self.assertRaisesRegex(Failure, 'not in the index'):
            channel_github.debs(data, '0.3.3-main.1+g0000001', self.base / 'none', download)


class BackTest(unittest.TestCase):
    """What apt and the web flasher have after a withdrawal."""
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.base = Path(folder.name)

    def write(self, name, content):
        path = self.base / 'site' / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content if isinstance(content, bytes) else content.encode())

    def publish(self, channel, full):
        for ubuntu, suite in (('24.04', 'noble'), ('26.04', 'resolute')):
            deb = channel_github.package_linux.package_version(full, 'ubuntu', ubuntu)
            self.write(f'dists/{suite}{"-main" if channel == "main" else ""}/main/binary-arm64/Packages',
                       f'Package: a\nVersion: {deb}\n\nPackage: b\nVersion: {deb}\n')

    def apt_back(self, channel, *gone):
        """After builds 10, 11 and 12, with some of them withdrawn."""
        data = None
        for count in (10, 11, 12):
            data = channel_write.add(data, entry(count, channel), channel)
        for count in gone:
            data = channel_write.withdraw(data, entry(count, channel)['version'], 'Bad')
        return channel_github.apt_back(data, channel_github.apt_versions(self.base / 'site', channel))

    def test_which_version_apt_gets(self):
        for channel in ('main', 'release'):
            self.publish(channel, entry(12, channel)['version'])
            for gone, count, message in (((12,), 11, 'goes back'), ((12, 11), 10, 'goes back'), ((10,), None, 'stays at'),
                                         ((10, 11, 12), None, '::warning::No older version')):
                full, text = self.apt_back(channel, *gone)
                self.assertEqual(full, count and entry(count, channel)['version'])
                self.assertIn(message, text)
            # A withdrawal whose apt part failed is started again: it looks at what apt has.
            self.publish(channel, entry(11, channel)['version'])
            self.assertIsNone(self.apt_back(channel, 12)[0])

    def test_the_web_flasher(self):
        old, _ = channel_write.collect(build(self.base / 'dist', '0.3.10'), '0.3.10', COMMIT, '- One\n', self.base / 'out')
        files = self.base / 'out/files'
        data = channel_write.add(None, channel_github.likely_addresses(old, files), 'release')
        data = channel_write.add(data, entry(11, 'release'), 'release')
        damage = []

        def download(*args):
            name = args[args.index('--pattern') + 1]
            self.assertEqual((name, args[2]), ('drivelink-firmware-0.3.10-esp32s3.zip', 'v0.3.10'))
            (Path(args[args.index('--dir') + 1]) / name).write_bytes((files / name).read_bytes() + b''.join(damage))

        def back(data, name):
            out = self.base / name
            text = channel_github.flasher_back(self.base / 'site', data, out, download)
            if not out.exists():
                return text, None
            self.assertEqual({path.name for path in (out / 'flash').iterdir()}, {'manifest.json', 'drivelink-merged.bin'})
            manifest = json.loads((out / 'flash/manifest.json').read_text(encoding='utf-8'))
            return text, (manifest['version'], len(manifest['builds']), (out / 'flash/drivelink-merged.bin').read_bytes())
        self.assertEqual(back(data, 'none'), ('the web flasher has no image', None))
        self.write('flash/manifest.json', json.dumps(guide.flash_manifest('0.3.11')))
        self.write('flash/drivelink-merged.bin', 'new')
        self.assertEqual(back(channel_write.withdraw(data, '0.3.10', 'Bad'), 'kept'), ('the web flasher stays at 0.3.11', None))
        data = channel_write.withdraw(data, '0.3.11', 'Bad')
        text, found = back(data, 'older')
        self.assertIn('goes back from 0.3.11 to 0.3.10', text)
        self.assertEqual(found, ('0.3.10', 1, b'all of esp32s3'))
        # The next guide takes what it finds on the website.
        shutil.copytree(self.base / 'older/flash', self.base / 'site/flash', dirs_exist_ok=True)
        self.assertEqual(guide.published_firmware_info(self.base / 'site')[1]['version'], '0.3.10')
        data = channel_write.withdraw(data, '0.3.10', 'Bad')
        text, found = back(data, 'empty')
        self.assertIn('no longer installs 0.3.10', text)
        self.assertEqual(found, ('0.3.10', 0, b''))
        shutil.copytree(self.base / 'empty/flash', self.base / 'site/flash', dirs_exist_ok=True)
        self.assertEqual(guide.published_firmware_info(self.base / 'site'), (None, None))
        self.assertEqual(back(data, 'again'), ('the web flasher has no image', None))

    def test_another_firmware_file_is_refused(self):
        data = channel_write.withdraw(channel_write.add(channel_write.add(None, entry(10, 'release'), 'release'),
                                                        entry(11, 'release'), 'release'), '0.3.11', 'Bad')
        self.write('flash/manifest.json', json.dumps(guide.flash_manifest('0.3.11')))
        self.write('flash/drivelink-merged.bin', 'new')

        def download(*args):
            (Path(args[args.index('--dir') + 1]) / args[args.index('--pattern') + 1]).write_bytes(b'x')
        with self.assertRaisesRegex(Failure, 'not the file of the index'):
            channel_github.flasher_back(self.base / 'site', data, self.base / 'out', download)
        self.assertFalse((self.base / 'out').exists())


class CleanTest(unittest.TestCase):
    def test_only_older_builds_that_are_not_listed(self):
        github = FakeGitHub('v0.3.2', 'main.5', 'main.10', 'main.11', 'main.12', 'main.9x', 'main.20')
        github.tags.add('main.7')     # a tag whose release is gone
        github.releases = [item for item in github.releases if item['tag_name'] != 'main.5']
        data = index(10, 12)
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(channel_github.clean(github, data, True), ['main.5', 'main.7', 'main.11'])
            self.assertIn('main.11', github.tags)
            channel_github.clean(github, data, False)
            self.assertEqual(github.tags, {'v0.3.2', 'main.10', 'main.12', 'main.9x', 'main.20'})
            self.assertEqual({item['tag_name'] for item in github.releases}, github.tags)
            self.assertEqual(channel_github.clean(github, data, False), [])

    def test_it_waits_for_the_website(self):
        answers = [b'old', None, b'new']
        channel_github.wait_until_live('main', b'new', lambda _: answers.pop(0), lambda _: None)
        with self.assertRaisesRegex(Failure, 'nothing was deleted'):
            channel_github.wait_until_live('main', b'new', lambda _: b'old', lambda _: None)


class LiveTest(unittest.TestCase):
    def test_a_missing_index_is_not_an_unreachable_website(self):
        def answer(error):
            def opener(request, timeout):
                raise error
            return opener

        def status(code):
            return urllib.error.HTTPError('https://x', code, 'no', {}, io.BytesIO())
        self.assertIsNone(channel_github.live('main', answer(status(404))))
        for error in (status(503), urllib.error.URLError('offline')):
            with self.assertRaises(Failure):
                channel_github.live('main', answer(error))


class CommandTest(unittest.TestCase):
    def test_find_tells_the_workflow(self):
        with tempfile.TemporaryDirectory() as name:
            output = Path(name) / 'output'
            with mock.patch.dict(os.environ, {'GITHUB_OUTPUT': str(output)}), \
                    mock.patch.object(channel_github, 'find', return_value=(5, COMMIT, VERSION, 'it is published')), \
                    contextlib.redirect_stdout(io.StringIO()):
                for args, publish in (([], 'false'), (['--event', 'pull_request'], 'true')):
                    output.write_text('', encoding='utf-8')
                    self.assertEqual(channel_github.main(['find', '--index', str(Path(name) / 'main.json'), *args]), 0)
                    self.assertEqual(output.read_text(encoding='utf-8'),
                                     f'publish={publish}\nrun=5\ncommit={COMMIT}\nversion={VERSION}\n')


if __name__ == '__main__':
    unittest.main()
