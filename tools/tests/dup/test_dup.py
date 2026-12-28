"""tools/dup.py on canned jscpd reports (data/basic): joining, groups, matching and the baseline."""
import dataclasses
import datetime
import io
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import dup

DATA = Path(__file__).resolve().parent / 'data' / 'basic'
P = dup.Place


def canned_pairs():
    return dup.read_pairs(DATA, root='C:/repo')


class Folder(unittest.TestCase):
    """A temporary settings folder with the canned components and no baseline."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        environ = mock.patch.dict(os.environ)   # CI names the base commit of the repo's own gate
        environ.start()
        self.addCleanup(environ.stop)
        os.environ.pop(dup.BASE_VARIABLE, None)
        self.dir = Path(temporary.name)
        shutil.copy(DATA / 'components.yaml', self.dir / dup.COMPONENTS)
        (self.dir / dup.CONFIG).write_text('{"ignore": ["out/**"]}', encoding='utf-8')
        self.paths = dup.Paths(root=self.dir, dup_dir=self.dir, out=self.dir / 'out')
        self.components = dup.load_components(self.paths)

    base = None   # the base commit most tests compare with (MatchBase)

    def evaluate(self, pairs, entries=None, level='gate'):
        return dup.evaluate(self.paths, level, pairs, entries or [], self.components, base=self.base)

    def init(self, pairs=None):
        """A baseline that accepts today's copies, read back."""
        result = self.evaluate(canned_pairs() if pairs is None else pairs)
        entries = [dup.entry_of(found.group, 'coincidental', 'two modules') for found in result.matches
                   if found.group.kind in dup.GATE_KINDS]
        dup.save_baseline(self.paths, entries)
        return dup.load_baseline(self.paths)

    def states(self, result):
        return sorted((found.state, str(found.group.places[0])) for found in result.matches)


class JoinTest(Folder):
    def test_json_and_sarif_join_by_file_pair_and_lines(self):
        pairs = canned_pairs()
        self.assertEqual(len(pairs), 8)
        by_key = {pair.key: pair for pair in pairs if pair.key}
        self.assertEqual(by_key['3333cccc3333cccc'].a, P('fw/core/c.cpp', 1, 10))   # SARIF had it the other way round
        self.assertEqual(by_key['3333cccc3333cccc'].kind, 'renamed')
        similar = [pair for pair in pairs if pair.kind == 'similar']
        self.assertEqual([(pair.key, pair.method, pair.similarity) for pair in similar], [('', 'gap', 0.91)])
        semantic = [pair for pair in pairs if pair.kind == 'semantic']
        self.assertEqual([(pair.key, pair.method, pair.similarity) for pair in semantic], [('', '', 0.72)])

    def test_windows_style_paths_are_normalized(self):
        pair = [pair for pair in canned_pairs() if pair.key == '4444dddd4444dddd'][0]
        self.assertEqual((pair.a.file, pair.b.file), ('tools/w.py', 'tools/x.py'))
        self.assertEqual(dup.normalize('.\\fw\\core\\a.cpp'), 'fw/core/a.cpp')
        self.assertEqual(dup.normalize('C:\\Repo\\fw\\a.cpp', 'c:/repo'), 'fw/a.cpp')

    def test_a_gate_copy_without_a_sarif_key_is_an_error(self):
        with tempfile.TemporaryDirectory() as folder:
            shutil.copy(DATA / dup.JSON_REPORT, folder)
            (Path(folder) / dup.SARIF_REPORT).write_text('{"runs": [{"results": []}]}', encoding='utf-8')
            with self.assertRaisesRegex(dup.DupError, 'no SARIF key'):
                dup.read_pairs(folder)

    def test_pairs_join_into_groups_and_a_self_pair_makes_none(self):
        groups = dup.groups_from_pairs([pair for pair in canned_pairs() if pair.kind in dup.GATE_KINDS])
        self.assertEqual(len(groups), 4)
        three = [group for group in groups if len(group.places) == 3][0]
        self.assertEqual(three.places, [P('fw/core/c.cpp', 1, 10), P('fw/drv/d.cpp', 5, 14), P('host/gui/e.qml', 7, 16)])
        self.assertEqual(three.keys, [('2222bbbb2222bbbb', 0, 1), ('3333cccc3333cccc', 0, 2)])
        self.assertEqual((three.kind, three.tokens), ('renamed', 70))
        self.assertFalse([group for group in groups if group.places[0].file == 'tools/self.py'])

    def test_component_tags(self):
        self.assertEqual(self.components.of('fw/core/a.cpp'), 'fw/core')
        self.assertEqual(self.components.of('host/gui/e.qml'), 'host/gui')
        with self.assertRaisesRegex(dup.DupError, 'no component'):
            self.evaluate([dup.Pair('exact', 60, P('docs/a.py', 1, 9), P('tools/b.py', 1, 9), 'k')])


class MatchBase(Folder):
    def setUp(self):
        super().setUp()
        self.entries = self.init()
        self.pairs = canned_pairs()
        self.base = self.commit(self.pairs, self.entries)

    @staticmethod
    def commit(pairs, entries):
        """A base commit with these copies and this baseline."""
        return dup.Base(dup.groups_from_pairs([pair for pair in pairs if pair.kind in dup.GATE_KINDS]), entries)

    def update(self, result, entries=None):
        return dup.refreshed(self.entries if entries is None else entries, result.matches, result.stale,
                             result.orphans)

    def entry(self, entries, *files):
        found = [entry for entry in entries if entry.files == sorted(files)]
        self.assertEqual(len(found), 1, files)
        return found[0]

    def changed(self, which, **fields):
        """The canned pairs with the pair keyed `which` changed (a, b, tokens or key)."""
        return [dataclasses.replace(pair, **fields) if pair.key == which else pair for pair in self.pairs]

    def without(self, key):
        return [pair for pair in self.pairs if pair.key != key]


class MatchTest(MatchBase):
    def test_unchanged_copies_are_known(self):
        result = self.evaluate(self.pairs, self.entries)
        self.assertEqual(result.counts()['known'], 4)
        self.assertEqual(result.counts()['reported'], 2)   # the near-miss and the semantic group
        self.assertFalse(result.failed)

    def test_moved_lines_change_nothing(self):
        pairs = [dataclasses.replace(pair, a=dataclasses.replace(pair.a, start=pair.a.start + 100, end=pair.a.end + 100),
                                     b=dataclasses.replace(pair.b, start=pair.b.start + 7, end=pair.b.end + 7))
                 for pair in self.pairs if pair.key == '4444dddd4444dddd']
        result = self.evaluate(pairs + self.without('4444dddd4444dddd'), self.entries)
        self.assertEqual(result.counts()['known'], 4)
        entries, _ = self.update(result)
        self.assertEqual(dup.dump_baseline(entries), dup.dump_baseline(self.entries))

    def test_a_renamed_file_is_changed_and_update_follows_it(self):
        pairs = self.changed('1111aaaa1111aaaa', b=P('fw/core/b_renamed.cpp', 30, 40))
        pairs = [pair for pair in pairs if pair.a.file != 'fw/drv/g.cpp'] + \
            [pair for pair in self.pairs if pair.a.file == 'fw/drv/g.cpp']   # only the a.cpp pair moved
        result = self.evaluate(pairs, self.entries)
        self.assertIn(('changed', 'fw/core/a.cpp:10-20'), self.states(result))
        entries, _ = self.update(result)
        self.entry(entries, 'fw/core/a.cpp', 'fw/core/b_renamed.cpp')
        self.assertFalse([entry for entry in entries if 'fw/core/b.cpp' in entry.files])
        self.assertFalse(self.evaluate(pairs, entries).failed)

    def test_an_edit_inside_a_copy_fails_until_update(self):
        pairs = self.changed('2222bbbb2222bbbb', key='9999ffff9999ffff', b=P('fw/drv/d.cpp', 5, 15))
        result = self.evaluate(pairs, self.entries)
        self.assertIn(('changed', 'fw/core/c.cpp:1-10'), self.states(result))
        self.assertTrue(result.failed)
        text = '\n'.join(dup.gate_lines(result))
        self.assertIn('changed: a known copy was edited', text)
        self.assertIn('fix: python tools/dup.py update', text)
        entries, _ = self.update(result)
        self.assertEqual(self.evaluate(pairs, entries).counts()['known'], 4)

    def test_an_edit_that_changes_the_only_key_keeps_the_review(self):
        entries = [dataclasses.replace(entry, category='coincidental', reason='two parsers')
                   if 'tools/w.py' in entry.files else entry for entry in self.entries]
        self.base = self.commit(self.pairs, entries)
        pairs = self.changed('4444dddd4444dddd', key='9999ffff9999ffff')
        refreshed, _ = self.update(self.evaluate(pairs, entries), entries)
        entry = self.entry(refreshed, 'tools/w.py', 'tools/x.py')
        self.assertEqual((entry.keys, entry.category, entry.reason), (['9999ffff9999ffff'], 'coincidental', 'two parsers'))

    def test_drift_on_the_base_commit_does_not_fail_this_change(self):
        # Two merged changes left the base with a copy no entry holds, and an entry no copy matches.
        entries = [dataclasses.replace(entry, category='coincidental', reason='two parsers')
                   if 'tools/w.py' in entry.files else entry for entry in self.entries]
        drifted = self.changed('4444dddd4444dddd', key='9999ffff9999ffff')
        self.base = self.commit(drifted, entries)
        result = self.evaluate(drifted, entries)
        self.assertIn(('out of date', 'tools/w.py:40-48'), self.states(result))
        self.assertEqual((result.stale, len(result.orphans)), ([], 1))
        self.assertFalse(result.failed)
        self.assertIn('1 baseline entries matched no copy on the base commit', dup.summary_line(result))
        # update joins the two again: they are the only ones in these files.
        refreshed, notes = self.update(result, entries)
        self.assertEqual(self.entry(refreshed, 'tools/w.py', 'tools/x.py').reason, 'two parsers')
        self.assertIn('check that its reason still holds', notes[0])
        self.assertEqual(self.evaluate(drifted, refreshed).counts()['known'], 4)

    def test_more_tokens_is_grown(self):
        result = self.evaluate(self.changed('2222bbbb2222bbbb', tokens=95), self.entries)
        self.assertIn(('grown', 'fw/core/c.cpp:1-10'), self.states(result))
        self.assertTrue(result.failed)
        self.assertIn('grown: renamed, 95 tokens (recorded 70)', '\n'.join(dup.gate_lines(result)))

    def test_one_more_copy_of_the_same_text_is_new(self):
        # Equal copies share one key, so the key alone doesn't make the third one known.
        pairs = self.pairs + [dup.Pair('exact', 80, P('fw/core/a.cpp', 10, 20), P('tools/z.py', 1, 11), '1111aaaa1111aaaa')]
        result = self.evaluate(pairs, self.entries)
        found = [found for found in result.matches if found.state == 'new']
        self.assertEqual([match.new_places for match in found], [[P('tools/z.py', 1, 11)]])

    def test_a_new_copy_of_known_code_is_new(self):
        pairs = self.pairs + [dup.Pair('renamed', 60, P('fw/core/c.cpp', 1, 10), P('tools/z.py', 3, 12), '6666')]
        result = self.evaluate(pairs, self.entries)
        self.assertIn(('new', 'fw/core/c.cpp:1-10'), self.states(result))
        found = [found for found in result.matches if found.state == 'new'][0]
        self.assertEqual(found.new_places, [P('tools/z.py', 3, 12)])
        text = '\n'.join(dup.gate_lines(result))
        self.assertIn('new: a new place of a known copy', text)
        self.assertIn('tools/z.py:3-12  (new)', text)
        self.assertIn('python tools/dup.py accept tools/z.py:3 --category', text)

    def test_a_new_group_is_new(self):
        pairs = self.pairs + [dup.Pair('exact', 60, P('tools/p.py', 1, 9), P('tools/q.py', 1, 9), '7777')]
        result = self.evaluate(pairs, self.entries)
        self.assertIn(('new', 'tools/p.py:1-9'), self.states(result))
        self.assertTrue(result.failed)

    def test_a_removed_pair_is_stale_until_update(self):
        result = self.evaluate(self.without('4444dddd4444dddd'), self.entries)
        self.assertEqual([(item.whole, item.places) for item in result.stale],
                         [(True, [P('tools/w.py', 40, 48), P('tools/x.py', 2, 10)])])
        self.assertTrue(result.failed)
        self.assertIn('fix: python tools/dup.py update', '\n'.join(dup.gate_lines(result)))
        entries, _ = self.update(result)
        self.assertEqual(len(entries), 3)
        self.assertFalse(self.evaluate(self.without('4444dddd4444dddd'), entries).failed)

    def test_a_removed_copy_in_a_group_of_three(self):
        # c.cpp's copy goes: jscpd now reports d.cpp ~ e.qml, under a new key.
        pairs = self.without('2222bbbb2222bbbb')
        pairs = [pair for pair in pairs if pair.key != '3333cccc3333cccc']
        pairs.append(dup.Pair('renamed', 60, P('fw/drv/d.cpp', 5, 14), P('host/gui/e.qml', 7, 16), '8888'))
        result = self.evaluate(pairs, self.entries)
        self.assertIn(('changed', 'fw/drv/d.cpp:5-14'), self.states(result))
        self.assertEqual([(item.whole, item.places) for item in result.stale], [(False, [P('fw/core/c.cpp', 1, 10)])])
        self.assertTrue(result.failed)
        entries, _ = self.update(result)
        self.assertEqual(self.entry(entries, 'fw/drv/d.cpp', 'host/gui/e.qml').keys, ['8888'])
        self.assertFalse(self.evaluate(pairs, entries).failed)

    def test_a_renamed_file_in_a_group_of_three_keeps_its_keys(self):
        moved = P('fw/core/c_moved.cpp', 4, 13)
        pairs = self.changed('2222bbbb2222bbbb', a=moved)
        pairs = [dataclasses.replace(pair, a=moved) if pair.key == '3333cccc3333cccc' else pair for pair in pairs]
        result = self.evaluate(pairs, self.entries)
        self.assertIn(('changed', 'fw/core/c_moved.cpp:4-13'), self.states(result))
        self.assertEqual(result.stale, [])

    def test_duplicate_keys_stay_with_their_own_groups(self):
        # 1111... is the key of a.cpp ~ b.cpp and of g.cpp ~ h.cpp.
        result = self.evaluate(self.pairs, self.entries)
        holders = {str(found.group.places[0]): found.entries for found in result.matches if found.entries}
        self.assertNotEqual(holders['fw/core/a.cpp:10-20'], holders['fw/drv/g.cpp:3-9'])
        # b.cpp is renamed: the key is ambiguous, and the entry that shares a file is taken.
        pairs = [dataclasses.replace(pair, b=P('fw/core/b2.cpp', 30, 40)) if pair.a.file == 'fw/core/a.cpp'
                 and pair.kind == 'exact' else pair for pair in self.pairs]
        result = self.evaluate(pairs, self.entries)
        self.assertIn(('changed', 'fw/core/a.cpp:10-20'), self.states(result))
        self.assertEqual(result.stale, [])

    def joined(self, *reviews):
        """a.cpp ~ b.cpp and w.py ~ x.py, reviewed as given, join into one group of four."""
        entries = [dataclasses.replace(entry, category=reviews[0][0], reason=reviews[0][1])
                   if 'fw/core/a.cpp' in entry.files else
                   dataclasses.replace(entry, category=reviews[1][0], reason=reviews[1][1])
                   if 'tools/w.py' in entry.files else entry for entry in self.entries]
        self.base = self.commit(self.pairs, entries)
        pairs = self.pairs + [dup.Pair('exact', 60, P('fw/core/a.cpp', 10, 20), P('tools/w.py', 40, 48), '7777')]
        return pairs, entries, self.evaluate(pairs, entries)

    def test_a_joined_group_keeps_the_review_its_entries_share(self):
        pairs, entries, result = self.joined(('coincidental', 'two parsers'), ('coincidental', 'two parsers'))
        refreshed, _ = self.update(result, entries)
        entry = self.entry(refreshed, 'fw/core/a.cpp', 'fw/core/b.cpp', 'tools/w.py', 'tools/x.py')
        self.assertEqual((entry.category, entry.reason), ('coincidental', 'two parsers'))
        self.assertFalse(self.evaluate(pairs, refreshed).failed)

    def test_an_entry_taken_out_is_not_restored_under_a_category_that_is_gone(self):
        mine = [entry for entry in self.entries if 'tools/w.py' not in entry.files]
        for category, restored in (('coincidental', 1), ('existing', 0)):
            with self.subTest(category=category):
                self.base = self.commit(self.pairs, [dataclasses.replace(entry, category=category)
                                                     for entry in self.entries])
                refreshed, _ = self.update(self.evaluate(self.pairs, mine), mine)
                self.assertEqual(len(refreshed), len(mine) + restored)

    def test_a_joined_group_with_two_reviews_waits_for_accept(self):
        pairs, entries, result = self.joined(('coincidental', 'two drivers'), ('coincidental', 'two parsers'))
        refreshed, notes = self.update(result, entries)
        self.assertEqual(dup.dump_baseline(refreshed), dup.dump_baseline(entries))
        self.assertIn('left for accept', notes[0])
        self.assertIn('fix: it joins entries with different reasons; python tools/dup.py accept',
                      '\n'.join(dup.gate_lines(result)))
        accepted = dup.accept(self.paths, result, 'tools/w.py:41', 'coincidental', 'one table each', {})
        self.assertEqual(len(accepted), 3)
        self.assertFalse(self.evaluate(pairs, accepted).failed)

    def test_an_accepted_copy_edited_in_the_same_change(self):
        # The base commit has no such copy, so only the files tell update which entry it was.
        new = dup.Pair('exact', 60, P('tools/p.py', 1, 9), P('tools/q.py', 1, 9), '7777')
        entries = dup.accept(self.paths, self.evaluate([*self.pairs, new], self.entries), 'tools/p.py:2',
                             'coincidental', 'two parsers', {})
        pairs = [*self.pairs, dataclasses.replace(new, key='8888')]
        result = self.evaluate(pairs, entries)
        self.assertEqual((result.counts()['new'], result.counts()['stale']), (1, 1))
        refreshed, notes = self.update(result, entries)
        self.assertEqual(self.entry(refreshed, 'tools/p.py', 'tools/q.py').reason, 'two parsers')
        self.assertIn('check that its reason still holds', notes[0])
        self.assertFalse(self.evaluate(pairs, refreshed).failed)
        grown = [*self.pairs, dataclasses.replace(new, key='8888', tokens=61)]   # more tokens: accept decides
        refreshed, _ = self.update(self.evaluate(grown, entries), entries)
        self.assertEqual(self.evaluate(grown, refreshed).counts()['new'], 1)

    def test_without_a_base_commit_an_edited_copy_fails(self):
        self.base = None
        self.assertFalse(self.evaluate(self.pairs, self.entries).failed)
        result = self.evaluate(self.changed('4444dddd4444dddd', key='9999ffff9999ffff'), self.entries)
        self.assertTrue(result.failed)
        self.assertIn('note: no base commit', '\n'.join(dup.gate_lines(result)))

    def test_an_explicit_base_outside_git_is_an_error(self):
        self.assertIsNone(dup.base_commit(self.dir))
        with self.assertRaisesRegex(dup.DupError, 'no base commit HEAD'):
            dup.base_commit(self.dir, 'HEAD')

    def test_update_leaves_new_and_grown_copies_for_accept(self):
        pairs = self.changed('2222bbbb2222bbbb', tokens=95) + \
            [dup.Pair('exact', 60, P('tools/p.py', 1, 9), P('tools/q.py', 1, 9), '7777')]
        result = self.evaluate(pairs, self.entries)
        entries, _ = self.update(result)
        self.assertEqual(dup.dump_baseline(entries), dup.dump_baseline(self.entries))


class BaseTest(MatchBase):
    """What the base commit decides: dropped entries, drift, and which copy a changed one was."""

    AB = (P('a.c', 10, 20), P('b.c', 30, 40))

    def group(self, key, *places, tokens=80):
        return dup.Group(sorted(places), [(key, 0, 1)], 'exact', tokens)

    def entry_for(self, group, reason='two parsers'):
        return dup.entry_of(group, 'coincidental', reason)

    def compare(self, groups, entries, base):
        matches, stale, orphans = dup.compare(groups, entries, base)
        return [found.state for found in matches], len(stale), len(orphans)

    def test_an_entry_this_change_took_out_fails_and_update_restores_it(self):
        entries = [dataclasses.replace(entry, category='coincidental', reason='two parsers') for entry in self.entries]
        self.base = self.commit(self.pairs, entries)
        for left in (entries[1:], []):   # a bad merge of the file, and no file
            with self.subTest(left=len(left)):
                result = self.evaluate(self.pairs, left)
                self.assertEqual(result.counts()['changed'], 4 - len(left))
                self.assertTrue(result.failed)
                self.assertIn('this change took out the entry of a known copy', '\n'.join(dup.gate_lines(result)))
                self.assertEqual(dup.dump_baseline(self.update(result, left)[0]), dup.dump_baseline(entries))
        edited = self.changed('4444dddd4444dddd', key='9999ffff9999ffff')   # edited and taken out
        left = [entry for entry in entries if 'tools/w.py' not in entry.files]
        result = self.evaluate(edited, left)
        self.assertEqual(result.counts()['changed'], 1)
        self.assertEqual(self.entry(self.update(result, left)[0], 'tools/w.py', 'tools/x.py').reason, 'two parsers')

    def test_a_new_copy_at_the_old_lines_of_a_known_one_is_new(self):
        old = self.group('K1', *self.AB)
        entries = [self.entry_for(old)]
        above = self.group('K7', P('a.c', 9, 19), P('b.c', 28, 38), tokens=60)
        down = self.group('K1', P('a.c', 21, 31), P('b.c', 41, 51))
        diff = {'a.c': ('a.c', [(8, 0, 9, 11)]), 'b.c': ('b.c', [(27, 0, 28, 11)])}
        self.assertEqual(self.compare([above, down], entries, dup.Base([old], entries, diff)), (['new', 'known'], 0, 0))

    def test_one_old_place_does_not_vouch_for_a_copy_of_other_code(self):
        # a ~ b is pasted into z.c, over lines of y ~ z.
        ab, yz = self.group('K1', *self.AB), self.group('K2', P('y.c', 1, 9), P('z.c', 1, 9))
        entries = [self.entry_for(ab), self.entry_for(yz, 'other')]
        pasted = dup.Group([*self.AB, P('z.c', 1, 11)], [('K1', 0, 1), ('K3', 0, 2)], 'renamed', 80)
        diff = {'z.c': ('z.c', [(1, 1, 1, 12)])}
        states, _, _ = self.compare([pasted], entries, dup.Base([ab, yz], entries, diff))
        self.assertEqual(states, ['new'])

    def test_a_known_text_in_other_files_is_new(self):
        old, other = self.group('K1', *self.AB), self.group('K1', P('c.c', 1, 9), P('d.c', 1, 9))
        entries = [self.entry_for(old)]
        self.assertEqual(self.compare([other], entries, dup.Base([], entries)), (['new'], 0, 1))   # an orphan's text
        self.assertEqual(self.compare([old, other], [], dup.Base([old], [])), (['out of date', 'new'], 0, 0))

    def test_copies_moved_and_edited_in_one_file_keep_their_own_reasons(self):
        old = [self.group(f'K{n}', P('t.c', 10 * n, 10 * n + 5), P('t.c', 10 * n + 100, 10 * n + 105)) for n in (1, 2)]
        entries = [self.entry_for(group, f'case {n}') for n, group in enumerate(old, 1)]
        moved = [self.group(f'N{n}', P('t.c', 10 * n + 300, 10 * n + 305), P('t.c', 10 * n + 400, 10 * n + 405))
                 for n in (1, 2)]
        base = dup.Base(old, entries, {'t.c': ('t.c', [(0, 0, 1, 300), (12, 1, 312, 1), (22, 1, 322, 1)])})
        matches, stale, orphans = dup.compare(moved, entries, base)
        self.assertEqual([found.state for found in matches], ['changed', 'changed'])
        refreshed, _ = dup.refreshed(entries, matches, stale, orphans)
        self.assertEqual({entry.keys[0]: entry.reason for entry in refreshed}, {'N1': 'case 1', 'N2': 'case 2'})

    def test_a_dropped_review_is_printed(self):
        # Cut from its lines, edited and pasted elsewhere, and longer now: update can't tell it is the same copy.
        old = self.group('K1', *self.AB)
        entries = [self.entry_for(old)]
        base = dup.Base([old], entries, {'a.c': ('a.c', [(10, 11, 9, 0)]), 'b.c': ('b.c', [(30, 11, 29, 0)])})
        matches, stale, orphans = dup.compare([self.group('N1', P('a.c', 70, 81), P('b.c', 90, 101), tokens=81)],
                                              entries, base)
        self.assertEqual((matches[0].state, len(stale)), ('new', 1))
        refreshed, notes = dup.refreshed(entries, matches, stale, orphans)
        self.assertEqual(refreshed, [])
        self.assertEqual(notes, ['dropped the coincidental entry of a.c ~ b.c, which no copy matches: "two parsers"'])

    def test_leftovers_on_the_base_do_not_fail_this_change(self):
        ab = self.group('K1', *self.AB)
        good = self.entry_for(ab)
        three = dup.Entry(['a.c', 'b.c', 'x.c'], ['K1', 'K1'], 'exact', 80, 'coincidental', 'three')
        short = dataclasses.replace(good, tokens=70)
        cd = self.group('K1', P('c.c', 1, 9), P('d.c', 1, 9))
        for name, groups, entries, expected in (
                ('a leftover entry', [ab], [good, three], (['known'], 0, 1)),
                ('the same entry twice', [ab], [good, self.entry_for(ab, 'other')], (['known'], 0, 1)),
                ('a shared key', [ab, cd], [good], (['known', 'out of date'], 0, 0)),
                ('too few tokens', [ab], [short], (['out of date'], 0, 0))):
            with self.subTest(name):
                self.assertEqual(self.compare(groups, entries, dup.Base(groups, entries)), expected)
        self.assertEqual(self.compare([ab], [good, three], dup.Base([ab], [good])), (['known'], 1, 0))   # this change's

    def test_lines_follow_the_diff(self):
        diff = dup.read_diff('\n'.join((
            'diff --git a/a.c b/a2.c', 'rename from a.c', 'rename to a2.c', '--- a/a.c', '+++ b/a2.c',
            '@@ -4,0 +5,3 @@', '+one', '+++ b/not a header', '+three', '@@ -12 +15,2 @@ f()', '--- a/nor this',
            '+x', '+y', '@@ -20,3 +23,0 @@', '-a', '-b', '-c',
            'diff --git a/gone.c b/gone.c', '--- a/gone.c', '+++ /dev/null', '@@ -1,9 +0,0 @@', *['-x'] * 9,
            'diff --git a/m.c b/n.c', 'similarity index 100%', 'rename from m.c', 'rename to n.c', '')))
        base = dup.Base([], [], diff)
        for place, now in ((P('a.c', 1, 4), P('a2.c', 1, 4)),         # above every change
                           (P('a.c', 5, 9), P('a2.c', 8, 12)),        # moved down
                           (P('a.c', 10, 14), P('a2.c', 13, 18)),     # an edit inside it
                           (P('a.c', 12, 14), P('a2.c', 15, 18)),     # an edit of its first line
                           (P('a.c', 19, 21), P('a2.c', 23, 23)),     # its end is gone
                           (P('a.c', 20, 22), None), (P('a.c', 30, 35), P('a2.c', 31, 36)),
                           (P('gone.c', 1, 9), None), (P('m.c', 3, 9), P('n.c', 3, 9)), (P('z.c', 3, 9), P('z.c', 3, 9))):
            with self.subTest(str(place)):
                self.assertEqual(base.now(place), now)


class AcceptTest(MatchBase):
    def accept(self, pairs, where, category, reason='', **extra):
        result = self.evaluate(pairs, self.entries)
        return dup.accept(self.paths, result, where, category, reason, extra)

    def new_pairs(self):
        return self.pairs + [dup.Pair('exact', 60, P('tools/p.py', 1, 9), P('tools/q.py', 1, 9), '7777')]

    def test_accept_records_a_new_copy(self):
        entries = self.accept(self.new_pairs(), 'tools/q.py:4', 'coincidental', 'two parsers that drift apart')
        entry = self.entry(entries, 'tools/p.py', 'tools/q.py')
        self.assertEqual((entry.category, entry.reason, entry.keys),
                         ('coincidental', 'two parsers that drift apart', ['7777']))
        self.assertFalse(self.evaluate(self.new_pairs(), entries).failed)

    def test_accept_replaces_the_entry_of_a_grown_copy(self):
        pairs = self.changed('2222bbbb2222bbbb', tokens=95)
        entries = self.accept(pairs, 'fw/drv/d.cpp:6', 'temporary', 'split in X2', issue='https://example.test/1',
                              expires='2027-03-01')
        self.assertEqual(len(entries), 4)
        entry = self.entry(entries, 'fw/core/c.cpp', 'fw/drv/d.cpp', 'host/gui/e.qml')
        self.assertEqual((entry.tokens, entry.extra), (95, {'issue': 'https://example.test/1', 'expires': '2027-03-01'}))

    def test_two_groups_that_come_from_one_entry_are_accepted_in_turn(self):
        # #463: accepting one used to drop the entry the other still needed, so they failed in turns.
        left = dup.Pair('exact', 90, P('tools/w.py', 40, 44), P('tools/x.py', 2, 6), 'aaaa')
        right = dup.Pair('exact', 90, P('tools/w.py', 45, 48), P('tools/x.py', 7, 10), 'bbbb')
        pairs = [*self.without('4444dddd4444dddd'), left, right]
        for where in ('tools/w.py:41', 'tools/w.py:46'):
            self.assertTrue(self.evaluate(pairs, self.entries).failed)
            self.entries = self.accept(pairs, where, 'coincidental', 'two parsers')
        self.assertEqual(self.evaluate(pairs, self.entries).counts()['known'], 5)
        self.assertFalse(self.evaluate(pairs, self.entries).failed)

    def test_refusals(self):
        for where, category, reason, extra, message in (
                ('tools/q.py:4', 'existing', '', {}, "unknown category 'existing'"),
                ('tools/q.py:4', 'coincidental', '', {}, 'needs a reason'),
                ('tools/q.py:4', 'temporary', 'soon', {'issue': 'https://x.test/2'}, 'needs expires'),
                ('tools/q.py:4', 'per-mcu-hot-path', 'fast', {}, 'needs measurement'),
                ('tools/q.py', 'coincidental', 'why', {}, 'expected FILE:LINE'),
                ('tools/q.py:40', 'coincidental', 'why', {}, 'in no copy'),
                ('fw/core/a.cpp:12', 'coincidental', 'why', {}, 'known copy already')):
            with self.subTest(message=message), self.assertRaisesRegex(dup.DupError, message):
                self.accept(self.new_pairs(), where, category, reason, **extra)


class BaselineFileTest(Folder):
    def test_the_file_round_trips_sorted(self):
        entries = self.init()
        text = (self.dir / dup.BASELINE).read_text(encoding='utf-8')
        self.assertTrue(text.splitlines()[2:4] == ['version: 2', 'groups:'])
        self.assertIn('    files:\n      - fw/core/c.cpp\n      - fw/drv/d.cpp\n', text)
        self.assertIn('    keys:\n      - "2222bbbb2222bbbb"\n', text)
        self.assertEqual(dup.dump_baseline(entries), text)
        self.assertEqual([entry.files[0] for entry in entries],
                         ['fw/core/a.cpp', 'fw/core/c.cpp', 'fw/drv/g.cpp', 'tools/w.py'])

    def test_the_category_field_rules(self):
        one_of = ' (one of ' + ', '.join(dup.CATEGORIES) + ')'
        cases = (('coincidental', 'why', {}, []),
                 ('coincidental', '', {}, ['coincidental needs a reason']),
                 ('per-mcu-hot-path', 'why', {'measurement': '2.1 us vs 3.4 us per call'}, []),
                 ('per-mcu-hot-path', 'why', {}, ['per-mcu-hot-path needs measurement']),
                 ('temporary', 'why', {'issue': 'https://x.test/1', 'expires': 'when X2 merges'}, []),
                 ('temporary', 'why', {'issue': 'x.test/1', 'expires': '2027-01-01'}, ['issue must be the tracking issue URL (https://...)']),
                 ('coincidental', 'why', {'issue': 'https://x.test/1'}, ['coincidental takes no issue']),
                 ('nice', 'why', {}, ["unknown category 'nice'" + one_of]),
                 ('', 'why', {}, ['needs a category' + one_of]))
        for category, reason, extra, problems in cases:
            with self.subTest(category=category, extra=extra):
                self.assertEqual(dup.field_problems(category, reason, extra), problems)

    def test_bad_files_name_the_group(self):
        self.init()
        good = (self.dir / dup.BASELINE).read_text(encoding='utf-8')
        named = r'groups\[0\]: fw/core/a\.cpp ~ fw/core/b\.cpp: '
        for old, new, message in (('reason: "two modules"', 'reason: ""', named + 'coincidental needs a reason'),
                                  ('category: coincidental', 'category: existing',
                                   named + "unknown category 'existing'"),
                                  ('    category: coincidental\n', '', named + 'needs a category'),
                                  ('- "1111aaaa1111aaaa"', '- 1111', r'groups\[0\]: needs the keys'),
                                  ('kind: exact', 'kind: similar', 'kind must be'),
                                  ('version: 2', 'version: 1', 'expected version: 2'),
                                  ('    tokens: 80\n', '    tokens: 80\n    owner: me\n', 'unknown fields owner')):
            with self.subTest(message=message):
                (self.dir / dup.BASELINE).write_text(good.replace(old, new, 1), encoding='utf-8')
                with self.assertRaisesRegex(dup.DupError, message):
                    dup.load_baseline(self.paths)

    def test_a_base_commits_categories_are_not_checked(self):
        self.init()
        path = self.dir / dup.BASELINE
        path.write_text(path.read_text(encoding='utf-8').replace('category: coincidental\n    reason: "two modules"',
                                                                 'category: existing\n    reason: ""', 1),
                        encoding='utf-8')
        entries = dup.load_baseline(self.paths, reviews=False)
        self.assertEqual([entry.category for entry in entries], ['existing'] + ['coincidental'] * 3)

    def test_no_file_is_an_empty_baseline(self):
        self.assertEqual(dup.load_baseline(self.paths), [])

    def test_quoting_keeps_numbers_and_words_strings(self):
        import yaml
        for text in ('fw/a.cpp', '12345', 'yes', 'a b.cpp', '1e5', 'null'):
            self.assertEqual(yaml.safe_load(f'x: {dup.quoted(text)}')['x'], text)

    def test_expired_temporary_entries(self):
        entries = self.init()
        entries[0] = dataclasses.replace(entries[0], category='temporary', reason='r',
                                         extra={'issue': 'https://x.test/1', 'expires': '2026-01-01'})
        entries[1] = dataclasses.replace(entries[1], category='temporary', reason='r',
                                         extra={'issue': 'https://x.test/2', 'expires': 'when X2 merges'})
        self.assertEqual(dup.expired(entries, datetime.date(2026, 6, 1)), [entries[0]])
        self.assertEqual(dup.expired(entries, datetime.date(2025, 6, 1)), [])


class CommandTest(Folder):
    """main() with jscpd replaced by the canned reports."""

    def run_main(self, *argv):
        def fake_jscpd(paths, level, program, components):
            out = paths.level_dir(level)
            out.mkdir(parents=True, exist_ok=True)
            for name in (dup.JSON_REPORT, dup.SARIF_REPORT):   # the level's run and, past the gate, the gate's
                shutil.copy(DATA / name, out / name)
                shutil.copy(DATA / name, out / name.replace(dup.REPORT_NAME, dup.GATE_NAME))
            return out
        read_pairs = dup.read_pairs
        out = io.StringIO()
        with mock.patch.object(dup, 'run_jscpd', side_effect=fake_jscpd), \
                mock.patch.object(dup, 'Paths', return_value=self.paths), \
                mock.patch.object(dup, 'read_pairs', side_effect=lambda folder, root=None, name=dup.REPORT_NAME:
                                  read_pairs(folder, 'C:/repo', name)), \
                mock.patch('sys.stderr', new_callable=io.StringIO) as err:
            code = dup.main([*argv, '--jscpd', 'jscpd'], out=out)
        return code, out.getvalue() + err.getvalue()

    def test_gate_fails_without_a_baseline_and_passes_with_one(self):
        code, text = self.run_main('gate')
        self.assertEqual(code, 1)
        self.assertIn('4 new', text)
        self.init()
        code, text = self.run_main('gate')
        self.assertEqual(code, 0, text)
        self.assertIn('4 known', text)

    def test_every_command_refuses_an_entry_without_a_real_category(self):
        self.init()
        path = self.dir / dup.BASELINE
        path.write_text(path.read_text(encoding='utf-8').replace('category: coincidental', 'category: existing', 2),
                        encoding='utf-8')
        before = path.read_text(encoding='utf-8')
        self.assertEqual(before.count('category: existing'), 2)
        for command in ('gate', 'update'):
            with self.subTest(command=command):
                code, text = self.run_main(command)
                self.assertEqual(code, 2)
                self.assertIn("groups[0]: fw/core/a.cpp ~ fw/core/b.cpp: unknown category 'existing'", text)
                self.assertIn('groups[1]: fw/core/c.cpp ~ ', text)   # all of them in one run
        self.assertEqual(path.read_text(encoding='utf-8'), before)

    def test_update_without_a_base_commit_drops_nothing(self):
        self.init()
        path = self.dir / dup.BASELINE
        text = path.read_text(encoding='utf-8').replace('4444dddd4444dddd', '9999ffff9999ffff')   # an edited copy
        path.write_text(text, encoding='utf-8')
        code, printed = self.run_main('update')
        self.assertEqual(code, 2)
        self.assertIn('no base commit to compare with', printed)
        self.assertEqual(path.read_text(encoding='utf-8'), text)

    def test_nightly_reports_and_never_fails(self):
        code, text = self.run_main('nightly')
        self.assertEqual(code, 0, text)
        self.assertIn('1 near-miss and 1 semantic groups reported', text)


if __name__ == '__main__':
    unittest.main()
