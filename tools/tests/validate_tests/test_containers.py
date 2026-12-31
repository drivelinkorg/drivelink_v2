"""Checks in CI's images: which image, the docker command, last month's image, and where none is used."""
import contextlib
import datetime
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

from ._helpers import SchedulerHarnessMixin
import dev
from validation import checks, ci_affected, ci_images, config, containers, plans, runner, state, toolchains, workspace


class FakeDocker:
    """`docker image inspect` and `docker pull` with the images that are here and in the registry."""

    def __init__(self, local=(), registry=()):
        self.local, self.registry, self.pulled = set(local), set(registry), []

    def __call__(self, *args):
        ref = args[-1]
        if args[:2] == ('image', 'inspect'):
            return subprocess.CompletedProcess(args, 0 if ref in self.local else 1, '', '')
        assert args[0] == 'pull', args
        self.pulled.append(ref)
        found = ref in self.registry
        return subprocess.CompletedProcess(args, 0 if found else 1, '', '' if found else 'first\nmanifest unknown\n')


class LinuxWithDocker(unittest.TestCase):
    """A Linux machine with Docker and without the toolchains."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.home = Path(folder.name)
        containers.image.cache_clear()
        self.addCleanup(containers.image.cache_clear)
        self.docker = FakeDocker(registry=[containers.refs(key)[0] for key in set(containers.IMAGES.values())])
        for patch in (mock.patch.object(config, 'WINDOWS', False), mock.patch.object(config, 'CI', False),
                      mock.patch.object(containers.shutil, 'which', return_value='/usr/bin/docker'),
                      mock.patch.object(containers, 'docker', self.docker),
                      mock.patch.object(toolchains, 'need_running_docker'),
                      mock.patch.object(state, 'git_common_dir', return_value=config.ROOT.resolve() / '.git'),
                      mock.patch.object(Path, 'home', return_value=self.home),
                      mock.patch.object(os, 'getuid', return_value=1000, create=True),
                      mock.patch.object(os, 'getgid', return_value=1001, create=True),
                      mock.patch.dict(os.environ),
                      contextlib.redirect_stderr(io.StringIO())):
            patch.__enter__()
            self.addCleanup(patch.__exit__, None, None, None)
        for name in (containers.INSIDE, 'SSL_CERT_FILE', 'CCACHE_DISABLE'):
            os.environ.pop(name, None)


def missing(_jobs):
    raise config.Unavailable('no Qt here')


def check(name, plan=missing):
    return SimpleNamespace(name=name, plan=plan)


class ImageTest(LinuxWithDocker):
    def test_each_check_uses_the_image_of_its_ci_job(self):
        specs = {spec.key: spec for spec in ci_images.CI_IMAGES}
        for name, key in containers.IMAGES.items():
            if name == 'renode-h723':       # nightly, so no job of ci.yml: test_renode_h723_check.py
                continue
            job = next(job for job, entry in ci_affected.CI_JOBS.items() if name in entry.checks)
            self.assertIn(job, specs[key].jobs, name)
        self.assertLessEqual(set(containers.IMAGES), {entry.name for entry in checks.CHECKS})

    def test_an_image_is_pulled_once(self):
        first = containers.image('image-arm')
        self.assertEqual(first, containers.image('image-arm'))
        self.assertEqual(self.docker.pulled, [containers.refs('image-arm')[0]])

    def test_an_image_on_this_machine_is_not_pulled(self):
        self.docker.local.add(containers.refs('image-arm')[0])
        containers.image('image-arm')
        self.assertEqual(self.docker.pulled, [])

    def test_last_months_image_serves_until_ci_has_built_the_new_one(self):
        new, old = containers.refs('image-host')
        self.assertNotEqual(new, old)
        self.docker.registry = {old}
        self.assertEqual(containers.image('image-host'), old)
        self.assertEqual(self.docker.pulled, [new, old])

    def test_last_month(self):
        self.assertEqual(containers.last_month(datetime.date(2027, 1, 31)), '2026-12')
        self.assertEqual(containers.last_month(datetime.date(2026, 12, 1)), '2026-11')

    def test_no_image_says_why(self):
        self.docker.registry = set()
        with self.assertRaisesRegex(config.Unavailable, r'\(manifest unknown\).*setup_linux.sh'):
            containers.image('image-host')


class CommandTest(LinuxWithDocker):
    def value(self, argv, option):
        return [argv[index + 1] for index, word in enumerate(argv) if word == option]

    def test_the_checkout_keeps_its_path_and_the_user_owns_the_files(self):
        argv = containers.command('image-host', ['python3', 'x.py'], {'A': 'b'})
        ref = containers.refs('image-host')[0]
        self.assertEqual(argv[:3], ['docker', 'run', '--rm'])
        self.assertEqual(argv[-3:], [ref, 'python3', 'x.py'])
        self.assertEqual(self.value(argv, '--user'), ['1000:1001'])
        self.assertEqual(self.value(argv, '--workdir'), [str(config.ROOT)])
        caches = self.home / '.cache/drivelink/ci-images'
        self.assertTrue(caches.is_dir())
        self.assertEqual(self.value(argv, '--volume'), [f'{config.ROOT}:{config.ROOT}', f'{caches}:{caches}'])
        self.assertEqual(self.value(argv, '--env'), [f'HOME={caches}', f'{containers.INSIDE}={ref}',
                                                    'TINI_KILL_PROCESS_GROUP=1', 'A=b'])

    def test_a_worktree_brings_its_git_folder(self):
        common = self.home / 'main/.git'
        with mock.patch.object(state, 'git_common_dir', return_value=common):
            self.assertIn(f'{common}:{common}', containers.command('image-host', ['x']))

    def test_the_sessions_certificate_replaces_ubuntus(self):
        bundle = self.home / 'ca.crt'
        os.environ['SSL_CERT_FILE'] = str(bundle)
        self.assertNotIn(containers.CA_BUNDLE, ' '.join(containers.command('image-host', ['x'])))  # no such file
        bundle.write_text('certificate', encoding='utf-8')
        self.assertIn(f'{bundle}:{containers.CA_BUNDLE}:ro', containers.command('image-host', ['x']))


class PlanTest(LinuxWithDocker):
    def test_a_check_that_can_run_here_does(self):
        steps = [config.Step('build', ['ninja'])]
        self.assertIs(containers.plan(check('fw-h723', lambda jobs: steps), '4'), steps)
        self.assertEqual(self.docker.pulled, [])

    def test_a_check_without_its_toolchain_runs_in_the_image(self):
        step, = containers.plan(check('fw-h723'), '4')
        self.assertEqual(step.argv[step.argv.index('python3'):], [
            'python3', 'tools/validate.py', '--only', 'fw-h723', '--force', '--verbose', '--jobs', '4'])
        self.assertIn('DRIVELINK_VALIDATE_OUT=build/validate/ci-image/fw-h723', step.argv)
        self.assertEqual(step.kind, 'build')

    def assert_unavailable(self, name='fw-h723', text='^no Qt here$'):
        with self.assertRaisesRegex(config.Unavailable, text):
            containers.plan(check(name), '4')
        self.assertEqual(self.docker.pulled, [])

    def test_a_check_without_an_image_stays_unavailable(self):
        self.assert_unavailable('ros')

    def test_no_image_on_windows_in_ci_in_a_container_or_without_docker(self):
        for patch in (mock.patch.object(config, 'WINDOWS', True), mock.patch.object(config, 'CI', True),
                      mock.patch.dict(os.environ, {containers.INSIDE: 'x'}),
                      mock.patch.object(containers.shutil, 'which', return_value=None)):
            with patch:
                self.assert_unavailable()

    def test_a_wrong_setting_stays_an_error(self):
        os.environ['DRIVELINK_ARM_TOOLCHAIN_BIN'] = str(self.home / 'none')
        plan = check('fw-h723', lambda jobs: workspace.require('arm.bin'))
        with self.assertRaisesRegex(workspace.SettingError, 'correct it'):
            containers.plan(plan, '4')
        self.assertEqual(self.docker.pulled, [])

    def test_the_checkouts_settings_do_not_hold_in_the_container(self):
        local = self.home / 'workspace.local.toml'
        local.write_text('[cache]\nccache = "/home/u/bin/ccache"\n', encoding='utf-8')
        with mock.patch.object(workspace, 'local_file', return_value=local):
            self.assertEqual(workspace.local_settings(), {'cache.ccache': '/home/u/bin/ccache'})
            os.environ[containers.INSIDE] = 'x'
            self.assertEqual(workspace.local_settings(), {})

    def test_ccache_disable_holds_in_the_container(self):
        os.environ['CCACHE_DISABLE'] = '1'
        self.assertIn('CCACHE_DISABLE=1', containers.command('image-host', ['x']))

    def test_a_stopped_docker_names_both_problems(self):
        with mock.patch.object(toolchains, 'need_running_docker', side_effect=config.Unavailable('Docker is not running')):
            self.assert_unavailable(text='^no Qt here; its CI image: Docker is not running$')


class DevTest(LinuxWithDocker):
    def dev(self, *argv, **patches):
        with mock.patch.object(dev, 'Host', side_effect=config.Unavailable('no Qt here')), \
                mock.patch.object(dev, 'run', return_value=7) as run:
            return dev.main(list(argv)), [call.args[0] for call in run.call_args_list]

    def test_a_host_command_runs_itself_in_the_image(self):
        code, ran = self.dev('host', 'test', '^host-unit$')
        self.assertEqual(code, 7)
        self.assertEqual(ran[0][-5:], ['python3', 'tools/dev.py', 'host', 'test', '^host-unit$'])
        self.assertIn(containers.refs('image-host')[0], ran[0])

    def test_a_wrong_setting_stays_an_error(self):
        with mock.patch.object(dev, 'Host', side_effect=workspace.SettingError('correct it')), \
                mock.patch.object(dev, 'run', side_effect=AssertionError):
            self.assertEqual(dev.main(['host', 'build']), 2)

    def test_other_commands_and_the_container_itself_report_the_missing_tool(self):
        self.assertEqual(self.dev('vdev'), (2, []))
        os.environ[containers.INSIDE] = 'x'
        self.assertEqual(self.dev('host', 'build'), (2, []))


class DaemonTest(unittest.TestCase):
    def test_a_cloud_session_leaves_the_ros_checks_to_ci(self):
        with mock.patch.object(config, 'CLOUD', True), mock.patch.object(config, 'CI', False), \
                mock.patch.object(toolchains, 'need_running_docker', side_effect=AssertionError):
            for plan in (plans.plan_ros_jazzy, plans.plan_ros_deb, plans.plan_ros_deb_install):
                with self.assertRaisesRegex(config.Unavailable, 'to CI'):
                    plan('4')

    def need(self, cloud, running):
        with mock.patch.object(toolchains, 'need'), mock.patch.object(config, 'CLOUD', cloud), \
                mock.patch.object(toolchains.shutil, 'which', return_value='/usr/bin/dockerd'), \
                mock.patch.object(toolchains, 'docker_running', return_value=running), \
                mock.patch.object(toolchains, 'start_docker', return_value=True) as start:
            toolchains.need_running_docker()
            return start.called

    def test_only_a_cloud_session_starts_the_daemon(self):
        self.assertTrue(self.need(cloud=True, running=False))
        self.assertFalse(self.need(cloud=True, running=True))
        with self.assertRaisesRegex(config.Unavailable, 'Docker is not running'):
            self.need(cloud=False, running=False)


class ReportTest(SchedulerHarnessMixin, unittest.TestCase):
    def test_a_crash_retry_in_the_container_is_reported_and_not_repeated(self):
        with tempfile.TemporaryDirectory() as folder:
            inner = Path(folder) / 'summary.json'
            script = Path(folder) / 'step.py'
            step = config.Step('in the CI image', [sys.executable, str(script)], kind='build', inner_report=inner)
            for retried in (True, False):
                inner.write_text(json.dumps({'checks': [{'compiler_crash_retried': retried}]}), encoding='utf-8')
                script.write_text('print("internal compiler error")', encoding='utf-8')
                self.assertEqual(runner.run_step('fw-h723', step, io.StringIO(), False), retried)
            script.write_text(f'open({str(Path(folder) / "runs")!r}, "a").write("x")\n'
                              'print("internal compiler error")\nraise SystemExit(1)', encoding='utf-8')
            with self.assertRaises(config.Failed):
                runner.run_step('fw-h723', step, io.StringIO(), False)
            self.assertEqual((Path(folder) / 'runs').read_text(), 'x')
            inner.unlink()
            self.assertFalse(runner.inner_retried(inner))

    def test_the_report_holds_the_check_that_ran_in_an_image(self):
        step = self.py_step('in the CI image', 'print("built")', kind='build')
        with mock.patch.object(containers, 'plan', return_value=[step]):
            code, report, _, _ = self.run_scheduler([config.Check('fw-h723', 'x', missing)], ['--only', 'fw-h723'])
        self.assertEqual((code, report['checks'][0]['status']), (0, 'passed'))


if __name__ == '__main__':
    unittest.main()
