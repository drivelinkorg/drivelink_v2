"""Tests for CI workflow timeouts, push triggers, and compiler/FetchContent cache gates."""
import os
from pathlib import Path
import re
import subprocess
import sys
from textwrap import dedent
import tempfile
import unittest

from ._helpers import parse_yaml_subset
from validation import config


def action(step):
    """The action a step uses, without the commit it is pinned to."""
    return str(step.get('uses', '')).split('@')[0]


class WorkflowPinsTest(unittest.TestCase):
    PINNED = re.compile(r'^[\w.-]+/[\w./-]+@[0-9a-f]{40} # v\d+\.\d+\.\d+$')

    def test_actions_are_pinned_to_a_commit_with_their_version(self):
        files = sorted((config.ROOT / '.github').rglob('*.yml'))
        found = 0
        for path in files:
            for number, line in enumerate(path.read_text(encoding='utf-8').splitlines(), 1):
                match = re.match(r'\s*(?:- )?uses:\s*(.*?)\s*$', line)
                if not match or match[1].startswith('./'):
                    continue
                found += 1
                with self.subTest(f'{path.name}:{number}'):
                    self.assertRegex(match[1], self.PINNED)
        self.assertGreater(found, 0)

    def test_only_the_deploy_job_of_docs_yml_can_write(self):
        doc = workflow('docs.yml')
        self.assertEqual(doc['permissions'], {'contents': 'read'})
        self.assertNotIn('permissions', doc['jobs']['build'])
        self.assertEqual(doc['jobs']['deploy']['uses'], './.github/workflows/pages.yml')


def workflow(name):
    return parse_yaml_subset((config.ROOT / '.github/workflows' / name).read_text(encoding='utf-8'))


class PublishingTest(unittest.TestCase):
    """Who can change what is published, and who can read a signing key (distribution design, sections 5 and 6)."""
    PUBLISHERS = {('ci.yml', 'guide-deploy'): 'release docs', ('docs.yml', 'deploy'): 'docs',
                  ('main-channel.yml', 'pages'): 'main',
                  ('withdraw.yml', 'pages'): "${{ github.ref_type == 'tag' && 'release' || 'main' }}"}

    @classmethod
    def setUpClass(cls):
        cls.texts = {path.name: path.read_text(encoding='utf-8')
                     for path in (config.ROOT / '.github/workflows').glob('*.yml')}
        cls.jobs = {(name, job): spec for name in ('ci.yml', 'docs.yml', 'main-channel.yml', 'pages.yml', 'withdraw.yml')
                    for job, spec in workflow(name)['jobs'].items()}

    def test_one_job_writes_the_website_and_drops_no_run(self):
        write = self.jobs['pages.yml', 'write']
        self.assertEqual(write['concurrency'], {'group': 'pages', 'queue': 'max'})
        for name, text in self.texts.items():
            self.assertEqual('actions/deploy-pages@' in text, name == 'pages.yml', name)
            self.assertEqual('pages_tree.py push' in text, name == 'pages.yml', name)
        callers = {job: spec['with']['parts'] for job, spec in self.jobs.items()
                   if spec.get('uses') == './.github/workflows/pages.yml'}
        self.assertEqual(callers, self.PUBLISHERS)
        # A caller that held the group would wait for itself.
        for name in ('docs.yml', 'main-channel.yml', 'withdraw.yml', 'ci.yml'):
            self.assertNotEqual(workflow(name)['concurrency']['group'], 'pages')

    def test_the_keys_are_read_in_their_environments_by_single_steps(self):
        readers = {}
        for name, text in self.texts.items():
            self.assertNotIn('secrets: inherit', text, name)
            if name not in {file for file, _ in self.jobs}:
                self.assertNotIn('SIGNING_KEY', text, name)
        for job, spec in self.jobs.items():
            self.assertNotIn('SIGNING_KEY', str(spec.get('env', {})), job)
            steps = [step for step in spec.get('steps', []) if 'secrets.' in str(step) and 'SIGNING_KEY' in str(step)]
            if steps:
                readers[job] = spec['environment']
                self.assertFalse([step for step in steps if 'uses' in step or 'GH_TOKEN' in step['env']], job)
                self.assertNotIn('permissions', spec, job)   # only to read
        self.assertEqual(readers, {
            ('ci.yml', 'apt-publish'): 'apt-repo', ('main-channel.yml', 'sign'): 'main-channel',
            ('withdraw.yml', 'sign'): "${{ github.ref_type == 'tag' && 'apt-repo' || 'main-channel' }}"})

    def test_a_withdrawal_reaches_the_index_without_apt(self):
        sign = self.jobs['withdraw.yml', 'sign']
        steps = {step['id']: step for step in sign['steps'] if 'id' in step}
        self.assertEqual(set(steps), {'apt', 'suites', 'flasher'})
        self.assertEqual([str(step['continue-on-error']).lower() for step in steps.values()], 3 * ['true'])
        self.assertNotIn('continue-on-error', next(step for step in sign['steps'] if step.get('name') == 'Sign the index'))
        for name in steps:
            self.assertIn(f"steps.{name}.outcome == 'failure'", ' '.join(sign['outputs'].values()))
        for output in sign['outputs']:
            self.assertIn(f"needs.sign.outputs.{output} == 'true'", self.jobs['withdraw.yml', 'complete']['if'])

    def test_a_pull_request_publishes_nothing(self):
        reached = {'prepare', 'dry-run'}
        for (name, job), spec in self.jobs.items():
            if name == 'main-channel.yml' and job not in reached:
                condition = str(spec.get('if', ''))
                self.assertTrue("github.event_name != 'pull_request'" in condition
                                or spec['needs'] in ('release', 'sign'), job)
            elif name == 'main-channel.yml':
                self.assertNotIn('write', str(spec.get('permissions', {})), job)
                self.assertNotIn('environment', spec, job)


class WorkflowTimeoutsTest(unittest.TestCase):
    @staticmethod
    def parse_ci_workflow():
        text = (config.ROOT / '.github/workflows/ci.yml').read_text(encoding='utf-8')
        lines = text.splitlines()
        push_branches = []
        jobs = {}
        section = None
        in_push = False
        current_job = None
        for raw in lines:
            stripped = raw.strip()
            if not stripped or stripped.startswith('#'):
                continue
            indent = len(raw) - len(raw.lstrip(' '))
            if indent == 0:
                section = stripped.rstrip(':')
                in_push = False
                current_job = None
                continue
            if section == 'on':
                if indent == 2:
                    in_push = stripped.startswith('push:')
                elif in_push and stripped.startswith('branches:'):
                    inside = stripped.partition('[')[2].rpartition(']')[0]
                    push_branches = [item.strip() for item in inside.split(',') if item.strip()]
            elif section == 'jobs':
                if indent == 2 and stripped.endswith(':'):
                    current_job = stripped[:-1]
                    jobs[current_job] = None
                elif indent == 4 and stripped.startswith('uses:'):   # the called workflow sets its own
                    del jobs[current_job]
                    current_job = None
                elif indent == 4 and current_job and stripped.startswith('timeout-minutes:'):
                    value = stripped.partition(':')[2].strip()
                    jobs[current_job] = int(value)
        return push_branches, jobs

    def test_every_ci_job_has_timeout_and_expected_push_triggers(self):
        push_branches, jobs = self.parse_ci_workflow()
        self.assertCountEqual(push_branches, ['main'])
        self.assertGreaterEqual(len(jobs), 17)
        for job, timeout in jobs.items():
            with self.subTest(job=job):
                self.assertIsNotNone(timeout, f'{job} is missing job-level timeout-minutes')
                self.assertGreater(timeout, 0)


class WorkflowCacheTest(unittest.TestCase):
    """Enforce CI compiler and FetchContent cache wiring and save gates (stdlib only)."""
    EXPECTED_CCACHE_JOBS = {
        'host-windows-tests', 'host-windows-package', 'host-linux-tests', 'agent',
        'ros', 'linux-package', 'ros-deb', 'firmware', 'aux-s3', 'firmware-package',
        'fw-h723', 'fixture', 'native-tests', 'qemu-s3',
    }
    READS_THE_DEPS_OF = {'clang-tidy-host': 'host-linux-tests', 'clang-tidy-ros': 'ros', 'faults': 'host-linux-tests'}
    READS_THE_COMPILER_CACHE_OF = {'faults': 'native-tests'}
    EXPECTED_DEPS_JOBS = {
        'host-windows-tests', 'host-windows-package', 'host-linux-tests', 'agent',
        'ros', 'linux-package', 'ros-deb', 'qemu-s3',
    }
    PUSH_SAVE_GATE = "github.event_name == 'push' && github.ref == 'refs/heads/main'"

    @classmethod
    def setUpClass(cls):
        cls.ci = parse_yaml_subset((config.ROOT / '.github/workflows/ci.yml').read_text(encoding='utf-8'))
        cls.action = parse_yaml_subset(
            (config.ROOT / '.github/actions/ccache/action.yml').read_text(encoding='utf-8'))
        cls.jobs = cls.ci['jobs']

    def test_compiling_jobs_use_ccache_action_and_push_only_save(self):
        ccache_jobs = set()
        save_ccache_jobs = set()
        for job, spec in self.jobs.items():
            steps = spec.get('steps', [])
            if not isinstance(steps, list):
                continue
            uses_ccache = [s for s in steps if s.get('uses') == './.github/actions/ccache']
            saves = [s for s in steps if action(s) == 'actions/cache/save']
            for save in saves:
                self.assertIn(self.PUSH_SAVE_GATE, save.get('if', ''),
                              f'{job} save step {save.get("name")} must only run on pushes to main')
            if uses_ccache:
                self.assertEqual(len(uses_ccache), 1, job)
                stats_steps = [s for s in steps if s.get('name') == 'Compiler cache stats']
                self.assertEqual(len(stats_steps), 1, job)
                self.assertIn("always() && !startsWith(github.ref, 'refs/tags/v')", stats_steps[0].get('if', ''), job)
                self.assertIn('GITHUB_STEP_SUMMARY', stats_steps[0].get('run', ''), job)
                self.assertIn(' -s', stats_steps[0].get('run', ''), job)
                if job in self.READS_THE_COMPILER_CACHE_OF:   # the other job saves it
                    saver = next(s for s in self.jobs[self.READS_THE_COMPILER_CACHE_OF[job]]['steps']
                                 if s.get('uses') == './.github/actions/ccache')
                    self.assertEqual(uses_ccache[0]['with'], saver['with'], job)
                    self.assertEqual(saves, [], job)
                    continue
                ccache_jobs.add(job)
                ccache_saves = [s for s in saves if s.get('name') == 'Save compiler cache']
                self.assertEqual(len(ccache_saves), 1, job)
                self.assertEqual(ccache_saves[0].get('if'), self.PUSH_SAVE_GATE, job)
                save_ccache_jobs.add(job)
            elif job != 'vscode':  # which saves its download of VS Code
                self.assertEqual(saves, [], f'non-compiling job {job} should not save caches')

        self.assertEqual(ccache_jobs, self.EXPECTED_CCACHE_JOBS)
        # Each of them builds something with the version in it, the same one in a Main build.
        for job in ccache_jobs:
            self.assertEqual(self.jobs[job].get('env', {}).get('DRIVELINK_VERSION_FULL'),
                             '${{ needs.changes.outputs.version }}', job)
        self.assertEqual(save_ccache_jobs, self.EXPECTED_CCACHE_JOBS)

    def test_ccache_keys_are_distinct_and_idf_sets_flag(self):
        seen_tuples = {}
        for job in self.EXPECTED_CCACHE_JOBS:
            step = next(s for s in self.jobs[job]['steps'] if s.get('uses') == './.github/actions/ccache')
            inputs = step['with']
            for field in ('job', 'os', 'arch', 'toolchain', 'max-size'):
                self.assertTrue(inputs.get(field), f'{job} missing ccache input {field}')
            key_tuple = (inputs['job'], inputs['os'], inputs['arch'], inputs['toolchain'])
            self.assertNotIn(key_tuple, seen_tuples, f'{job} collides with {seen_tuples.get(key_tuple)}')
            seen_tuples[key_tuple] = job
            if job in ('firmware', 'aux-s3', 'firmware-package'):
                self.assertEqual(inputs.get('idf'), 'true', job)
            else:
                self.assertNotEqual(inputs.get('idf'), 'true', job)

        win_test_tc = next(s for s in self.jobs['host-windows-tests']['steps']
                           if s.get('uses') == './.github/actions/ccache')['with']['toolchain']
        win_pkg_tc = next(s for s in self.jobs['host-windows-package']['steps']
                          if s.get('uses') == './.github/actions/ccache')['with']['toolchain']
        self.assertNotEqual(win_test_tc, win_pkg_tc)
        linux_test_tc = next(s for s in self.jobs['host-linux-tests']['steps']
                             if s.get('uses') == './.github/actions/ccache')['with']['toolchain']
        linux_pkg_tc = next(s for s in self.jobs['linux-package']['steps']
                            if s.get('uses') == './.github/actions/ccache')['with']['toolchain']
        self.assertNotEqual(linux_test_tc, linux_pkg_tc)

    def test_ccache_action_exports_settings_and_disables_on_tags(self):
        steps = self.action['runs']['steps']
        tag_steps = [s for s in steps if "startsWith(github.ref, 'refs/tags/v')" in s.get('if', '')
                     and not s['if'].removeprefix('${{').lstrip().startswith('!')]
        self.assertEqual(len(tag_steps), 2)
        for step in tag_steps:
            self.assertIn('CCACHE_DISABLE=1', step['run'])

        win_install = next(s for s in steps if 'setup_windows.py ccache' in s.get('run', ''))
        self.assertIn("!startsWith(github.ref, 'refs/tags/v')", win_install['if'])
        self.assertIn("runner.os == 'Windows'", win_install['if'])

        restore = next(s for s in steps if action(s) == 'actions/cache/restore')
        self.assertIn("!startsWith(github.ref, 'refs/tags/v')", restore['if'])

        config_text = '\n'.join(s.get('run', '') for s in steps if str(s.get('id', '')).startswith('config-'))
        for var in ('CCACHE_DIR', 'CCACHE_BASEDIR', 'CCACHE_NOHASHDIR', 'CCACHE_COMPILERCHECK',
                    'CCACHE_MAXSIZE', 'DRIVELINK_CCACHE_BIN', 'IDF_CCACHE_ENABLE'):
            self.assertIn(var, config_text)

    def test_windows_ccache_action_configures_pinned_executable(self):
        step = next(step for step in self.action['runs']['steps'] if step.get('id') == 'config-win')
        script = dedent(step['run']).split("@'\n", 1)[1].split("\n'@ | python -", 1)[0]
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            ccache = root / 'drivelink' / 'tools' / f'ccache-{config.CCACHE_WIN_VERSION}' / 'ccache.exe'
            ccache.parent.mkdir(parents=True)
            ccache.touch()
            env_file = root / 'env'
            outputs = root / 'outputs'
            env = dict(os.environ, LOCALAPPDATA=folder, RUNNER_TEMP=folder,
                       GITHUB_WORKSPACE=str(config.ROOT), GITHUB_RUN_ID='1', GITHUB_RUN_ATTEMPT='1',
                       GITHUB_ENV=str(env_file), GITHUB_OUTPUT=str(outputs),
                       INPUT_JOB='host-windows-tests', INPUT_OS='windows', INPUT_ARCH='amd64',
                       INPUT_TOOLCHAIN='mingw', INPUT_TOOLCHAIN_FILE='', INPUT_MAX_SIZE='750M', INPUT_IDF='false')
            result = subprocess.run([sys.executable, '-'], input=script, env=env,
                                    text=True, capture_output=True, check=False)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(f'DRIVELINK_CCACHE_BIN={ccache.as_posix()}', env_file.read_text().splitlines())
            self.assertIn(f'bin={ccache.as_posix()}', outputs.read_text().splitlines())

    def test_fetchcontent_cache_wired_with_deps_key_and_tag_guard(self):
        changes = self.jobs['changes']
        self.assertIn('deps_key', changes['outputs'])
        changes_run = '\n'.join(s.get('run', '') for s in changes['steps'])
        self.assertIn('tools/validate.py --deps-key', changes_run)

        deps_restore_jobs = set()
        deps_save_jobs = set()
        for job, spec in self.jobs.items():
            for key, val in spec.get('env', {}).items():
                self.assertNotIn('runner.', str(val), f'{job} job-level env {key} cannot reference runner.*')
            steps = spec.get('steps', [])
            if not isinstance(steps, list):
                continue
            restores = [s for s in steps if s.get('name') == 'Restore FetchContent cache']
            saves = [s for s in steps if s.get('name') == 'Save FetchContent cache']
            if restores or saves:
                self.assertEqual(len(restores), 1, job)
                self.assertEqual(action(restores[0]), 'actions/cache/restore', job)
                self.assertIn("!startsWith(github.ref, 'refs/tags/v')", restores[0].get('if', ''), job)
                if job in self.READS_THE_DEPS_OF:   # the other job saves them
                    saver = next(s for s in self.jobs[self.READS_THE_DEPS_OF[job]]['steps']
                                 if s.get('name') == 'Save FetchContent cache')
                    self.assertEqual(restores[0]['with'], {name: value.replace('${{ matrix.distro }}', 'lyrical')
                                                           for name, value in saver['with'].items()}, job)
                    self.assertEqual(saves, [], job)
                    continue
                self.assertEqual(len(saves), 1, job)
                self.assertEqual(action(saves[0]), 'actions/cache/save', job)
                self.assertIn("steps.deps-cache.outputs.cache-hit != 'true'", saves[0].get('if', ''), job)
                self.assertIn(self.PUSH_SAVE_GATE, saves[0].get('if', ''), job)
                validate_step = next(s for s in steps if 'validate.py --only' in s.get('run', ''))
                env_val = validate_step.get('env', {}).get('DRIVELINK_DEPS_CACHE', '')
                self.assertIn("!startsWith(github.ref, 'refs/tags/v')", env_val, job)
                deps_restore_jobs.add(job)
                deps_save_jobs.add(job)

        self.assertEqual(deps_restore_jobs, self.EXPECTED_DEPS_JOBS)
        self.assertEqual(deps_save_jobs, self.EXPECTED_DEPS_JOBS)

    def test_tag_builds_disable_caches_and_document_toolcache_exceptions(self):
        # Every compiler/FetchContent cache restore/save and GHCR image job must be off on v* tags;
        # only the two documented toolcache exceptions (windows-qt and setup-node npm) use actions/cache.
        toolcache_exceptions = {'guide-preview', 'release-guide', 'vscode'}
        for job, spec in self.jobs.items():
            steps = spec.get('steps', [])
            if not isinstance(steps, list):
                continue
            for step in steps:
                uses = str(step.get('uses', ''))
                if uses.startswith('actions/cache'):
                    cond = str(step.get('if', ''))
                    is_guarded = ("!startsWith(github.ref, 'refs/tags/v')" in cond
                                  or self.PUSH_SAVE_GATE in cond)
                    self.assertTrue(is_guarded, f'{job} cache step {step.get("name")} must be off on tags')
                if action(step) == 'actions/setup-node':
                    self.assertIn(job, toolcache_exceptions)
                if uses == './.github/actions/windows-qt':
                    self.assertIn(job, {'host-windows-tests', 'host-windows-package'})

        changes_run = '\n'.join(str(s.get('run', '')) for s in self.jobs['changes']['steps'])
        self.assertIn('refs/tags/v*', changes_run)
        self.assertIn('--stock', changes_run)
        for img_job in ('images-build', 'images'):
            self.assertIn("!startsWith(github.ref, 'refs/tags/v')", str(self.jobs[img_job].get('if', '')))
