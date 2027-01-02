"""Changing one part of the published website."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from _channels import TestSigner, entry
import channel_index
import channel_write
import pages_tree
from pages_tree import Failure, compose

KEYS = channel_index.vector_keys()


def index(channel, *counts):
    data = None
    for count in counts:
        data = channel_write.add(data, entry(count, channel), channel)
    return channel_write.signed(data, TestSigner(channel), KEYS).decode()


def apt(channel, text):
    suffix, pool, key = ('-main', 'main-channel', 'drivelink-main-archive-keyring.asc') if channel == 'main' else \
        ('', 'main', 'drivelink-archive-keyring.asc')
    return {f'dists/noble{suffix}/Release': text, f'dists/resolute{suffix}/Release': text,
            f'pool/{pool}/d/drivelink/{text}.deb': text, key: text}


GUIDE = {'index.html': 'guide', '.nojekyll': '', 'flash/index.html': 'flash', '_astro/a.js': 'a'}


def flash(text):
    return {'flash/manifest.json': f'the manifest of {text}', 'flash/drivelink-merged.bin': text}


class TreeTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.base = Path(folder.name)
        self.count = 0
        self.site = {**GUIDE, **apt('release', 'r1'), **apt('main', 'm1'), 'channels/release.json': index('release', 3),
                     'channels/main.json': index('main', 10)}

    def write(self, tree):
        self.count += 1
        root = self.base / str(self.count)
        root.mkdir()
        for name, text in tree.items():
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_text(text, encoding='utf-8', newline='\n')
        return root

    def compose(self, new, *parts, site=None):
        out = self.base / f'out{self.count}'
        compose(self.write(self.site if site is None else site), self.write(new), parts, out)
        return {name: (out / name).read_text(encoding='utf-8') for name in pages_tree.files(out)}


class ComposeTest(TreeTest):
    def test_each_writer_changes_its_part_only(self):
        guide = {'index.html': 'new guide', '.nojekyll': '', 'pc/index.html': 'pc'}
        main = {**apt('main', 'm2'), 'channels/main.json': index('main', 10, 11)}
        release = {**apt('release', 'r2'), 'channels/release.json': index('release', 3, 4)}

        def without(*texts):
            return {name: text for name, text in self.site.items() if name not in texts}
        self.assertEqual(self.compose(guide, 'docs'), {**without(*GUIDE), **guide})
        self.assertEqual(self.compose(main, 'main'), {**without(*apt('main', 'm1')), **main})
        self.assertEqual(self.compose({**release, **guide}, 'release', 'docs'),
                         {**without(*GUIDE, *apt('release', 'r1')), **release, **guide})

    def test_a_guide_keeps_what_the_release_published(self):
        shots = {f'images/screenshots/{name}.png': name for name in ('connect', 'device')}
        site = {**self.site, **shots, **flash('v2')}
        guide = {'index.html': 'new', **flash('v2'), 'images/screenshots/connect.png': 'connect'}
        self.assertNotIn('images/screenshots/device.png', self.compose(guide, 'docs', site=site))   # no longer used
        for change in ({'flash/drivelink-merged.bin': 'v1'}, {'images/screenshots/connect.png': 'old'}):
            with self.assertRaisesRegex(Failure, 'run docs.yml'):
                self.compose({**guide, **change}, 'docs', site=site)
        with self.assertRaisesRegex(Failure, 'run docs.yml'):
            self.compose({'index.html': 'new'}, 'docs', site=site)
        release = {**guide, **apt('release', 'r2'), **flash('v3')}
        self.assertEqual(self.compose(release, 'docs', 'release', site=site)['flash/drivelink-merged.bin'], 'v3')

    def test_a_withdrawal_may_change_the_index_only(self):
        new = {'channels/main.json': index('main', 10, 11)}
        self.assertEqual(self.compose(new, 'main'), {**self.site, **new})

    def test_a_withdrawal_changes_the_web_flasher(self):
        site = {**self.site, **flash('v2')}
        for image in ('v1', ''):
            new = {'channels/release.json': index('release', 3, 4), **flash(image)}
            after = self.compose(new, 'release', site=site)
            self.assertEqual(after, {**site, **new})
            # A guide that was built before is refused, and the next one has that image, or none.
            with self.assertRaisesRegex(Failure, 'run docs.yml'):
                self.compose({**GUIDE, **flash('v2')}, 'docs', site=after)
            self.assertEqual(self.compose({**GUIDE, **(flash(image) if image else {})}, 'docs', site=after), after)
        with self.assertRaisesRegex(Failure, 'flash/manifest.json'):
            self.compose({'flash/drivelink-merged.bin': 'v1'}, 'release', site=site)

    def test_the_first_publish_of_each(self):
        before = {**GUIDE, **apt('release', 'r1')}   # as v0.3.2 left it
        main = {**apt('main', 'm1'), 'channels/main.json': index('main', 10)}
        self.assertEqual(self.compose(main, 'main', site=before), {**before, **main})
        self.assertEqual(self.compose(GUIDE, 'docs', site={}), GUIDE)

    def test_an_index_never_goes_back(self):
        newer = {**self.site, 'channels/main.json': index('main', 10, 11)}
        for counts in ((9, 12), (10,)):      # the same sequence with other content, and a lower one
            with self.assertRaisesRegex(Failure, 'another run has published'):
                self.compose({'channels/main.json': index('main', *counts)}, 'main', site=newer)
        # The same file again: the run before pushed it and couldn't deploy it.
        self.assertEqual(self.compose({'channels/main.json': newer['channels/main.json']}, 'main', site=newer), newer)

    def test_what_is_refused(self):
        cases = {
            'not part of docs: channels/main.json': ({**GUIDE, 'channels/main.json': '{}'}, 'docs'),
            'not part of main: dists/noble/Release': ({**apt('main', 'x'), 'dists/noble/Release': 'x'}, 'main'),
            'belongs to no part': ({'dists/jammy/Release': 'x'}, 'main'),
            'no index.html': ({'pc/index.html': 'pc'}, 'docs'),
            'is empty': ({}, 'main'),
            "pool/main-channel'\\] is missing": ({name: text for name, text in apt('main', 'x').items()
                                                  if not name.startswith('pool')}, 'main'),
        }
        for message, (new, part) in cases.items():
            with self.subTest(message), self.assertRaisesRegex(Failure, message):
                self.compose(new, part)

    def test_gits_folder_is_no_part_of_it(self):
        found = self.compose(apt('main', 'm2'), 'main', site={**self.site, '.git/config': 'x', '.gitignore': 'y'})
        self.assertNotIn('.git/config', found)
        self.assertIn('.gitignore', found)


class PushTest(TreeTest):
    def git(self, *args):
        return subprocess.run(['git', *args], cwd=self.base / 'remote.git', check=True, capture_output=True,
                              text=True).stdout

    def test_one_commit_and_never_over_another_run(self):
        remote = self.base / 'remote.git'
        remote.mkdir()
        self.git('init', '-q', '--bare')
        pages_tree.push(self.write(self.site), '', 'First', str(remote))
        first = self.git('rev-parse', 'gh-pages').strip()
        names = self.git('ls-tree', '-r', '--name-only', 'gh-pages').splitlines()
        self.assertEqual(set(names), set(self.site))
        pages_tree.push(self.write(GUIDE), first, 'Second', str(remote))
        self.assertEqual(self.git('log', '--format=%s', 'gh-pages').split(), ['Second'])
        for seen in (first, ''):
            with self.assertRaisesRegex(Failure, 'push failed') as caught:
                pages_tree.push(self.write(self.site), seen, 'Third', str(remote))
            self.assertNotIn(str(remote), str(caught.exception))
        self.assertEqual(self.git('log', '--format=%s', 'gh-pages').split(), ['Second'])


if __name__ == '__main__':
    unittest.main()
