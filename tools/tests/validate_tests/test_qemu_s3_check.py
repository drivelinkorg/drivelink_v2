"""The checks fw-s3-bench and qemu-s3: plans, what selects them, the CI job. tools/tests/test_qemu_s3.py tests tools/qemu_s3.py."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

import yaml

from . import _helpers  # noqa: F401  (puts tools/ on sys.path)
import bench_fw
import qemu_s3
from validation import checks, ci_affected, config, pathspecs, plans, state, toolchains

BENCH, QEMU = (next(check for check in checks.CHECKS if check.name == name) for name in ('fw-s3-bench', 'qemu-s3'))
FIRMWARE = 'firmware/platforms/esp_idf/core_os/src/kv_store_idf.cpp'

# Runs a script up to its argument parser and prints the repo's files it has loaded. It doesn't see an import inside a
# function: today those are only for a virtual device or for `--uid`, which the tests in QEMU don't use.
LOADS = '''
import json, os, runpy, sys, types
sys.modules.setdefault('serial', types.ModuleType('serial'))
sys.path.insert(0, os.path.dirname(sys.argv[1]))
sys.argv = [sys.argv[1], '--help']
try:
    runpy.run_path(sys.argv[0], run_name='__main__')
except SystemExit:
    pass
files = [getattr(module, '__file__', None) for module in list(sys.modules.values())]
print('LOADED' + json.dumps([file for file in files if file]))
'''


class PlanTest(unittest.TestCase):
    def test_the_bench_image_is_the_one_of_bench_fw(self):
        with mock.patch.object(toolchains, 'idf_env', return_value={'IDF_PATH': '/idf'}):
            build, check, paths = BENCH.plan('4')
        self.assertTrue(build.warning_free)
        self.assertEqual(build.cwd, config.ROOT / config.FW_S3)
        self.assertEqual(build.argv[2:], [*bench_fw.idf_options('bench', 'generic'), 'build'])
        self.assertEqual(check.argv[1:], ['tools/bench_fw.py', '_check-config', 'bench', 'generic'])
        folder = f'{config.FW_S3}/{bench_fw.build_dir("bench", "generic")}'
        self.assertEqual(paths.argv[1:], ['tools/s3_images.py', 'paths', f'{folder}/drivelink_v2.bin'])
        self.assertEqual((BENCH.locks, BENCH.artifacts_dir, BENCH.build_dir), ((folder,), folder, config.ROOT / folder))
        self.assertEqual(qemu_s3.BENCH_BUILD, config.ROOT / folder)

    def test_the_check_of_the_settings_is_bench_fw_s(self):
        with mock.patch.object(bench_fw, 'check_config') as check, mock.patch('builtins.print'):
            self.assertEqual(bench_fw.main(['_check-config', 'bench', 'generic']), 0)
            check.assert_called_once_with('bench', 'generic')
            check.side_effect = config.Failed('CONFIG_CORE_BENCH_CRASH must be enabled for bench')
            self.assertEqual(bench_fw.main(['_check-config', 'bench', 'generic']), 1)

    @staticmethod
    def system(code=0, stderr=''):
        return mock.patch.object(plans.subprocess, 'run',
                                 return_value=subprocess.CompletedProcess([], code, stdout='', stderr=stderr))

    def test_a_system_without_the_libraries_makes_it_unavailable(self):
        inside = (['wsl.exe'], {}, '/home/x', '/home/x/.cache/drivelink/key', 'ccache')
        for windows, says in ((False, r'\Aqemu_s3: QEMU needs'), (True, r'\Ain WSL: qemu_s3: QEMU needs')):
            with mock.patch.object(config, 'WINDOWS', windows), mock.patch.object(toolchains, 'need'), \
                    mock.patch.object(toolchains, 'linux_probe', return_value=inside), \
                    self.system(2, 'qemu_s3: QEMU needs libslirp.so.0: sudo apt-get install libslirp0\n'), \
                    self.assertRaisesRegex(config.Unavailable, says):
                QEMU.plan('3')

    def test_on_linux_it_builds_only_the_cli_and_runs_the_runner(self):
        with mock.patch.object(config, 'WINDOWS', False), mock.patch.object(toolchains, 'need') as need, \
                mock.patch.object(toolchains, 'ccache_env', return_value={'DRIVELINK_DEPS_CACHE': '/deps'}), \
                self.system() as system:
            configure, build, run = QEMU.plan('3')
        self.assertEqual(system.call_args.args[0], [config.python(), 'tools/qemu_s3.py', '--check'])
        need.assert_called_once_with('cmake', 'ninja', 'g++')
        self.assertEqual(configure.argv, ['cmake', '--preset', 'linux-no-gui', '-DFETCHCONTENT_BASE_DIR=/deps'])
        self.assertEqual(build.argv[-4:], ['--parallel', '3', '--target', 'drivelink-cli'])
        folder = build.argv[build.argv.index('--build') + 1]
        self.assertEqual(run.argv, [config.python(), 'tools/qemu_s3.py', '--cli', f'{folder}/cli/drivelink-cli'])
        self.assertEqual((run.cwd, run.kind), (config.ROOT, 'test'))

    def test_from_windows_it_runs_in_wsl_like_agent(self):
        inside = (['wsl.exe'], {}, '/home/x', '/home/x/.cache/drivelink/key', 'ccache')
        with mock.patch.object(config, 'WINDOWS', True), mock.patch.object(toolchains, 'linux_probe', return_value=inside) as probe, \
                self.system() as system:
            steps, agent = QEMU.plan('3'), plans.plan_agent('3')
        probe.assert_called_with('agent')
        self.assertEqual(system.call_args.args[0], ['wsl.exe', '--cd', str(config.ROOT), '--exec', 'python3', 'tools/qemu_s3.py',
                                                    '--check'])
        self.assertEqual(steps[0].argv, agent[0].argv)
        self.assertEqual(steps[1].argv, [*agent[1].argv, '--target', 'drivelink-cli'])
        self.assertEqual(steps[2].argv, ['wsl.exe', '--cd', str(config.ROOT), '--exec', 'python3', 'tools/qemu_s3.py', '--cli',
                                         '/home/x/.cache/drivelink/key/agent/cli/drivelink-cli'])

    def test_it_follows_the_builds_whose_output_it_reads(self):
        self.assertEqual(QEMU.after, ('fw-s3-package', 'fw-s3-bench'))
        for name in QEMU.after:
            producer = next(check for check in checks.CHECKS if check.name == name)
            self.assertTrue(producer.artifacts_dir, name)
        # The runner takes its default folders, which are the ones the two checks write.
        package = next(check for check in checks.CHECKS if check.name == 'fw-s3-package')
        self.assertEqual(qemu_s3.PACKAGES, config.ROOT / package.artifacts_dir)

    def test_the_artifacts_are_the_files_the_runner_reads(self):
        package = next(check for check in checks.CHECKS if check.name == 'fw-s3-package')
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(config, 'ROOT', Path(folder)):
            app = Path(folder, package.artifacts_dir, 'drivelink-firmware-1.2.3-esp32s3', 'drivelink-app.bin')
            app.parent.mkdir(parents=True)
            self.assertIsNone(state.artifacts_digest(package))
            app.write_bytes(b'one')
            first = state.artifacts_digest(package)
            app.write_bytes(b'two')
            self.assertNotEqual(first, state.artifacts_digest(package))
            for file in ('flasher_args.json', 'drivelink_v2.bin', 'ota_data_initial.bin', 'bootloader/bootloader.bin',
                         'partition_table/partition-table.bin'):
                before = state.artifacts_digest(BENCH)
                path = Path(folder, BENCH.artifacts_dir, file)
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b'one')
                self.assertNotEqual(before, state.artifacts_digest(BENCH), file)


class SelectionTest(unittest.TestCase):
    def jobs(self, *paths, draft=False):
        listing = '\0'.join(paths).encode()
        with mock.patch.object(state, 'git', return_value=listing):
            selected, own, _ = ci_affected.affected('base')
        run = ci_affected.ci_jobs(selected, own, pr=True, draft=draft)
        return {job for job, on in run.items() if on}

    def test_firmware_a_smoke_test_and_the_runner_select_the_job(self):
        for path in (FIRMWARE, 'firmware/targets/esp32s3/sdkconfig.bench', 'firmware/components/core/src/core.cpp',
                     *(test.script for test in qemu_s3.TESTS), 'host/test/bench/layout.py',
                     'tools/qemu_s3.py', 'tools/qemu_s3.json', 'tools/bench_fw.py'):
            for draft in (False, True):
                with self.subTest(path, draft=draft):
                    self.assertLessEqual({'qemu-s3', 'firmware', 'firmware-package'}, self.jobs(path, draft=draft))

    def test_a_local_run_builds_the_images_too(self):
        for path in (qemu_s3.TESTS[0].script, 'tools/qemu_s3.py', 'tools/package_fw.py'):
            with self.subTest(path), mock.patch.object(state, 'git', side_effect=[path.encode(), b'', b'']):
                selected, _, _ = ci_affected.affected('base', local=True)
                self.assertLessEqual({'qemu-s3', *QEMU.after}, set(selected))
        with mock.patch.object(state, 'git', side_effect=[b'host/cli/src/main.cpp', b'', b'']):
            self.assertFalse({'qemu-s3', *QEMU.after} & set(ci_affected.affected('base', local=True)[0]))

    def test_the_host_and_the_other_boards_alone_do_not(self):
        for path in ('host/libdrivelink/src/client.cpp', 'host/cli/src/main.cpp', 'host/vdev/src/main.cpp',
                     'host/test/bench/h723_led.py', 'host/test/bench/tests/test_layout.py', 'host/test/README.md',
                     'firmware/targets/stm32h723/app/main.cpp', 'aux_controller/common/src/channel_bank.cpp', 'docs/qemu.md'):
            with self.subTest(path):
                self.assertNotIn('qemu-s3', self.jobs(path))

    def test_every_module_that_a_smoke_test_loads_is_an_input(self):
        spec = checks.check_pathspec(QEMU)
        for script in (*(test.script for test in qemu_s3.TESTS), 'tools/qemu_s3.py'):
            with self.subTest(script):
                done = subprocess.run([sys.executable, '-c', LOADS, str(config.ROOT / script)], capture_output=True, text=True,
                                      encoding='utf-8', cwd=config.ROOT, env=dict(os.environ, PYTHONDONTWRITEBYTECODE='1'))
                self.assertIn('LOADED', done.stdout, done.stderr)
                loaded = {Path(file).resolve() for file in json.loads(done.stdout.rpartition('LOADED')[2])}
                files = {file.relative_to(config.ROOT).as_posix() for file in loaded if file.is_relative_to(config.ROOT)}
                self.assertEqual({file for file in files | {script} if not pathspecs.matches(file, spec)}, set())

    def test_the_named_inputs_exist(self):
        for path in checks.QEMU_S3_INPUTS:
            if not path.startswith(':'):
                self.assertTrue((config.ROOT / path).exists(), path)


class JobTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.jobs = yaml.safe_load((config.ROOT / '.github/workflows/ci.yml').read_text(encoding='utf-8'))['jobs']

    def artifacts(self, job, action):
        return {step['with']['name']: step['with']['path'] for step in self.jobs[job]['steps']
                if f'actions/{action}-artifact@' in step.get('uses', '')}

    def test_it_gets_what_the_two_firmware_jobs_upload(self):
        taken = self.artifacts('qemu-s3', 'download')
        self.assertEqual(taken, {'drivelink-firmware': 'build/firmware', 's3-bench-image': f'{config.FW_S3}/build_bench'})
        self.assertIn('drivelink-firmware', self.artifacts('firmware-package', 'upload'))
        uploaded = self.artifacts('firmware', 'upload')['s3-bench-image'].split()
        # As upload-artifact lays them out: below the folder that all of them share.
        self.assertEqual({path.partition('/build_bench/')[2] for path in uploaded},
                         {'flasher_args.json', '*.bin', 'bootloader/bootloader.bin', 'partition_table/partition-table.bin'})

    def test_the_bench_image_never_reaches_a_release(self):
        pattern, = [step['with']['pattern'] for step in self.jobs['release']['steps']
                    if 'actions/download-artifact@' in step.get('uses', '')]
        self.assertEqual(pattern, 'drivelink-*')
        self.assertFalse('s3-bench-image'.startswith('drivelink-'))

    def test_it_runs_in_the_container_of_the_firmware_and_keeps_failures(self):
        job = self.jobs['qemu-s3']
        self.assertEqual(job['container'], self.jobs['firmware']['container'])
        kept, = [step for step in job['steps'] if 'upload-artifact@' in step.get('uses', '')]
        self.assertEqual(kept['if'], 'failure()')
        self.assertIn(qemu_s3.OUT.relative_to(config.ROOT).as_posix(), kept['with']['path'])


if __name__ == '__main__':
    unittest.main()
