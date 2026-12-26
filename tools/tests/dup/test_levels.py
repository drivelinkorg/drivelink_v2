"""tools/dup.py beyond the gate: the levels' jscpd runs, the model, the trend,
the tracking issue, the MCP server and the passthrough (design §7-§9)."""
import io
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_dup import Folder, dup   # test_dup puts tools/ on the path


def fake_jscpd(calls, fail=(), error='not a git repository'):
    """subprocess.run for run_pass: records each command line and writes empty reports, except for `fail`."""
    def run(argv, cwd=None, **_):
        calls.append(argv)
        out = Path(argv[argv.index('--output') + 1])
        name = argv[argv.index('--report-name') + 1]
        if name in fail:
            return subprocess.CompletedProcess(argv, 1, '', error)
        (out / (name + '.json')).write_text('{"duplicates": []}', encoding='utf-8')
        if 'sarif' in argv[argv.index('--reporters') + 1]:
            (out / (name + '.sarif')).write_text('{"runs": []}', encoding='utf-8')
        if 'html' in argv[argv.index('--reporters') + 1]:
            (out / (name + '.html')).write_text('<html></html>', encoding='utf-8')
        return subprocess.CompletedProcess(argv, 0, '', '')
    return run


class RunsTest(Folder):
    """run_jscpd's jscpd command lines, with jscpd replaced by a fake that writes empty reports."""

    def runs(self, level, cache=None):
        calls, log = [], io.StringIO()
        with mock.patch.object(dup.subprocess, 'run', side_effect=fake_jscpd(calls)), \
                mock.patch.object(dup, 'cache_root', return_value=cache):
            out = dup.run_jscpd(self.paths, level, 'jscpd', self.components, log=log)
        return calls, out, log.getvalue()

    def names(self, calls):
        return [argv[argv.index('--report-name') + 1] for argv in calls]

    def test_the_gate_is_one_run(self):
        calls, _, _ = self.runs('gate')
        self.assertEqual(self.names(calls), [dup.REPORT_NAME])
        self.assertEqual(calls[0][:3], ['jscpd', '--config', str(self.paths.config)])
        self.assertIn('json,sarif', calls[0])

    def test_nightly_runs_the_gate_then_its_presets_with_html(self):
        calls, out, _ = self.runs('nightly')
        self.assertEqual(self.names(calls), [dup.GATE_NAME, dup.REPORT_NAME])
        self.assertNotIn('--similarity', calls[0])
        for arg in dup.LEVEL_ARGS['nightly']:
            self.assertIn(arg, calls[1])
        self.assertIn('json,sarif,html', calls[1])
        self.assertTrue((out / dup.HTML_DIR / 'index.html').is_file())
        self.assertFalse((out / (dup.REPORT_NAME + '.html')).exists())

    def test_deep_downloads_a_missing_model_and_adds_the_trend(self):
        calls, _, log = self.runs('deep', cache=self.dir / 'cache')
        self.assertEqual(self.names(calls), [dup.GATE_NAME, dup.REPORT_NAME, dup.HISTORY_NAME])
        self.assertIn('--semantic-download', calls[1])
        self.assertIn('downloading the embedding model', log)
        self.assertIn('--history', calls[2])
        self.assertIn(f'--history-limit={dup.HISTORY_LIMIT}', calls[2])
        self.assertNotIn('--semantic', calls[2])

    def test_deep_with_the_model_downloads_nothing(self):
        cache = self.dir / 'cache'
        folder = dup.model_dir(cache)
        folder.mkdir(parents=True)
        for name in dup.MODEL_FILES:
            (folder / name).write_text('x', encoding='utf-8')
        calls, _, log = self.runs('deep', cache=cache)
        self.assertNotIn('--semantic-download', calls[1])
        self.assertEqual(log, '')

    def test_a_failed_trend_leaves_the_reports(self):
        log = io.StringIO()
        with mock.patch.object(dup.subprocess, 'run', side_effect=fake_jscpd([], fail=[dup.HISTORY_NAME])), \
                mock.patch.object(dup, 'model_missing', return_value=False):
            out = dup.run_jscpd(self.paths, 'deep', 'jscpd', self.components, log=log)
        self.assertIn('dup deep: no trend', log.getvalue())
        self.assertTrue((out / dup.JSON_REPORT).is_file())
        self.assertEqual(dup.read_history(out), [])
        self.assertEqual(dup.read_history_note(out, []), 'jscpd --history exited 1: not a git repository')

    def test_a_failed_history_pass_gives_the_reason_in_each_report(self):
        # What jscpd 5.4.4 prints on Windows for a commit holding a reserved file name.
        reason = "error: invalid path 'guide/src/content/docs/concepts/aux.mdx'"
        printed = ("Error: --history: could not check out '4766b594c93210b96b8df584733dc70a9ae0b16e': "
                   'Preparing worktree (detached HEAD 4766b594)\n'
                   f"{reason}\nfatal: Could not reset index file to revision 'HEAD'.\n")
        fake = fake_jscpd([], fail=[dup.HISTORY_NAME], error=printed)
        with mock.patch.object(dup.subprocess, 'run', side_effect=fake), \
                mock.patch.object(dup, 'model_missing', return_value=False), \
                mock.patch.object(dup, 'line_counts', return_value={}), \
                mock.patch.object(dup, 'add_cochanges', return_value=''), \
                mock.patch.object(dup, 'scan_base', return_value=None), \
                mock.patch('sys.stdout', io.StringIO()):
            result = dup.scan(self.paths, 'deep', 'jscpd')
            dup.write_reports(result)
        expected = f'jscpd --history exited 1: {reason}'
        self.assertEqual(result.trend, [])
        self.assertEqual(result.trend_note, expected)
        self.assertIn(f'Trend: none ({expected}).', (result.out / dup.TEXT_REPORT).read_text(encoding='utf-8'))
        self.assertIn(f'Trend: none ({expected}).', (result.out / dup.SUMMARY).read_text(encoding='utf-8'))
        data = json.loads((result.out / dup.JSON_OUT).read_text(encoding='utf-8'))
        self.assertEqual(data['trend_note'], expected)
        body, _ = dup.issue_update('', 'deep', data, RUN)
        self.assertIn(f'Trend: none ({expected}).', body)

    def test_a_trend_has_no_note(self):
        with mock.patch.object(dup.subprocess, 'run', side_effect=fake_jscpd([])), \
                mock.patch.object(dup, 'model_missing', return_value=False):
            out = dup.run_jscpd(self.paths, 'deep', 'jscpd', self.components, log=io.StringIO())
        self.assertFalse((out / dup.HISTORY_NOTE).exists())
        point = [{'commit': 'aaaaaaa', 'date': 'd', 'subject': 's', 'clones': 1, 'percentage': 1.0}]
        self.assertEqual(dup.read_history_note(out, point), '')
        self.assertEqual(dup.read_history_note(out, []), 'jscpd --history found no commits')


class PresetTest(unittest.TestCase):
    def test_small_ast_copies_are_dropped(self):
        place = dup.Place('a.cpp', 1, 9)
        other = dup.Place('b.cpp', 1, 9)
        pairs = [dup.Pair('similar', 49, place, other, method='ast'),
                 dup.Pair('similar', 50, place, other, method='ast'),
                 dup.Pair('similar', 30, place, other, method='gap'),
                 dup.Pair('semantic', 30, place, other),
                 dup.Pair('exact', 60, place, other)]
        self.assertEqual([(pair.kind, pair.tokens) for pair in dup.reported_pairs(pairs)],
                         [('similar', 50), ('similar', 30), ('semantic', 30)])

    def test_presets_follow_d29(self):
        self.assertNotIn('--max-gap-lines', dup.LEVEL_ARGS['nightly'] + dup.LEVEL_ARGS['deep'])
        self.assertIn('--similarity=0.8', dup.LEVEL_ARGS['nightly'])
        self.assertEqual(dup.LEVEL_ARGS['deep'][dup.LEVEL_ARGS['deep'].index('--semantic-threshold') + 1], '0.6')


class ModelTest(unittest.TestCase):
    def test_workflow_caches_this_model(self):
        workflow = Path(dup.__file__).resolve().parents[1] / '.github' / 'workflows' / 'dup.yml'
        text = workflow.read_text(encoding='utf-8')
        self.assertIn(dup.MODEL_ID.replace('/', '--') + '-' + dup.MODEL_REVISION, text)

    def test_workflow_pr_paths_skip_baseline_updates(self):
        workflow = Path(dup.__file__).resolve().parents[1] / '.github' / 'workflows' / 'dup.yml'
        data = dup.load_yaml(workflow)
        triggers = data.get('on') or data.get(True) or {}
        paths = triggers['pull_request']['paths']
        patterns = [dup.glob_regex(pattern) for pattern in paths]
        for should_run in ('.github/workflows/dup.yml', 'tools/dup.py', 'tools/dup/jscpd.json',
                           'tools/dup/components.yaml', 'tools/tests/dup/test_levels.py'):
            self.assertTrue(any(p.match(should_run) for p in patterns), should_run)
        for should_skip in ('tools/dup/baseline.yaml', 'tools/dup/README.md'):
            self.assertFalse(any(p.match(should_skip) for p in patterns), should_skip)

    def test_cache_root_follows_jscpd(self):
        cases = [({'JSCPD_CACHE_DIR': '/c', 'HOME': '/h'}, 'linux', Path('/c')),
                 ({'XDG_CACHE_HOME': '/x', 'HOME': '/h'}, 'linux', Path('/x/jscpd')),
                 ({'HOME': '/h'}, 'linux', Path('/h/.cache/jscpd')),
                 ({'HOME': '/h'}, 'darwin', Path('/h/Library/Caches/jscpd')),
                 ({'LOCALAPPDATA': 'C:/L'}, 'win32', Path('C:/L/jscpd/cache')),
                 ({}, 'win32', None)]
        for environ, platform, expected in cases:
            with self.subTest(platform=platform, environ=environ):
                self.assertEqual(dup.cache_root(environ, platform), expected)

    def test_a_model_without_its_stamp_is_missing(self):
        with tempfile.TemporaryDirectory() as name:
            folder = dup.model_dir(name)
            folder.mkdir(parents=True)
            for file in dup.MODEL_FILES[:-1]:
                (folder / file).write_text('x', encoding='utf-8')
            self.assertTrue(dup.model_missing(Path(name)))
            (folder / '.verified').write_text('', encoding='utf-8')
            self.assertFalse(dup.model_missing(Path(name)))
        self.assertTrue(dup.model_missing(None))


class WorktreeCacheTest(unittest.TestCase):
    """Cross-worktree vector cache seeding and syncing (cache.rs compatibility)."""

    def valid_bin(self, tag=b'1'):
        return dup.CACHE_MAGIC + struct.pack('<I', 2) + (tag * 24)

    def test_xxh3_64_matches_reference_vectors(self):
        cases = [
            (b'', 0x2D06800538D394C2),
            (b'A ', 0x5C6A1EA8D9CB8149),
            (b'A Cyph', 0x2E9B94E88582FEE2),
            (b'A Cypherpunk', 0x84532F19DB728959),
            (b"A Cypherpunk's Manifesto\nby Eric Hughes\n\nPrivacy i", 0x122FE0818124C681),
            (rb'\\?\C:\Users\tarun\.gemini\antigravity\worktrees\drivelink_v2\code_duplication_phase_x1b',
             0x27B2A2CECC32B4BC),
            (rb'\\?\E:\drivelink_v2\.claude\worktrees\phase-x2-planning-23eea6', 0xD57FB35BD5822551),
        ]
        for data, expected in cases:
            with self.subTest(length=len(data)):
                self.assertEqual(dup.xxh3_64(data), expected)
        # Mid-size (129..240) and long (>240) paths run cleanly and return 64-bit hashes.
        for length in (150, 300, 1200):
            digest = dup.xxh3_64(b'/repo/' + b'a' * length)
            self.assertTrue(0 <= digest < (1 << 64))

    def test_embeddings_dir_matches_jscpd_naming(self):
        cache = Path('/cache')
        folder = dup.embeddings_dir(
            cache, Path('ignored'),
            canonical=r'\\?\E:\drivelink_v2\.claude\worktrees\phase-x2-planning-23eea6',
        )
        self.assertEqual(folder, cache / 'embeddings' / 'phase-x2-planning-23eea6-d57fb35bd5822551')

    def test_seed_copies_newest_valid_sibling_and_preserves_existing(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            cache = root / 'cache'
            primary, old_wt, new_wt, cur_wt = (root / part for part in ('primary', 'old', 'new', 'cur'))
            for wt in (primary, old_wt, new_wt, cur_wt):
                wt.mkdir()
            older = dup.embeddings_dir(cache, old_wt) / 'm-1.bin'
            newer = dup.embeddings_dir(cache, new_wt) / 'm-1.bin'
            broken = dup.embeddings_dir(cache, primary) / 'm-1.bin'
            for path, payload, mtime in ((older, self.valid_bin(b'a'), 1000),
                                         (newer, self.valid_bin(b'b'), 2000),
                                         (broken, b'corrupt', 3000)):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(payload)
                os.utime(path, (mtime, mtime))

            log = io.StringIO()
            seeded = dup.seed_embeddings_cache(cur_wt, cache, worktrees=[primary, old_wt, new_wt, cur_wt], log=log)
            target = dup.embeddings_dir(cache, cur_wt) / 'm-1.bin'
            self.assertEqual(seeded, [target])
            self.assertEqual(target.read_bytes(), self.valid_bin(b'b'))
            self.assertIn('seeded m-1.bin', log.getvalue())

            # Existing valid target cache is never overwritten.
            target.write_bytes(self.valid_bin(b'c'))
            self.assertEqual(dup.seed_embeddings_cache(cur_wt, cache, worktrees=[primary, new_wt, cur_wt]), [])
            self.assertEqual(target.read_bytes(), self.valid_bin(b'c'))
            # Single checkout is a no-op.
            self.assertEqual(dup.seed_embeddings_cache(cur_wt, cache, worktrees=[cur_wt]), [])

    def test_sync_refreshes_primary_checkout_without_clobbering_newer(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            cache = root / 'cache'
            primary, wt = root / 'primary', root / 'wt'
            primary.mkdir()
            wt.mkdir()
            wt_file = dup.embeddings_dir(cache, wt) / 'm-1.bin'
            wt_file.parent.mkdir(parents=True, exist_ok=True)
            wt_file.write_bytes(self.valid_bin(b'w'))
            os.utime(wt_file, (2000, 2000))

            primary_file = dup.embeddings_dir(cache, primary) / 'm-1.bin'
            self.assertEqual(dup.sync_embeddings_cache(wt, cache, worktrees=[primary, wt]), [primary_file])
            self.assertEqual(primary_file.read_bytes(), self.valid_bin(b'w'))

            # A newer primary cache is kept.
            primary_file.write_bytes(self.valid_bin(b'p'))
            os.utime(primary_file, (3000, 3000))
            self.assertEqual(dup.sync_embeddings_cache(wt, cache, worktrees=[primary, wt]), [])
            self.assertEqual(primary_file.read_bytes(), self.valid_bin(b'p'))
            # Running in the primary checkout itself is a no-op.
            self.assertEqual(dup.sync_embeddings_cache(primary, cache, worktrees=[primary, wt]), [])


class HistoryTest(Folder):
    def test_points_become_the_trend(self):
        out = self.dir / 'out'
        out.mkdir()
        points = [{'commit': 'a' * 40, 'short': 'aaaaaaa', 'date': '2026-12-01', 'subject': 's1', 'clones': 10,
                   'percentage': 7.912, 'health': {}},
                  {'commit': 'b' * 40, 'date': '2026-12-02', 'subject': 's2', 'clones': 9, 'percentage': 7.5}]
        (out / (dup.HISTORY_NAME + '.json')).write_text(json.dumps({'history': {'points': points}}),
                                                         encoding='utf-8')
        self.assertEqual(dup.read_history(out), [
            {'commit': 'aaaaaaa', 'date': '2026-12-01', 'subject': 's1', 'clones': 10, 'percentage': 7.91},
            {'commit': 'bbbbbbb', 'date': '2026-12-02', 'subject': 's2', 'clones': 9, 'percentage': 7.5}])


def report(level, new=0, expired=(), trend=None):
    gate = {'groups': 4, 'baseline': 4, 'existing': 3, 'new': new, 'grown': 0, 'changed': 0, 'stale': 0, 'out_of_date': 1,
            'orphans': 0,
            'percentage': 7.9, 'scanned_lines': 1000}
    place = {'file': 'fw/a.cpp', 'lines': [1, 20], 'component': 'fw/a'}
    other = {'file': 'host/b.cpp', 'lines': [5, 24], 'component': 'host/b'}
    groups = [{'kind': 'similar', 'tokens': 90, 'places': [place, other], 'components': ['fw/a', 'host/b'],
               'cross_component': True, 'state': 'reported', 'similarity': 0.91, 'methods': ['ast']},
              {'kind': 'semantic', 'tokens': 120, 'places': [place, other], 'components': ['fw/a', 'host/b'],
               'cross_component': True, 'state': 'reported', 'similarity': 0.7}]
    data = {'level': level, 'gate': gate, 'groups': groups,
            'expired': [{'places': [place], 'issue': f'https://x.test/{n}', 'expires': '2020-01-01'} for n in expired]}
    if trend is not None:
        data['trend'] = trend
    return data


RUN = {'commit': 'abc1234', 'date': '2026-12-18', 'url': 'https://x.test/run/1'}


class IssueTest(unittest.TestCase):
    def test_a_new_issue_gets_a_body_and_no_comment(self):
        body, comment = dup.issue_update('', 'nightly', report('nightly'), RUN)
        self.assertIsNone(comment)
        self.assertTrue(body.startswith(dup.ISSUE_INTRO))
        self.assertIn('<!-- dup:nightly:start -->', body)
        self.assertIn('| (cross-component) | 1 |', body)
        self.assertIn('`fw/a.cpp:1-20 ~ host/b.cpp:5-24`: similar, 90 tokens ~0.91 ast', body)
        self.assertIn('Expired temporary entries: none.', body)
        self.assertEqual(dup.issue_state(body)['gate']['new'], 0)

    def test_the_same_counts_rewrite_the_section_without_a_comment(self):
        first, _ = dup.issue_update('', 'nightly', report('nightly'), RUN)
        second, comment = dup.issue_update(first, 'nightly', report('nightly'), dict(RUN, commit='def5678'))
        self.assertIsNone(comment)
        self.assertIn('def5678', second)
        self.assertNotIn('abc1234', second)
        self.assertEqual(second.count('<!-- dup:state'), 1)

    def test_changed_counts_or_expired_entries_get_a_comment(self):
        first, _ = dup.issue_update('', 'nightly', report('nightly'), RUN)
        _, comment = dup.issue_update(first, 'nightly', report('nightly', new=2), RUN)
        self.assertIn('new 0 to 2', comment)
        _, comment = dup.issue_update(first, 'nightly', report('nightly', expired=[1]), RUN)
        self.assertIn('Newly expired temporary entries', comment)
        self.assertIn('https://x.test/1', comment)

    def test_each_level_keeps_the_other_section_and_text_around_it(self):
        nightly, _ = dup.issue_update('', 'nightly', report('nightly', expired=[1]), RUN)
        edited = nightly.replace(dup.ISSUE_INTRO, 'A note someone wrote.')
        trend = [{'commit': 'aaaaaaa', 'date': '2026-12-17', 'subject': 's', 'clones': 10, 'percentage': 7.9}]
        both, comment = dup.issue_update(edited, 'deep', report('deep', trend=trend), RUN)
        self.assertIsNone(comment)   # deep's gate counts match nightly's
        self.assertIn('A note someone wrote.', both)
        self.assertLess(both.index('<!-- dup:nightly:start -->'), both.index('<!-- dup:deep:start -->'))
        self.assertIn('| Component | Semantic groups |', both)
        self.assertIn('aaaaaaa', both)
        self.assertEqual(dup.issue_state(both)['expired'], dup.issue_state(nightly)['expired'])   # deep keeps them
        again, _ = dup.issue_update(both, 'nightly', report('nightly', expired=[1]), RUN)
        self.assertIn('<!-- dup:deep:start -->', again)
        self.assertEqual(again.count('<!-- dup:nightly:start -->'), 1)

    def test_a_crafted_state_cannot_end_the_comment(self):
        state = {'gate': {}, 'expired': ['x --> <script>']}
        block = dup.state_block(state)
        self.assertEqual(block.count('-->'), 1)
        self.assertEqual(dup.issue_state(block), state)

    def test_write_issue_writes_the_comment_file_only_on_change(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            paths = dup.Paths(root=root, out=root / 'out')
            out = paths.level_dir('nightly')
            out.mkdir(parents=True)
            (out / dup.JSON_OUT).write_text(json.dumps(report('nightly')), encoding='utf-8')
            with mock.patch.dict('os.environ', {'GITHUB_SHA': 'abcdef1234'}):
                body, comment = dup.write_issue(paths, 'nightly', None)
                self.assertIsNone(comment)
                current = root / 'current.md'
                current.write_text(body.read_text(encoding='utf-8'), encoding='utf-8')
                (out / dup.JSON_OUT).write_text(json.dumps(report('nightly', new=1)), encoding='utf-8')
                _, comment = dup.write_issue(paths, 'nightly', current)
                self.assertTrue(comment.is_file())
                (out / dup.JSON_OUT).write_text(json.dumps(report('gate')), encoding='utf-8')
                with self.assertRaisesRegex(dup.DupError, 'not a nightly report'):
                    dup.write_issue(paths, 'nightly', current)


class AgentCommandTest(Folder):
    def test_mcp_serves_the_repo_with_the_gate_kinds(self):
        argv = dup.mcp_command(self.paths, 'jscpd', self.components)
        self.assertEqual(argv, ['jscpd', '--config', str(self.paths.config), '--mcp', '--kind', 'exact,renamed', '.'])

    def test_passthrough_adds_the_config_unless_given(self):
        self.assertEqual(dup.passthrough_command(self.paths, 'jscpd', ['--kind', 'ast', 'src']),
                         ['jscpd', '--config', str(self.paths.config), '--kind', 'ast', 'src'])
        for given in (['--config', 'x.json'], ['--config=x.json'], ['-c', 'x.json'], ['-cx.json']):
            with self.subTest(given=given):
                self.assertEqual(dup.passthrough_command(self.paths, 'jscpd', given), ['jscpd', *given])

    def run_main(self, *argv, code=0):
        calls = []

        def fake_call(argv, cwd=None):
            calls.append((argv, cwd))
            return code
        with mock.patch.object(dup.subprocess, 'call', side_effect=fake_call), \
                mock.patch.object(dup, 'Paths', return_value=self.paths), \
                mock.patch('sys.stderr', new_callable=io.StringIO) as err:
            result = dup.main(list(argv))
        return result, calls, err.getvalue()

    def test_main_passes_jscpd_through_with_its_exit_code(self):
        result, calls, _ = self.run_main('jscpd', '--jscpd', 'J', '--', '--kind', 'ast', 'src', code=3)
        self.assertEqual(result, 3)
        self.assertEqual(calls, [(['J', '--config', str(self.paths.config), '--kind', 'ast', 'src'], None)])

    def test_main_runs_the_mcp_server_from_the_repo_root(self):
        result, calls, _ = self.run_main('mcp', '--jscpd=J')
        self.assertEqual(result, 0)
        self.assertEqual(calls[0][1], self.paths.root)
        self.assertIn('--mcp', calls[0][0])

    def test_refusals(self):
        self.assertEqual(self.run_main('jscpd', '--jscpd', 'J', '--')[0], 2)
        self.assertEqual(self.run_main('mcp', '--jscpd', 'J', 'extra')[0], 2)


def git(root, *args):
    subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@x.test', *args], cwd=root, check=True,
                   capture_output=True)


class CochangeTest(unittest.TestCase):
    """The deep level's co-change counts (code_duplication/D-30) from a real git history."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        git(self.root, 'init', '-q')

    def commit(self, text, message):
        (self.root / 'a.c').write_text(''.join(f'{line}\n' for line in text), encoding='utf-8', newline='\n')
        git(self.root, 'add', 'a.c')
        git(self.root, 'commit', '-q', '-m', message)

    def group(self, *spans):
        return dup.Group([dup.Place('a.c', start, end) for start, end in spans], [], 'renamed', 60)

    def test_counts_commits_that_changed_two_copies(self):
        lines = [f'x{n}' for n in range(1, 13)]
        self.commit(lines, 'add both copies')   # adding copies together doesn't count
        lines[1], lines[7] = 'y2', 'y8'
        self.commit(lines, 'change both')
        lines[1] = 'z2'
        self.commit(lines, 'change one')
        both, overlapping = self.group((1, 4), (7, 10)), self.group((1, 4), (3, 6))
        self.assertEqual(dup.add_cochanges(self.root, [both, overlapping], jobs=2), '')
        self.assertEqual(both.cochanges, 1)
        self.assertEqual(overlapping.cochanges, 0)   # overlapping copies in one file count as one

    def test_a_copy_git_cannot_follow_has_no_commits(self):
        self.commit(['a', 'b', 'c'], 'add')
        group = self.group((1, 2), (40, 50))
        self.assertEqual(dup.add_cochanges(self.root, [group]), '')
        self.assertEqual(group.cochanges, 0)

    def test_no_counts_without_a_full_history(self):
        group = self.group((1, 2), (3, 4))
        with tempfile.TemporaryDirectory() as name:
            self.assertEqual(dup.add_cochanges(Path(name), [group]), 'not a git checkout')
        with mock.patch.object(dup, 'git_text', return_value='true\n'):
            self.assertIn('shallow', dup.add_cochanges(self.root, [group]))
        self.assertIsNone(group.cochanges)

    def test_the_text_report_shows_the_count_and_score(self):
        group = self.group((1, 4), (7, 10))
        group.cochanges, group.score = 2, 4.5
        found = dup.Match(group, [], [False, False], 'new')
        self.assertIn('60t x2 score 4.5  new', dup.text_line(found, ''))


def place(path, start=1, end=10):
    return dup.Place(path, start, end)


class ScoreTest(unittest.TestCase):
    """The deep level's priority score (design §11, code_duplication/D-31)."""

    CRITICAL = ('protocol/', 'firmware/components/link/')

    def score(self, *places, kind='renamed', similarity=None, cochanges=None, tested=()):
        group = dup.Group(list(places), [], kind, 60, similarity=similarity, cochanges=cochanges)
        return dup.group_score(group, self.CRITICAL, set(tested))

    def test_each_signal_adds_its_points(self):
        a, b = place('host/cli/src/a.cpp'), place('host/cli/src/b.cpp')
        self.assertEqual(self.score(a, b), (0, ()))
        self.assertEqual(self.score(a, b, cochanges=7), (5, ('changed together 7 times',)))
        self.assertEqual(self.score(a, b, kind='similar', similarity=0.79)[0], 0)   # below 0.80 floor
        self.assertEqual(self.score(a, b, kind='similar', similarity=0.85), (2, ('drift ~0.85',)))
        self.assertEqual(self.score(a, b, kind='similar', similarity=0.93)[0], 3)
        self.assertEqual(self.score(a, b, kind='similar', similarity=0.99), (3, ('drift ~0.99',)))
        self.assertEqual(self.score(a, b, kind='similar', similarity=1.0)[0], 0)   # same structure: no drift
        self.assertEqual(self.score(place('firmware/platforms/esp_idf/x/a.cpp'),
                                    place('firmware/platforms/stm32/x/a.cpp')),
                         (3, ('per board (esp_idf, stm32)',)))
        self.assertEqual(self.score(place('firmware/platforms/stm32/boot/a.hpp'),
                                    place('firmware/targets/stm32h723/src/b.hpp')), (0, ()))
        self.assertEqual(self.score(place('firmware/platforms/esp_idf/x/a.cpp'),
                                    place('firmware/targets/esp32s3/main/b.cpp')), (0, ()))
        self.assertEqual(self.score(place('firmware/targets/stm32h723/src/a.cpp'),
                                    place('firmware/targets/stm32f411/src/b.cpp')),
                         (3, ('per board (stm32f411, stm32h723)',)))
        self.assertEqual(self.score(place('firmware/components/core/a.cpp'), place('host/cli/a.cpp')),
                         (3, ('device and host',)))
        self.assertEqual(self.score(place('firmware/components/core/a.cpp'), place('protocol/src/a.cpp')),
                         (6, ('device and protocol', 'critical area')))
        self.assertEqual(self.score(place('host/cli/a.cpp'), place('protocol/src/a.cpp')),
                         (3, ('critical area',)))   # host + protocol alone is not device and host
        self.assertEqual(self.score(place('host/cli/a.cpp'), place('tools/a.py')),
                         (3, ('C/C++ and Python',)))
        self.assertEqual(self.score(place('protocol/src/a.cpp'), place('protocol/src/b.cpp')),
                         (3, ('critical area',)))
        many = [place(f'host/cli/src/f{n}.cpp') for n in range(7)]
        self.assertEqual(self.score(*many), (3, ('7 copies',)))
        self.assertEqual(self.score(a, b, tested=['host/cli/src/a.cpp']), (2, ('test gap',)))
        self.assertEqual(self.score(a, b, tested=['host/cli/src/a.cpp', 'host/cli/src/b.cpp'])[0], 0)

    def test_overlapping_copies_count_once_and_tests_halve(self):
        same = [place('host/cli/src/a.cpp', 1, 10), place('host/cli/src/a.cpp', 5, 14),
                place('host/cli/src/b.cpp')]
        self.assertEqual(self.score(*same)[0], 0)   # two copies, not three
        tests = [place('host/test/test_a.cpp'), place('firmware/test/native/tests/b.cpp'),
                 place('host/gui/tests/c.cpp')]
        self.assertEqual(self.score(*tests, cochanges=3),
                         (2.0, ('changed together 3 times', '3 copies',
                                'test code only (halved)')))

    def test_tests_that_include_or_import_a_file_cover_it(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            for path, text in (('host/test/test_a.cpp', '#include "drivelink/a.hpp"\n#include "drivelink/ota.hpp"\n'),
                               ('host/test/test_agent_wire.cpp', '#include "drivelink/agent.hpp"\n'),
                               ('host/test/test_main.cpp', ''),
                               ('tools/tests/test_b.py', 'from tools.gen import b\n'),
                               ('host/lib/include/drivelink/ota.hpp', ''),
                               ('host/lib/src/ota_update.cpp', '#include "drivelink/ota.hpp"\n'),
                               ('host/lib/src/agent_wire.cpp', ''),
                               ('host/cli/src/main.cpp', ''),
                               ('host/a.cpp', ''), ('tools/gen/b.py', ''), ('host/c.cpp', '')):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_text(text, encoding='utf-8')
            paths = dup.Paths(root=root, dup_dir=root, out=root / 'out')
            files = ['host/test/test_a.cpp', 'host/test/test_agent_wire.cpp', 'host/test/test_main.cpp',
                     'tools/tests/test_b.py', 'host/lib/include/drivelink/ota.hpp', 'host/lib/src/ota_update.cpp',
                     'host/lib/src/agent_wire.cpp', 'host/cli/src/main.cpp', 'host/a.cpp', 'tools/gen/b.py',
                     'host/c.cpp']
            checked = ['host/a.cpp', 'tools/gen/b.py', 'host/c.cpp', 'host/lib/src/ota_update.cpp',
                       'host/lib/src/agent_wire.cpp', 'host/cli/src/main.cpp']
            with mock.patch.object(dup, 'scanned_files', return_value=files):
                self.assertEqual(dup.tested_files(paths, checked),
                                 {'host/a.cpp', 'tools/gen/b.py', 'host/lib/src/ota_update.cpp',
                                  'host/lib/src/agent_wire.cpp'})

    def test_reports_show_the_score_and_reasons(self):
        deep = report('deep')
        deep['groups'][1].update(score=7, reasons=['changed together 1 time', 'device and host'])
        body, _ = dup.issue_update('', 'deep', deep, RUN)
        self.assertIn('Highest priority copy groups', body)
        self.assertIn('120 tokens ~0.70 (fw/a ~ host/b); score 7 (changed together 1 time, device and host)', body)
        self.assertLess(body.index('Highest priority'), body.index('Largest cross-component'))
        deep['cochange_note'] = 'the checkout\'s history is shallow'
        body, _ = dup.issue_update('', 'deep', deep, RUN)
        self.assertIn('- no co-change counts (the checkout\'s history is shallow)', body)


if __name__ == '__main__':
    unittest.main()
