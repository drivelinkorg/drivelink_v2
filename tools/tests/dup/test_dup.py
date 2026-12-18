"""tools/dup.py on canned jscpd reports (data/basic): joining, groups, matching and the baseline."""
import dataclasses
import datetime
import io
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import dup  # noqa: E402

DATA = Path(__file__).resolve().parent / 'data' / 'basic'
P = dup.Place


def canned_pairs():
    return dup.read_pairs(DATA, root='C:/repo')


class Folder(unittest.TestCase):
    """A temporary settings folder with the canned components and no baseline."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)
        shutil.copy(DATA / 'components.yaml', self.dir / dup.COMPONENTS)
        (self.dir / dup.CONFIG).write_text('{"ignore": ["out/**"]}', encoding='utf-8')
        self.paths = dup.Paths(root=self.dir, dup_dir=self.dir, out=self.dir / 'out')
        self.components = dup.load_components(self.paths)

    def evaluate(self, pairs, entries=None, level='gate'):
        return dup.evaluate(self.paths, level, pairs, entries or [], self.components)

    def init(self, pairs=None):
        """The baseline update --init would write, read back."""
        result = self.evaluate(canned_pairs() if pairs is None else pairs)
        entries = [dup.sorted_entry(found.group) for found in result.matches if found.group.kind in dup.GATE_KINDS]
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

    def test_a_renamed_file_is_out_of_date_and_update_follows_it(self):
        pairs = self.changed('1111aaaa1111aaaa', b=P('fw/core/b_renamed.cpp', 30, 40))
        pairs = [pair for pair in pairs if pair.a.file != 'fw/drv/g.cpp'] + \
            [pair for pair in self.pairs if pair.a.file == 'fw/drv/g.cpp']   # only the a.cpp pair moved
        result = self.evaluate(pairs, self.entries)
        self.assertIn(('out of date', 'fw/core/a.cpp:10-20'), self.states(result))
        self.assertFalse(result.failed)
        entries, _ = dup.refreshed(self.entries, result.matches, result.stale)
        self.assertIn(P('fw/core/b_renamed.cpp', 30, 40), [place for entry in entries for place in entry.places])
        self.assertNotIn(P('fw/core/b.cpp', 30, 40), [place for entry in entries for place in entry.places])

    def test_an_edit_inside_a_copy_is_out_of_date(self):
        result = self.evaluate(self.changed('2222bbbb2222bbbb', key='9999ffff9999ffff', b=P('fw/drv/d.cpp', 5, 15)),
                               self.entries)
        self.assertIn(('out of date', 'fw/core/c.cpp:1-10'), self.states(result))
        self.assertFalse(result.failed)

    def test_more_tokens_is_grown(self):
        result = self.evaluate(self.changed('2222bbbb2222bbbb', tokens=95), self.entries)
        self.assertIn(('grown', 'fw/core/c.cpp:1-10'), self.states(result))
        self.assertTrue(result.failed)
        self.assertIn('grown: renamed, 95 tokens (recorded 70)', '\n'.join(dup.gate_lines(result)))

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
        entries, _ = dup.refreshed(self.entries, result.matches, result.stale)
        self.assertEqual(len(entries), 3)
        self.assertFalse(self.evaluate(self.without('4444dddd4444dddd'), entries).failed)

    def test_a_removed_copy_in_a_group_of_three(self):
        # c.cpp's copy goes: jscpd now reports d.cpp ~ e.qml, under a new key.
        pairs = self.without('2222bbbb2222bbbb')
        pairs = [pair for pair in pairs if pair.key != '3333cccc3333cccc']
        pairs.append(dup.Pair('renamed', 60, P('fw/drv/d.cpp', 5, 14), P('host/gui/e.qml', 7, 16), '8888'))
        result = self.evaluate(pairs, self.entries)
        self.assertIn(('out of date', 'fw/drv/d.cpp:5-14'), self.states(result))
        self.assertEqual([(item.whole, item.places) for item in result.stale], [(False, [P('fw/core/c.cpp', 1, 10)])])
        self.assertTrue(result.failed)
        entries, _ = dup.refreshed(self.entries, result.matches, result.stale)
        group = [entry for entry in entries if P('fw/drv/d.cpp', 5, 14) in entry.places][0]
        self.assertEqual((group.places, group.keys), ([P('fw/drv/d.cpp', 5, 14), P('host/gui/e.qml', 7, 16)],
                                                      [('8888', 0, 1)]))
        self.assertFalse(self.evaluate(pairs, entries).failed)

    def test_a_renamed_file_in_a_group_of_three_keeps_its_keys(self):
        moved = P('fw/core/c_moved.cpp', 4, 13)
        pairs = self.changed('2222bbbb2222bbbb', a=moved)
        pairs = [dataclasses.replace(pair, a=moved) if pair.key == '3333cccc3333cccc' else pair for pair in pairs]
        result = self.evaluate(pairs, self.entries)
        self.assertIn(('out of date', 'fw/core/c_moved.cpp:4-13'), self.states(result))
        self.assertEqual(result.stale, [])

    def test_duplicate_keys_stay_with_their_own_groups(self):
        # 1111... is the key of a.cpp ~ b.cpp and of g.cpp ~ h.cpp.
        result = self.evaluate(self.pairs, self.entries)
        holders = {str(found.group.places[0]): found.entries for found in result.matches if found.entries}
        self.assertNotEqual(holders['fw/core/a.cpp:10-20'], holders['fw/drv/g.cpp:3-9'])
        # g.cpp's copy moved down: the key is ambiguous, but g.cpp ~ h.cpp still overlaps its entry.
        pairs = [dataclasses.replace(pair, a=P('fw/drv/g.cpp', 5, 11)) if pair.a.file == 'fw/drv/g.cpp'
                 and pair.kind == 'exact' else pair for pair in self.pairs]
        result = self.evaluate(pairs, self.entries)
        self.assertIn(('out of date', 'fw/drv/g.cpp:5-11'), self.states(result))
        self.assertEqual(result.stale, [])

    def test_a_category_survives_update(self):
        entries = [dataclasses.replace(entry, category='coincidental', reason='different protocols')
                   if entry.places[0].file == 'fw/core/c.cpp' else entry for entry in self.entries]
        result = self.evaluate(self.changed('2222bbbb2222bbbb', b=P('fw/drv/d.cpp', 6, 15)), entries)
        refreshed, _ = dup.refreshed(entries, result.matches, result.stale)
        group = [entry for entry in refreshed if entry.places[0].file == 'fw/core/c.cpp'][0]
        self.assertEqual((group.category, group.reason, group.places[1]),
                         ('coincidental', 'different protocols', P('fw/drv/d.cpp', 6, 15)))

    def test_update_leaves_new_and_grown_copies_for_accept(self):
        pairs = self.changed('2222bbbb2222bbbb', tokens=95) + \
            [dup.Pair('exact', 60, P('tools/p.py', 1, 9), P('tools/q.py', 1, 9), '7777')]
        result = self.evaluate(pairs, self.entries)
        entries, _ = dup.refreshed(self.entries, result.matches, result.stale)
        self.assertEqual(dup.dump_baseline(entries), dup.dump_baseline(self.entries))


class AcceptTest(MatchBase):
    def accept(self, pairs, where, category, reason='', **extra):
        result = self.evaluate(pairs, self.entries)
        return dup.accept(self.paths, result, where, category, reason, extra)

    def new_pairs(self):
        return self.pairs + [dup.Pair('exact', 60, P('tools/p.py', 1, 9), P('tools/q.py', 1, 9), '7777')]

    def test_accept_records_a_new_copy(self):
        entries = self.accept(self.new_pairs(), 'tools/q.py:4', 'coincidental', 'two parsers that drift apart')
        group = [entry for entry in entries if entry.places[0].file == 'tools/p.py'][0]
        self.assertEqual((group.category, group.reason, group.keys), ('coincidental', 'two parsers that drift apart',
                                                                       [('7777', 0, 1)]))
        self.assertFalse(self.evaluate(self.new_pairs(), entries).failed)

    def test_accept_replaces_the_entry_of_a_grown_copy(self):
        pairs = self.changed('2222bbbb2222bbbb', tokens=95)
        entries = self.accept(pairs, 'fw/drv/d.cpp:6', 'temporary', 'split in X2', issue='https://example.test/1',
                              expires='2027-03-01')
        self.assertEqual(len(entries), 4)
        group = [entry for entry in entries if entry.places[0].file == 'fw/core/c.cpp'][0]
        self.assertEqual((group.tokens, group.extra), (95, {'issue': 'https://example.test/1', 'expires': '2027-03-01'}))

    def test_refusals(self):
        for where, category, reason, extra, message in (
                ('tools/q.py:4', 'existing', '', {}, 'refuses existing'),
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
        self.assertTrue(text.splitlines()[2:4] == ['version: 1', 'groups:'])
        self.assertIn('      - {file: fw/core/c.cpp, lines: [1, 10]}', text)
        self.assertIn('      - {key: "2222bbbb2222bbbb", places: [0, 1]}', text)
        self.assertEqual(dup.dump_baseline(entries), text)
        self.assertEqual([entry.places[0].file for entry in entries],
                         ['fw/core/a.cpp', 'fw/core/c.cpp', 'fw/drv/g.cpp', 'tools/w.py'])

    def test_the_category_field_rules(self):
        cases = (('existing', '', {}, []),
                 ('coincidental', 'why', {}, []),
                 ('coincidental', '', {}, ['coincidental needs a reason']),
                 ('per-mcu-hot-path', 'why', {'measurement': '2.1 us vs 3.4 us per call'}, []),
                 ('per-mcu-hot-path', 'why', {}, ['per-mcu-hot-path needs measurement']),
                 ('temporary', 'why', {'issue': 'https://x.test/1', 'expires': 'when X2 merges'}, []),
                 ('temporary', 'why', {'issue': 'x.test/1', 'expires': '2027-01-01'}, ['issue must be the tracking issue URL (https://...)']),
                 ('existing', '', {'issue': 'https://x.test/1'}, ['existing takes no issue']),
                 ('nice', 'why', {}, ["unknown category 'nice' (one of " + ', '.join(dup.CATEGORIES) + ')']))
        for category, reason, extra, problems in cases:
            with self.subTest(category=category, extra=extra):
                self.assertEqual(dup.field_problems(category, reason, extra), problems)

    def test_bad_files_name_the_group(self):
        self.init()
        good = (self.dir / dup.BASELINE).read_text(encoding='utf-8')
        for old, new, message in (('category: existing\n    reason: ""', 'category: coincidental\n    reason: ""',
                                   r'groups\[0\]: coincidental needs a reason'),
                                  ('places: [0, 1]', 'places: [1, 1]', r'groups\[0\]: a key needs'),
                                  ('kind: exact', 'kind: similar', 'kind must be'),
                                  ('version: 1', 'version: 2', 'version: 1'),
                                  ('    tokens: 80\n', '    tokens: 80\n    owner: me\n', 'unknown fields owner')):
            with self.subTest(message=message):
                (self.dir / dup.BASELINE).write_text(good.replace(old, new, 1), encoding='utf-8')
                with self.assertRaisesRegex(dup.DupError, message):
                    dup.load_baseline(self.paths)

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

    def test_gate_fails_without_a_baseline_and_passes_after_init(self):
        code, text = self.run_main('gate')
        self.assertEqual(code, 1)
        self.assertIn('4 new', text)
        code, text = self.run_main('update', '--init')
        self.assertEqual(code, 0, text)
        code, text = self.run_main('gate')
        self.assertEqual(code, 0, text)
        self.assertIn('4 known', text)

    def test_init_refuses_an_existing_baseline(self):
        self.run_main('update', '--init')
        before = (self.dir / dup.BASELINE).read_text(encoding='utf-8')
        code, text = self.run_main('update', '--init')
        self.assertEqual(code, 2)
        self.assertIn('update --init records only the first baseline', text)
        self.assertEqual((self.dir / dup.BASELINE).read_text(encoding='utf-8'), before)

    def test_nightly_reports_and_never_fails(self):
        code, text = self.run_main('nightly')
        self.assertEqual(code, 0, text)
        self.assertIn('1 near-miss and 1 semantic groups reported', text)


if __name__ == '__main__':
    unittest.main()
