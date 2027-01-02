"""tools/agent_docs.py: the `docs` check (handbook/D-19)."""
import contextlib
import io
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import agent_docs
import decisions

CONFIG = {
    'index': 'docs/README.md',
    'not_agent_docs': ['guide/**', 'vendor/*/**'],
    'frozen': ['plans/*/handoffs.md', 'plans/*/phase-*.md'],
    'components': ['comp/*'],
    'exempt': {},
    'pending': {},
}


class Tree:
    """A throwaway git repository: files are added to the index, symlinks as mode 120000 blobs."""

    def __init__(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.git('init', '-q')

    def git(self, *args, stdin=None):
        return subprocess.run(['git', '-C', str(self.root), *args], input=stdin, capture_output=True,
                              check=True).stdout.decode().strip()

    def write(self, path, text=''):
        self.write_new(path, text)
        self.git('add', path)

    def write_new(self, path, text=''):
        """A file that nobody has added to git yet."""
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(textwrap.dedent(text), encoding='utf-8')

    def symlink(self, path, to):
        """A tracked symlink, checked out as a text file (Windows without symlinks)."""
        self.write_new(path, to)
        sha = self.git('hash-object', '-w', '--stdin', stdin=to.encode())
        self.git('update-index', '--add', '--cacheinfo', f'120000,{sha},{path}')

    def problems(self, **overrides):
        config = dict(CONFIG, **overrides)
        return [str(p) for p in agent_docs.Checker(agent_docs.Repo.load(self.root), config).run()]

    def close(self):
        self.tmp.cleanup()


class AgentDocsTest(unittest.TestCase):
    def setUp(self):
        self.tree = Tree()
        self.addCleanup(self.tree.close)
        self.index()

    def index(self, *folders):
        """Write the index: the docs folder and `folders`, linked from docs/README.md."""
        self.tree.write('docs/README.md', ' '.join(f'[{f}]({f})' for f in ('./', *folders)) + '\n')

    def assertOnly(self, expected, **overrides):
        self.assertEqual(self.tree.problems(**overrides), expected)


class WindowsPathsTest(unittest.TestCase):
    def problems(self, *paths):
        # Use Git index names without creating names Windows won't allow.
        repo = agent_docs.Repo(Path('.'), dict.fromkeys(paths, '100644'))
        return [str(problem) for problem in agent_docs.windows_path_problems(repo)]

    def test_reserved_files_and_directories(self):
        self.assertEqual(self.problems('CON', 'docs/cOm9.txt', 'docs/PRN /index.md',
                                       'docs/PRN /other.md', 'guide/src/content/aux.mdx',
                                       'tools/LPT².py', 'vendor/lib/nul.tar.gz'), [
            'CON: reserved Windows device name CON; rename this path',
            'docs/PRN : reserved Windows device name PRN; rename this path',
            'docs/cOm9.txt: reserved Windows device name COM9; rename this path',
            'guide/src/content/aux.mdx: reserved Windows device name AUX; rename this path',
            'tools/LPT².py: reserved Windows device name LPT²; rename this path',
            'vendor/lib/nul.tar.gz: reserved Windows device name NUL; rename this path',
        ])

    def test_similar_names_are_allowed(self):
        self.assertEqual(self.problems('aux_controller/README.md', 'docs/concepts.md',
                                       'docs/.aux', 'tools/com10.py', 'tools/output.aux'), [])


class LinkTest(AgentDocsTest):
    def test_relative_links_to_files_and_folders_resolve(self):
        self.tree.write('docs/a.md', '[b](b.md) [up](../docs/) ![img](pic.png) [self](#top)\n# Top\n')
        self.tree.write('docs/b.md')
        self.tree.write('docs/pic.png')
        self.assertOnly([])

    def test_a_missing_target_is_reported_with_its_line(self):
        self.tree.write('docs/a.md', 'intro\n\nsee [gone](gone.md)\n')
        self.assertOnly(['docs/a.md:3: link target does not exist: gone.md'])

    def test_a_target_that_is_not_in_git_yet_is_reported_once(self):
        self.tree.write('docs/a.md', '[x](x.md) [again](x.md) [folder](new/)\n')
        self.tree.write_new('docs/x.md', 'new\n')
        self.tree.write_new('docs/new/y.txt', 'new\n')
        self.assertOnly(['docs/x.md: not in git yet, and docs/a.md needs it: run `git add`',
                         'docs/new: not in git yet, and docs/a.md needs it: run `git add`'])

    def test_an_ignored_target_does_not_exist(self):
        self.tree.write('.gitignore', '*.log\n')
        self.tree.write('docs/a.md', '[x](x.log)\n')
        self.tree.write_new('docs/x.log')
        self.assertOnly(['docs/a.md:1: link target does not exist: x.log'])

    def test_case_must_match_the_tracked_name(self):
        self.tree.write('docs/a.md', '[b](B.md)\n')
        self.tree.write('docs/b.md')
        self.assertOnly(['docs/a.md:1: link target does not exist: B.md'])

    def test_links_inside_code_and_comments_are_ignored(self):
        self.tree.write('docs/a.md', '`[x](x.md)` <!-- [y](y.md) -->\n```\n[z](z.md)\n```\n~~~~\n[w](w.md)\n~~~~\n')
        self.assertOnly([])

    def test_reference_definitions_and_html_links_are_checked(self):
        self.tree.write('docs/a.md', '[r]: missing.md\n<a href="also-missing.md">x</a>\n')
        self.assertOnly(['docs/a.md:1: link target does not exist: missing.md',
                         'docs/a.md:2: link target does not exist: also-missing.md'])

    def test_external_links_are_skipped(self):
        self.tree.write('docs/a.md', '[w](https://example.com/x) [m](mailto:a@b.c) <https://example.org>\n')
        self.assertOnly([])

    def test_a_link_out_of_the_repository_is_reported(self):
        self.tree.write('docs/a.md', '[out](../../elsewhere.md)\n')
        self.assertOnly(['docs/a.md:1: link leaves the repository: ../../elsewhere.md'])

    def test_angle_brackets_and_escapes_in_targets(self):
        self.tree.write('docs/a.md', '[s](<b c.md>) [e](b%20c.md) [t](b%20c.md "title")\n')
        self.tree.write('docs/b c.md')
        self.assertOnly([])

    def test_multiline_links_are_checked_at_their_starting_line(self):
        self.tree.write('docs/b.md', '# Top\n')
        self.tree.write('docs/a.md', 'intro\n\n[good\nlink](b.md#top)\n\n[bad\nlink](gone.md)\n')
        self.assertOnly(['docs/a.md:6: link target does not exist: gone.md'])

    def test_root_relative_links_are_reported(self):
        self.tree.write('docs/b.md')
        self.tree.write('docs/a.md', '[abs](/docs/b.md) [up](/../outside.md)\n')
        self.assertOnly(['docs/a.md:1: link must be relative, not root-relative: /docs/b.md',
                         'docs/a.md:1: link must be relative, not root-relative: /../outside.md'])

    def test_inline_triple_backticks_and_nested_fence_info_strings(self):
        self.tree.write('docs/a.md',
                        '```inline``` text\n'
                        '[caught](gone.md)\n'
                        '```markdown\n'
                        '```python\n'
                        '[inside-fence](ignored.md)\n'
                        '```\n')
        self.assertOnly(['docs/a.md:2: link target does not exist: gone.md'])


class AnchorTest(AgentDocsTest):
    def test_heading_slugs_follow_github(self):
        self.tree.write('docs/b.md', textwrap.dedent('''\
            # CI (`.github/workflows/ci.yml` and docs)
            ## Checks before a PR
            ## Checks before a PR
            ### The [linked](x.md) heading, *emphasised*!
            ## Toolchain_locations
            <a id="custom"></a>
            '''))
        self.tree.write('docs/x.md')
        self.tree.write('docs/a.md', '[a](b.md#ci-githubworkflowsciyml-and-docs) [b](b.md#checks-before-a-pr) '
                                     '[c](b.md#checks-before-a-pr-1) [d](b.md#the-linked-heading-emphasised) '
                                     '[e](b.md#toolchain_locations) [f](b.md#custom)\n')
        self.assertOnly([])

    def test_a_missing_anchor_is_reported(self):
        self.tree.write('docs/b.md', '# Only\n')
        self.tree.write('docs/a.md', '[x](b.md#nope)\n')
        self.assertOnly(['docs/a.md:1: no heading or anchor #nope in docs/b.md: b.md#nope'])

    def test_headings_in_fences_are_not_anchors(self):
        self.tree.write('docs/b.md', '```\n# Hidden\n```\n')
        self.tree.write('docs/a.md', '[x](b.md#hidden)\n')
        self.assertOnly(['docs/a.md:1: no heading or anchor #hidden in docs/b.md: b.md#hidden'])

    def test_line_anchors_into_code_and_folder_anchors(self):
        self.tree.write('src/x.cpp')
        self.tree.write('docs/a.md', '[l](../src/x.cpp#L10-L12) [dir](../src/#readme) [bad](../src/x.cpp#intro)\n')
        self.assertOnly(['docs/a.md:1: anchor #intro into a file that is not Markdown: ../src/x.cpp#intro'])

    def test_anchors_into_tracked_symlinks_resolve_without_os_symlinks(self):
        self.tree.write('docs/README.md', '[docs](./) [rules](../CLAUDE.md)\n')
        self.tree.write('CLAUDE.md', '# Hardware checks\n')
        self.tree.symlink('AGENTS.md', 'CLAUDE.md')
        # Simulate a core.symlinks=false checkout on Windows.
        (self.tree.root / 'AGENTS.md').write_text('CLAUDE.md', encoding='utf-8')
        self.tree.write('docs/a.md', '[ok](../AGENTS.md#hardware-checks) [bad](../AGENTS.md#nope)\n')
        self.assertOnly(['docs/a.md:1: no heading or anchor #nope in AGENTS.md: ../AGENTS.md#nope'])


class MainLinkTest(AgentDocsTest):
    URL = 'https://github.com/drivelinkorg/drivelink_v2/'

    def test_main_links_must_resolve(self):
        self.tree.write('docs/b.md', '# Here\n')
        self.tree.write('docs/a.md', f'[ok]({self.URL}blob/main/docs/b.md#here) {self.URL}tree/main/docs\n'
                                     f'[gone]({self.URL}blob/main/docs/gone.md)\n')
        self.assertOnly([f'docs/a.md:2: link target does not exist: {self.URL}blob/main/docs/gone.md'])

    def test_pinned_links_are_skipped(self):
        self.tree.write('docs/a.md', f'[old]({self.URL}blob/f0c5c8e3/plans/gone.md)\n')
        self.assertOnly([])


class DeletedFileTest(AgentDocsTest):
    """Files deleted on disk whose deletion isn't staged: gone, as they are after the commit."""

    def test_a_deleted_target_does_not_exist(self):
        self.tree.write('docs/a.md', '[b](b.md) [c](c.py) [d](d/)\n')
        for path in ('docs/b.md', 'docs/c.py', 'docs/d/x.py'):
            self.tree.write(path)
            (self.tree.root / path).unlink()
        self.assertOnly([f'docs/a.md:1: link target does not exist: {name}' for name in ('b.md', 'c.py', 'd/')])

    def test_a_deleted_doc_is_not_read(self):
        self.tree.write('docs/a.md', '[gone](gone.md)\n')
        (self.tree.root / 'docs/a.md').unlink()
        self.assertOnly([])

    def test_a_reserved_name_that_is_not_on_disk_is_still_reported(self):
        # Windows can't check such a file out, so git lists it as deleted there.
        blob = self.tree.git('hash-object', '-w', '--stdin', stdin=b'')
        self.tree.git('-c', 'core.protectNTFS=false', 'update-index', '--add', '--cacheinfo', f'100644,{blob},src/aux.c')
        self.assertOnly(['src/aux.c: reserved Windows device name AUX; rename this path'])


class EncodingTest(AgentDocsTest):
    def test_a_doc_that_is_not_utf_8_is_reported_with_its_path(self):
        self.tree.write('docs/a.md', '[n](notes.md#top)\n')
        (self.tree.root / 'docs/notes.md').write_bytes('# Top\n'.encode('utf-16'))
        self.tree.git('add', 'docs/notes.md')
        self.assertOnly(['docs/notes.md: not UTF-8 text',
                         'docs/a.md:1: no heading or anchor #top in docs/notes.md: notes.md#top'])


class NewFileTest(AgentDocsTest):
    """Files that git doesn't have yet: CI sees them after the commit, so the check does before it."""

    def test_a_new_doc_is_checked_like_a_tracked_one(self):
        self.tree.write_new('docs/a.md', '[gone](gone.md)\n')
        self.tree.write_new('other/b.md')
        self.assertOnly(['docs/a.md:1: link target does not exist: gone.md',
                         'docs/README.md: does not list other/b.md (add a line, or link a folder that holds it)'])

    def test_a_new_component_needs_a_readme(self):
        self.tree.write_new('comp/a/main.cpp')
        self.assertOnly(['comp/a: component without a README.md '
                         '(or list it in tools/agent_docs.yaml as exempt with a reason)'])

    def test_what_the_docs_need_must_be_in_git(self):
        self.index('../comp/')
        self.tree.write('comp/a/main.cpp')
        self.tree.write_new('comp/a/README.md')
        self.assertOnly(['comp/a/README.md: not in git yet, and comp/a needs it: run `git add`'])

    def test_ignored_files_and_nested_repositories_are_left_out(self):
        self.tree.write('.gitignore', 'build/\n')
        self.tree.write_new('build/a.md', '[gone](gone.md)\n')
        nested = self.tree.root / 'nested'
        nested.mkdir()
        self.tree.git('init', '-q', str(nested))
        (nested / 'a.md').write_text('[gone](gone.md)\n')
        self.assertOnly([])


class FrozenAndScopeTest(AgentDocsTest):
    def test_frozen_records_keep_their_links(self):
        self.index('../plans/')
        self.tree.write('plans/x/handoffs.md', '[gone](gone.md)\n')
        self.tree.write('plans/x/phase-a.md', '[later](phase-b.md)\n')
        self.assertOnly([])

    def test_guide_pages_and_vendored_files_are_not_agent_docs(self):
        self.tree.write('guide/src/content/docs/page.md', '[gone](gone.md)\n')
        self.tree.write('vendor/lib/README.md', '[gone](gone.md)\n')
        self.assertOnly([])

    def test_claude_md_is_an_agent_doc_even_in_the_guide(self):
        self.tree.write('guide/CLAUDE.md', '[gone](gone.md)\n')
        self.tree.symlink('guide/AGENTS.md', 'CLAUDE.md')
        self.assertOnly(['guide/CLAUDE.md:1: link target does not exist: gone.md',
                         'docs/README.md: does not list guide/CLAUDE.md (add a line, or link a folder that holds it)'])


class SymlinkTest(AgentDocsTest):
    def setUp(self):
        super().setUp()
        self.tree.write('docs/README.md', '[docs](./) [rules](../CLAUDE.md)\n')
        self.tree.write('CLAUDE.md', '# Rules\n')

    def test_a_symlink_to_claude_md_passes(self):
        self.tree.symlink('AGENTS.md', 'CLAUDE.md')
        self.assertOnly([])

    def test_a_missing_agents_md_is_reported(self):
        self.assertOnly(['AGENTS.md: missing: add AGENTS.md as a symlink to CLAUDE.md beside CLAUDE.md'])

    def test_a_plain_file_is_reported(self):
        self.tree.write('AGENTS.md', '# Rules\n')
        self.assertOnly(['AGENTS.md: a plain file: git must track it as a symlink to CLAUDE.md',
                         'docs/README.md: does not list AGENTS.md (add a line, or link a folder that holds it)'])

    def test_a_symlink_elsewhere_is_reported(self):
        self.tree.symlink('AGENTS.md', 'README.md')
        self.assertOnly(['AGENTS.md: points at README.md, not CLAUDE.md'])


class ComponentTest(AgentDocsTest):
    def setUp(self):
        super().setUp()
        self.index('../comp/')

    def test_a_component_needs_a_readme(self):
        self.tree.write('comp/a/src.cpp')
        self.tree.write('comp/b/README.md')
        self.tree.write('comp/b/src.cpp')
        self.assertOnly(['comp/a: component without a README.md (or list it in tools/agent_docs.yaml as exempt '
                         'with a reason)'])

    def test_exempt_and_pending_components_pass(self):
        self.tree.write('comp/a/src.cpp')
        self.tree.write('comp/b/src.cpp')
        self.assertOnly([], exempt={'comp/a': 'build files'}, pending={'comp/b': 'E6a'})

    def test_stale_entries_are_reported(self):
        self.tree.write('comp/a/README.md')
        self.tree.write('comp/b/README.md')
        self.assertOnly(['tools/agent_docs.yaml: comp/a has a README now: remove it from pending',
                         'tools/agent_docs.yaml: exempt entry comp/gone is not a component directory: remove it'],
                        exempt={'comp/gone': 'removed'}, pending={'comp/a': 'E6a'})

    def test_exempt_and_pending_collision_is_reported_once(self):
        self.tree.write('comp/a/src.cpp')
        self.assertOnly(['tools/agent_docs.yaml: comp/a is both exempt and pending'],
                        exempt={'comp/a': 'build files'}, pending={'comp/a': 'E6a'})

    def test_patterns_match_only_their_own_depth(self):
        self.tree.write('comp/a/README.md')
        self.tree.write('comp/a/deep/src.cpp')
        self.assertOnly([])


class IndexTest(AgentDocsTest):
    def test_a_doc_outside_every_listed_folder_is_reported(self):
        self.tree.write('notes/x.md')
        self.assertOnly(['docs/README.md: does not list notes/x.md (add a line, or link a folder that holds it)'])

    def test_a_file_link_lists_it(self):
        self.tree.write('notes/x.md')
        self.tree.write('docs/README.md', '[docs](./) [x](../notes/x.md#intro)\n')
        self.tree.write('notes/x.md', '# Intro\n')
        self.assertOnly([])

    def test_a_missing_index_is_reported(self):
        self.tree.git('rm', '-qf', 'docs/README.md')
        self.assertOnly(['docs/README.md: the agent-doc index is missing'])


def ident(number):
    """A decision ID such as `D-<n>`, built at run time so that this file holds no bare ID."""
    return 'D' + f'-{number}'


class DecisionTest(AgentDocsTest):
    """The bare-ID rule and the decision index (handbook/D-34 and handbook/D-35)."""
    EXCLUDE = ['plans/**', 'vendor/*/**', 'guide/src/content/**', 'docs/decisions/*.md']

    def setUp(self):
        super().setUp()
        self.index('../plans/')
        # tools/decisions.py, which writes the index, reads the exclusions from here.
        self.tree.write('tools/agent_docs.yaml', f'decision_scan_exclude: {self.EXCLUDE}\n')
        self.tree.write('plans/alpha/decisions.md', '| Id | Date | Area | Decision |\n|---|---|---|---|\n'
                        f'| {ident(1)} | 2026-12-21 | Wire | One. |\n| {ident(2)} | 2026-12-21 | Wire | Two. |\n')
        self.tree.write('plans/beta/decisions.md', '| Id | Date | Area | Decision |\n|---|---|---|---|\n'
                        f'| {ident(1)} | 2026-12-21 | Gate | Uno. |\n')

    def problems(self):
        return self.tree.problems(decision_scan_exclude=self.EXCLUDE)

    def write_index(self):
        with contextlib.redirect_stdout(io.StringIO()):
            decisions.main(['--root', str(self.tree.root)])
        self.tree.git('add', decisions.INDEX)

    def test_qualified_ids_that_resolve_pass_with_a_current_index(self):
        self.tree.write('src/a.cpp', f'// alpha/{ident(2)} and beta/{ident(1)}\n')
        self.write_index()
        self.assertEqual(self.problems(), [])

    def test_a_bare_id_names_the_logs_that_have_it(self):
        self.tree.write('src/a.cpp', f'// one\n// see {ident(1)}, then {ident(9)}\n')
        self.write_index()
        self.assertEqual(self.problems(), [
            f'src/a.cpp:2: bare decision ID {ident(1)} (in alpha, beta): cite it as <initiative>/{ident(1)}',
            f'src/a.cpp:2: bare decision ID {ident(9)} (in no log): cite it as <initiative>/{ident(9)}'])

    def test_a_qualified_id_must_resolve(self):
        self.tree.write('docs/a.md', f'gamma/{ident(1)} and alpha/{ident(7)}\n')
        self.write_index()
        self.assertEqual(self.problems(), [
            f'docs/a.md:1: gamma/{ident(1)}: no decision log for gamma',
            f'docs/a.md:1: alpha/{ident(7)}: no row {ident(7)} in plans/alpha/decisions.md'])

    def test_excluded_and_binary_files_are_not_scanned(self):
        for path in ('plans/alpha/design.md', 'vendor/lib/a.c', 'guide/src/content/docs/a.mdx', 'docs/decisions/old.md'):
            self.tree.write(path, f'{ident(1)}\n')
        (self.tree.root / 'pic.bin').write_bytes(b'\0' + ident(1).encode())
        self.tree.git('add', 'pic.bin')
        self.write_index()
        self.assertEqual(self.problems(), [])

    def test_ids_inside_words_are_not_decision_ids(self):
        self.tree.write('src/a.py', f'X{ident(1)} UID-{ident(1)[2:]} kD-1x\n')
        self.write_index()
        self.assertEqual(self.problems(), [])

    def test_an_id_after_another_slash_is_not_qualified(self):
        self.tree.write('src/a.py', f'# alpha/{ident(1)}/{ident(2)} and plans/alpha/{ident(1)}\n')
        self.write_index()
        self.assertEqual(self.problems(), [
            f'src/a.py:1: bare decision ID {ident(2)} (in alpha): cite it as <initiative>/{ident(2)}',
            f'src/a.py:1: bare decision ID {ident(1)} (in alpha, beta): cite it as <initiative>/{ident(1)}'])

    def test_the_index_is_link_checked_though_its_folder_is_frozen(self):
        self.tree.write('src/a.cpp', f'// alpha/{ident(2)}\n')
        self.write_index()
        self.tree.git('rm', '-qf', 'src/a.cpp')
        self.assertEqual(self.tree.problems(decision_scan_exclude=self.EXCLUDE, frozen=['docs/decisions/*.md'],
                                            not_frozen=[decisions.INDEX]), [
            f'{decisions.INDEX}:{self.index_line("src/a.cpp")}: link target does not exist: ../../src/a.cpp',
            f'{decisions.INDEX}: stale or missing: run `python tools/decisions.py` and commit the result'])

    def index_line(self, text):
        lines = (self.tree.root / decisions.INDEX).read_text(encoding='utf-8').splitlines()
        return next(number for number, line in enumerate(lines, 1) if text in line)

    def test_a_stale_or_missing_index_is_reported(self):
        stale = f'{decisions.INDEX}: stale or missing: run `python tools/decisions.py` and commit the result'
        self.assertEqual(self.problems(), [stale])
        self.write_index()
        self.tree.write('src/a.cpp', f'// alpha/{ident(1)}\n')
        self.assertEqual(self.problems(), [stale])

    def test_a_citation_in_a_new_file_makes_the_index_stale(self):
        # Feedback 445: this passed before the `git add`, and CI failed after the commit.
        stale = f'{decisions.INDEX}: stale or missing: run `python tools/decisions.py` and commit the result'
        self.write_index()
        self.tree.write_new('src/a.cpp', f'// alpha/{ident(1)}\n')
        self.assertEqual(self.problems(), [stale])
        self.write_index()
        linked = dict(decision_scan_exclude=self.EXCLUDE, frozen=['docs/decisions/*.md'], not_frozen=[decisions.INDEX])
        self.assertEqual(self.tree.problems(**linked),
                         [f'src/a.cpp: not in git yet, and {decisions.INDEX} needs it: run `git add`'])
        self.tree.git('add', 'src/a.cpp')
        self.assertEqual(self.tree.problems(**linked), [])

    def test_a_new_index_must_be_added(self):
        self.write_index()
        self.tree.git('rm', '-q', '--cached', decisions.INDEX)
        self.assertEqual(self.problems(),
                         [f'{decisions.INDEX}: not in git yet, and the `docs` check needs it: run `git add`'])

    def test_without_its_exclusions_the_rule_is_off(self):
        self.tree.write('src/a.cpp', f'// {ident(1)}\n')
        self.assertOnly([])


class CompareTest(AgentDocsTest):
    """`compare`: what a cleanup lost (handbook/D-48)."""

    def commit(self):
        self.tree.git('-c', 'user.name=t', '-c', 'user.email=t@example.com', '-c', 'commit.gpgsign=false',
                      'commit', '-q', '--no-verify', '-m', 'base')

    def compare(self, *paths, rev='HEAD'):
        return agent_docs.compare(self.tree.root, CONFIG, rev, paths)

    def test_words_are_counted_per_file_and_in_total(self):
        self.tree.write('docs/a.md', 'one two three\n')
        self.tree.write('docs/b.md', 'one\n')
        self.commit()
        self.tree.write('docs/a.md', 'one two\n')
        self.assertEqual(self.compare('docs/a.md', 'docs/b.md'), [
            ' before     now  file', '      3       2  docs/a.md', '      1       1  docs/b.md',
            '      4       3  total'])

    def test_lost_tokens_are_listed_by_kind(self):
        self.tree.write('docs/x.md', '# X\n')
        self.tree.write('docs/a.md', f'Waits 5 ms, then `stop()` twice (alpha/{ident(3)}), see [x](x.md#x).\n')
        self.commit()
        self.tree.write('docs/a.md', 'Waits 5 s, then stops twice.\n')
        self.assertEqual(self.compare('docs/a.md')[-5:], [
            'docs/a.md', '  number: 5 ms', '  identifier: stop', f'  decision: alpha/{ident(3)}',
            '  link: docs/x.md#x'])

    def test_rewrapped_and_reordered_text_loses_nothing(self):
        self.tree.write('docs/a.md', 'Waits 5 ms. Calls `a_b(c_d)` within 0x30, 1.5 kHz and 20 %.\n')
        self.commit()
        self.tree.write('docs/a.md', '- 20 % and 0x30\n- `c_d`, `a_b`\n- 1.5\n  kHz, 5\n  ms\n')
        self.assertEqual(len(self.compare('docs/a.md')), 3)

    def test_a_token_moved_to_another_file_names_it(self):
        self.tree.write('docs/a.md', 'Call `stop_all`.\n')
        self.tree.write('docs/b.md', 'Text.\n')
        self.commit()
        self.tree.write('docs/a.md', 'Text.\n')
        self.tree.write('docs/b.md', '```c\nstop_all();\n```\n')
        self.assertEqual(self.compare('docs')[-1], '  identifier: stop_all  (now in docs/b.md)')

    def test_digits_in_links_names_and_decision_ids_are_no_numbers(self):
        self.tree.write('docs/x.md', '# X\n')
        self.tree.write('docs/a.md', f'The ESP32-S3 [page](x.md "v 77") of alpha/{ident(12)}.\n')
        self.commit()
        self.tree.write('docs/a.md', 'Text.\n')
        self.assertFalse([line for line in self.compare('docs/a.md') if 'number' in line])

    def test_new_and_removed_files_are_compared(self):
        self.tree.write('docs/old.md', 'Call `gone_call`.\n')
        self.commit()
        self.tree.git('rm', '-q', '-f', 'docs/old.md')
        self.tree.write('docs/new.md', 'one\n')
        report = self.compare('docs/old.md', 'docs/new.md')
        self.assertEqual(report[1:3], ['      0       1  docs/new.md', '      2       0  docs/old.md'])
        self.assertEqual(report[-1], '  identifier: gone_call')

    def test_an_unknown_revision_or_path_is_refused(self):
        self.commit()
        with self.assertRaisesRegex(ValueError, 'unknown revision nope'):
            self.compare(rev='nope')
        with self.assertRaisesRegex(ValueError, 'no agent doc under missing'):
            self.compare('missing')



class ReleaseTextTest(unittest.TestCase):
    def test_the_text_of_a_release_is_no_agent_doc(self):
        # Otherwise the commit that tools/release.py tags would fail its own CI.
        patterns = agent_docs.load_config(Path(agent_docs.__file__).parents[1])['not_agent_docs']
        for name, text in (('0.3.3', True), ('1.20.0', True), ('README', False)):
            self.assertEqual(agent_docs.matches(f'packaging/releases/{name}.md', patterns), text, name)


if __name__ == '__main__':
    unittest.main()
