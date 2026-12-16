"""Exercise machine resolution and the command launcher without installed tools."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
import devenv
import doctor
from validation import config, toolchains, workspace


class MachineSettingsTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.machine = self.root / 'settings.toml'
        self.env = {workspace.CONFIG_ENV: str(self.machine), 'PATH': ''}

    def make(self, name):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.touch()
        return path

    def test_machine_location_works_in_unrelated_worktrees_and_preserves_precedence(self):
        exe = self.make('installed elsewhere/STM32_Programmer_CLI.exe')
        legacy = self.make('custom.exe')
        cli = self.make('override.exe')
        self.machine.write_text('[stm32]\nprogrammer = "installed elsewhere/STM32_Programmer_CLI.exe"\n',
                                encoding='utf-8')
        for checkout in ('wt-1', 'wt-2'):
            with mock.patch.object(config, 'ROOT', self.root / checkout):
                result = workspace.resolve('stm32.programmer', self.env)
                self.assertEqual((result.path, result.source), (exe, 'machine file'))
        key = 'stm32.programmer'
        local = {key: str(legacy)}
        env = {**self.env, 'DRIVELINK_STM32_PROGRAMMER_CLI': str(cli)}
        self.assertEqual(workspace.require(key, self.env, local), legacy)
        self.assertEqual(workspace.require(key, env, local), cli)
        self.assertEqual(workspace.require(key, env, local, override=exe), exe)
        invalid = workspace.resolve(key, {**env, 'DRIVELINK_STM32_PROGRAMMER_CLI': str(self.root)})
        self.assertIn('which is not a file', invalid.problem)

    def test_doctor_creates_machine_file_from_preview_and_preserves_existing_settings(self):
        entry = 'bench.inventory=bench inventory.toml'
        with mock.patch.dict(os.environ, self.env, clear=True):
            with mock.patch('sys.stdout'):
                self.assertEqual(doctor.main(['--set', entry]), 0)
                self.assertFalse(self.machine.exists())
                self.assertEqual(doctor.main(['--set', entry, '--write-config']), 0)
            self.assertEqual(workspace.machine_settings(), {'bench.inventory': 'bench inventory.toml'})
            with mock.patch('sys.stderr'):
                self.assertEqual(doctor.main(['--set', 'bench.inventory=other', '--write-config']), 2)
            inventory = self.make('bench inventory.toml')
            self.assertEqual(workspace.inventory_path(), inventory)

    def test_linux_export_keeps_case_and_nul_separated_values(self):
        sdk = self.root / 'IDF SDK'
        self.make('IDF SDK/export.sh')
        result = subprocess.CompletedProcess([], 0, 'IDF_PYTHON_ENV_PATH=/venv\0PathKey=one\ntwo\0', '')
        toolchains.idf_env.cache_clear()
        self.addCleanup(toolchains.idf_env.cache_clear)
        with mock.patch.object(config, 'WINDOWS', False), \
                mock.patch.object(toolchains, 'idf_tools_env', side_effect=dict), \
                mock.patch.dict(os.environ, {'IDF_PATH': str(sdk)}, clear=True), \
                mock.patch.object(toolchains.subprocess, 'run', return_value=result) as run:
            exported = toolchains.idf_env()
        self.assertEqual(exported['PathKey'], 'one\ntwo')
        self.assertEqual(run.call_args.args[0][-1], str(sdk / 'export.sh'))


class LauncherTest(unittest.TestCase):
    def test_preserves_arguments_exit_code_and_parent_environment(self):
        child = {'PATH': 'chosen tools'}
        before = os.environ.copy()
        with mock.patch.dict(toolchains.PROFILES, {'h723': lambda: child}), \
                mock.patch.object(devenv.shutil, 'which', return_value='chosen tools/cmake.exe') as which, \
                mock.patch.object(devenv.subprocess, 'call', return_value=17) as call:
            self.assertEqual(devenv.main(['h723', '--', 'cmake', '-S', 'source with spaces', ';']), 17)
        which.assert_called_once_with('cmake', path='chosen tools')
        call.assert_called_once_with(['chosen tools/cmake.exe', '-S', 'source with spaces', ';'], env=child)
        self.assertEqual(os.environ.copy(), before)


if __name__ == '__main__':
    unittest.main()
