"""Tests for the toolchain resolver (tools/validation/workspace.py)."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
from unittest import mock

from . import _helpers  # noqa: F401  (puts tools/ on sys.path)
from validation import checks, config, plans, state, toolchains, workspace

# shutil.which finds a program only by a PATHEXT extension on Windows.
EXE = '.exe' if os.name == 'nt' else ''
REPO = Path(__file__).resolve().parents[3]   # Folder's tests replace config.ROOT


class Folder(unittest.TestCase):
    """A temporary folder as the home and the repository root, with no local file."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        for patcher in (mock.patch.object(Path, 'home', return_value=self.root),
                        mock.patch.object(config, 'ROOT', self.root)):
            patcher.start()
            self.addCleanup(patcher.stop)

    def make(self, *parts):
        folder = self.root.joinpath(*parts)
        folder.mkdir(parents=True, exist_ok=True)
        return folder

    def local(self, text):
        (self.root / workspace.LOCAL_FILE).write_text(text, encoding='utf-8')


class OrderTest(Folder):
    def test_variable_then_local_file_then_detection(self):
        detected = self.make('esp', 'v5.5.2', 'esp-idf')
        local = self.make('local-idf')
        variable = self.make('variable-idf')
        self.assertEqual(workspace.resolve('esp_idf.path', env={}).path, detected)
        self.assertEqual(workspace.resolve('esp_idf.path', env={}).source, 'detected')
        self.local(f'[esp_idf]\npath = "{local.as_posix()}"\n')
        self.assertEqual(workspace.resolve('esp_idf.path', env={}).path, local)
        self.assertEqual(workspace.resolve('esp_idf.path', env={}).source, 'local file')
        found = workspace.resolve('esp_idf.path', env={'IDF_PATH': str(variable)})
        self.assertEqual((found.path, found.source), (variable, 'variable'))

    def test_an_empty_variable_is_unset(self):
        local = self.make('local-idf')
        self.local(f'[esp_idf]\npath = "{local.as_posix()}"\n')
        self.assertEqual(workspace.resolve('esp_idf.path', env={'IDF_PATH': '  '}).path, local)

    def test_a_setting_that_names_a_missing_folder_never_falls_through(self):
        self.make('esp', 'v5.5.2', 'esp-idf')
        found = workspace.resolve('esp_idf.path', env={'IDF_PATH': str(self.root / 'nope')})
        self.assertFalse(found.ok)
        self.assertIn('IDF_PATH names', found.problem)
        self.local('[esp_idf]\npath = "nope"\n')
        found = workspace.resolve('esp_idf.path', env={})
        self.assertFalse(found.ok)
        self.assertIn(f'esp_idf.path in {workspace.LOCAL_FILE}', found.problem)
        with self.assertRaisesRegex(config.Unavailable, 'which is not a folder'):
            workspace.require('esp_idf.path', env={})

    def test_local_paths_expand_home_and_start_at_the_repository(self):
        self.make('tools-folder')
        self.make('.espressif')
        self.local('[esp_idf]\ntools_path = "~/.espressif"\npython = "tools-folder"\n')
        self.assertEqual(workspace.resolve('esp_idf.tools_path', env={}).path,
                         Path(os.path.expanduser('~/.espressif')))
        self.assertEqual(workspace.resolve('esp_idf.python', env={}).path, self.root / 'tools-folder')

    def test_a_windows_drive_path_is_absolute(self):
        self.assertEqual(workspace.setting_path('D:/Qt/6.12.0/mingw_64'), Path('D:/Qt/6.12.0/mingw_64'))
        self.assertEqual(workspace.setting_path('D:\\Qt'), Path('D:\\Qt'))

    def test_default_windows_install_folders_are_unchanged(self):
        self.assertEqual(workspace.PRESET_QT_ROOT, Path('C:/Qt/6.12.0/mingw_64'))
        self.assertEqual(workspace.DEFAULT_UCRT_BIN, Path('C:/msys64/ucrt64/bin'))
        self.assertEqual(workspace.DEFAULT_IDF_WIN_DIRS, (
            Path(f'C:/esp/v{workspace.IDF_VERSION}/esp-idf'),
            Path(f'C:/Espressif/frameworks/esp-idf-v{workspace.IDF_VERSION}'),
        ))


class JscpdOrderTest(Folder):
    """dup.jscpd: variable, local file, machine file, then PATH, then Python's scripts folders."""

    def program(self, *parts):
        path = self.make(*parts) / f'jscpd{EXE}'
        path.write_text('', encoding='utf-8')
        path.chmod(0o755)
        return path

    def test_variable_local_machine_path_then_scripts(self):
        scripts = self.program('scripts')
        on_path = self.program('on-path')
        machine = self.program('machine')
        local = self.program('local')
        variable = self.program('variable')
        config_file = self.root / 'workspace.toml'
        config_file.write_text(f'[dup]\njscpd = "{machine.as_posix()}"\n', encoding='utf-8')
        with mock.patch.object(workspace, 'python_scripts', return_value=[scripts.parent]):
            def found(env):
                result = workspace.resolve('dup.jscpd', env=env)
                return result.path, result.source
            self.assertEqual(found({'PATH': ''}), (scripts, 'detected'))
            self.assertEqual(found({'PATH': str(on_path.parent)}), (on_path.absolute(), 'detected'))
            env = {'PATH': str(on_path.parent), workspace.CONFIG_ENV: str(config_file)}
            self.assertEqual(found(env), (machine, 'machine file'))
            self.local(f'[dup]\njscpd = "{local.as_posix()}"\n')
            self.assertEqual(found(env), (local, 'local file'))
            env['DRIVELINK_JSCPD'] = str(variable)
            self.assertEqual(found(env), (variable, 'variable'))

    def test_not_found_names_where_it_looked_and_the_install(self):
        with mock.patch.object(workspace, 'python_scripts', return_value=[self.root / 'scripts']):
            result = workspace.resolve('dup.jscpd', env={'PATH': ''})
        self.assertFalse(result.ok)
        line = workspace.fix(result)
        self.assertIn((self.root / 'scripts' / f'jscpd{EXE}').as_posix(), line)
        self.assertIn('tools/setup_linux.sh dup', line)
        self.assertIn('DRIVELINK_JSCPD', line)

    def test_a_variable_naming_a_missing_program_never_falls_through(self):
        self.program('scripts')
        with mock.patch.object(workspace, 'python_scripts', return_value=[self.root / 'scripts']):
            result = workspace.resolve('dup.jscpd', env={'DRIVELINK_JSCPD': str(self.root / 'nope')})
        self.assertFalse(result.ok)
        self.assertIn('DRIVELINK_JSCPD names', result.problem)

    def test_scripts_folders_are_this_pythons(self):
        folders = workspace.python_scripts()
        self.assertTrue(folders)
        self.assertEqual(len(folders), len(set(folders)))

    def test_version_from_jscpd_version(self):
        done = subprocess.CompletedProcess([], 0, stdout='jscpd 5.4.4\n', stderr='')
        with mock.patch.object(workspace.subprocess, 'run', return_value=done) as run:
            self.assertEqual(workspace.jscpd_version('jscpd'), '5.4.4')
        self.assertEqual(run.call_args.args[0], ['jscpd', '--version'])
        with mock.patch.object(workspace.subprocess, 'run', side_effect=FileNotFoundError):
            self.assertIsNone(workspace.jscpd_version('jscpd'))


class LintToolsTest(Folder):
    """lint.*: found as dup.jscpd is, but in Python's scripts folders first; the pins from one file."""

    def setUp(self):
        super().setUp()
        self.pins = self.make('tools') / 'requirements-lint.txt'
        self.pins.write_text((REPO / workspace.LINT_REQUIREMENTS).read_text(encoding='utf-8'), encoding='utf-8')

    def program(self, folder, name='shellcheck'):
        path = self.make(folder) / f'{name}{EXE}'
        path.write_text('', encoding='utf-8')
        path.chmod(0o755)
        return path

    def test_scripts_then_path_and_a_variable_over_both(self):
        on_path, scripts, variable = (self.program(name) for name in ('on-path', 'scripts', 'variable'))
        env = {'PATH': str(on_path.parent)}
        with mock.patch.object(workspace, 'python_scripts', return_value=[scripts.parent]):
            self.assertEqual(workspace.resolve('lint.shellcheck', env=env).path, scripts)
            env['DRIVELINK_SHELLCHECK'] = str(variable)
            self.assertEqual(workspace.resolve('lint.shellcheck', env=env).path, variable)
        with mock.patch.object(workspace, 'python_scripts', return_value=[self.root / 'empty']):
            self.assertEqual(workspace.resolve('lint.shellcheck', env={'PATH': str(on_path.parent)}).path,
                             on_path.absolute())

    def test_each_tool_has_its_item_and_pin(self):
        self.assertEqual({key for key in workspace.ITEMS if key.startswith('lint.')}, set(workspace.LINT_PACKAGES))
        versions = workspace.lint_versions()
        self.assertEqual(set(versions), set(workspace.LINT_PACKAGES))
        for key, version in versions.items():
            self.assertRegex(version, r'^\d+\.\d+\.\d+$', key)

    def test_the_pins_are_read_from_the_file(self):
        pins = 'actionlint-py==9.8.7.24\nruff==1.2.3\nshellcheck-py==4.5.6.1  # a note\nzizmor==7.8.9\n'
        self.pins.write_text(pins, encoding='utf-8')
        self.assertEqual(workspace.lint_versions(self.root),
                         {'lint.ruff': '1.2.3', 'lint.shellcheck': '4.5.6', 'lint.actionlint': '9.8.7',
                          'lint.zizmor': '7.8.9'})
        self.pins.write_text('ruff==1.2.3\n', encoding='utf-8')
        with self.assertRaisesRegex(workspace.WorkspaceError, 'has no pin for shellcheck-py'):
            workspace.lint_versions(self.root)

    def test_no_other_file_pins_them(self):
        packages = '|'.join(workspace.LINT_PACKAGES.values())
        pin = re.compile(rf'\b(?:{packages})(?:==|@)\d')
        for name in ('tools/requirements-dev.txt', 'tools/setup_linux.sh', 'tools/cloud_setup.sh',
                     '.github/workflows/ci.yml'):
            text = (REPO / name).read_text(encoding='utf-8')
            self.assertIsNone(pin.search(text), name)
        requirements = (REPO / 'tools/requirements-dev.txt').read_text(encoding='utf-8')
        self.assertIn('\n-r requirements-lint.txt\n', requirements)

    def test_another_version_is_refused_with_the_install_command(self):
        path = self.program('scripts')
        with mock.patch.object(workspace, 'python_scripts', return_value=[path.parent]), \
                mock.patch.object(workspace, 'program_version', return_value='0.9.0'):
            with self.assertRaises(workspace.WorkspaceError) as caught:
                workspace.lint_program('lint.shellcheck', env={'PATH': ''})
        pin = workspace.lint_versions()['lint.shellcheck']
        self.assertIn(f'reports 0.9.0, not shellcheck {pin}', str(caught.exception))
        self.assertIn('pip install -r tools/requirements-lint.txt', str(caught.exception))
        with mock.patch.object(workspace, 'python_scripts', return_value=[path.parent]), \
                mock.patch.object(workspace, 'program_version', return_value=pin):
            self.assertEqual(workspace.lint_program('lint.shellcheck', env={'PATH': ''}), path)

    def test_a_missing_tool_names_the_install_command(self):
        with mock.patch.object(workspace, 'python_scripts', return_value=[self.root / 'scripts']), \
                self.assertRaisesRegex(workspace.WorkspaceError, 'zizmor .* not found.*requirements-lint.txt'):
            workspace.lint_program('lint.zizmor', env={'PATH': ''})

    def test_the_version_each_tool_prints(self):
        for printed, version in (('ruff 0.17.8\n', '0.17.8'), ('zizmor 1.33.1\n', '1.33.1'),
                                 ('1.7.12\ninstalled by downloading from release page\nbuilt with go1.26.1\n', '1.7.12'),
                                 ('ShellCheck - shell script analysis tool\nversion: 0.12.0\n', '0.12.0')):
            done = subprocess.CompletedProcess([], 0, stdout=printed, stderr='')
            with mock.patch.object(workspace.subprocess, 'run', return_value=done):
                self.assertEqual(workspace.program_version('x'), version)


class IdfToolsEnvTest(Folder):
    """toolchains.idf_tools_env: ESP-IDF tools folder and Python from variable or local file."""

    def test_without_settings_env_is_left_for_esp_idf(self):
        bare = self.make('bare')
        env = toolchains.idf_tools_env({'IDF_TOOLS_PATH': str(bare), 'PATH': 'x'})
        self.assertEqual(env['IDF_TOOLS_PATH'], str(bare))
        self.assertEqual(env['PATH'], 'x')
        plain = toolchains.idf_tools_env({'PATH': 'x'})
        self.assertNotIn('IDF_TOOLS_PATH', plain)
        self.assertEqual(plain['PATH'], 'x')

    def test_a_missing_tools_path_variable_stops(self):
        with self.assertRaisesRegex(config.Unavailable, 'IDF_TOOLS_PATH'):
            toolchains.idf_tools_env({'IDF_TOOLS_PATH': str(self.root / 'gone'), 'PATH': 'x'})

    def test_local_file_keys_apply_tools_path_and_python(self):
        tools = self.make('Espressif')
        python = self.make('Espressif', 'tools', 'idf-python', '3.11.2')
        self.local(f'[esp_idf]\ntools_path = "{tools.as_posix()}"\npython = "{python.as_posix()}"\n')
        env = toolchains.idf_tools_env({'PATH': 'x'})
        self.assertEqual(env['IDF_TOOLS_PATH'], str(tools))
        self.assertEqual(env['PATH'].split(os.pathsep), [str(python), 'x'])

    def test_local_file_keys_naming_missing_folders_stop(self):
        self.local('[esp_idf]\ntools_path = "nope"\n')
        with self.assertRaisesRegex(config.Unavailable, 'esp_idf.tools_path'):
            toolchains.idf_tools_env({'PATH': 'x'})
        self.local('[esp_idf]\npython = "nope"\n')
        with self.assertRaisesRegex(config.Unavailable, 'esp_idf.python'):
            toolchains.idf_tools_env({'PATH': 'x'})
        with self.assertRaisesRegex(config.Unavailable, 'DRIVELINK_IDF_PYTHON'):
            toolchains.idf_tools_env({'PATH': 'x', 'DRIVELINK_IDF_PYTHON': str(self.root / 'gone')})

    def test_an_ucrt_variable_naming_a_missing_folder_stops(self):
        self.assertIsNone(workspace.ucrt_bin_or_none({}) if not config.WINDOWS else None)
        with self.assertRaisesRegex(config.Unavailable, 'DRIVELINK_UCRT_BIN'):
            workspace.ucrt_bin_or_none({'DRIVELINK_UCRT_BIN': str(self.root / 'gone')})


class LocalFileTest(Folder):
    def test_no_file_is_no_settings(self):
        self.assertEqual(workspace.local_settings(), {})

    def test_tables_flatten_to_keys(self):
        self.local('[qt]\nroot = "D:/Qt/6.12.0/mingw_64"\ntools = "D:/Qt/Tools"\n'
                   '[msys2]\nucrt_bin = "D:/msys64/ucrt64/bin"\n')
        self.assertEqual(workspace.local_settings(), {
            'qt.root': 'D:/Qt/6.12.0/mingw_64', 'qt.tools': 'D:/Qt/Tools', 'msys2.ucrt_bin': 'D:/msys64/ucrt64/bin'})

    def test_bad_files_name_the_problem(self):
        for text, message in (('[qt\n', 'template'),
                              ('[qt]\nroots = "x"\n', 'unknown key qt.roots'),
                              ('[qt]\nroot = 3\n', 'nonempty string in quotes'),
                              ('qt = "x"\n', 'qt is not a table')):
            with self.subTest(text=text):
                self.local(text)
                with self.assertRaisesRegex(workspace.WorkspaceError, message):
                    workspace.local_settings()

    def test_the_template_parses_and_names_every_item(self):
        template = Path(__file__).resolve().parents[3] / workspace.TEMPLATE
        text = template.read_text(encoding='utf-8')
        self.local('\n'.join(line[2:] for line in text.splitlines() if re.match(r'# (\[|\w+ = )', line)))
        self.assertEqual(sorted(workspace.local_settings()), sorted(workspace.ITEMS))


class DetectionTest(Folder):
    def setUp(self):
        super().setUp()
        for attr, fake in (
            ('PRESET_QT_ROOT', self.root / 'default-qt/6.12.0/mingw_64'),
            ('DEFAULT_UCRT_BIN', self.root / 'default-msys2/ucrt64/bin'),
            ('DEFAULT_IDF_WIN_DIRS', (
                self.root / 'default-esp/v5.5.2/esp-idf',
                self.root / 'default-espressif/frameworks/esp-idf-v5.5.2',
            )),
        ):
            patcher = mock.patch.object(workspace, attr, fake)
            patcher.start()
            self.addCleanup(patcher.stop)

    def windows(self, path=''):
        return mock.patch.object(config, 'WINDOWS', True), {'PATH': path}

    def test_qt_kit_is_looked_for_at_c_qt_then_home_then_qmake(self):
        patch, env = self.windows()
        with patch:
            tried = workspace.resolve('qt.root', env=env).tried
            self.assertEqual(tried, (workspace.PRESET_QT_ROOT, self.root / 'Qt/6.12.0/mingw_64'))
            home_kit = self.make('Qt', '6.12.0', 'mingw_64')
            self.assertEqual(workspace.resolve('qt.root', env=env).path, home_kit)

    def test_qt_kit_of_a_qmake_on_path(self):
        kit = self.make('D', 'Qt', '6.12.0', 'mingw_64')
        qmake = self.make('D', 'Qt', '6.12.0', 'mingw_64', 'bin') / f'qmake{EXE}'
        qmake.write_text('')
        qmake.chmod(0o755)
        patch, env = self.windows(str(qmake.parent))
        with patch:
            self.assertEqual(workspace.resolve('qt.root', env=env).path, kit.resolve())

    def test_qt_tools_sit_beside_the_kit(self):
        kit = self.make('Qt', '6.12.0', 'mingw_64')
        tools = self.make('Qt', 'Tools')
        patch, env = self.windows()
        with patch:
            self.assertEqual(workspace.resolve('qt.tools', env=env).path, tools)
            env = {'DRIVELINK_QT_ROOT': str(kit)}
            self.assertEqual(workspace.qt_dirs(env)[1], tools / 'CMake_64/bin')

    def test_host_programs_run_with_qt_runtime_first_on_path(self):
        kit = self.make('Qt', '6.12.0', 'mingw_64')
        tools = self.make('Qt', 'Tools')
        msys2 = str(self.make('msys64', 'ucrt64', 'bin'))  # no drive letter off Windows, where ':' splits PATH
        env = {'DRIVELINK_QT_ROOT': str(kit), 'PATH': msys2}
        with mock.patch.object(config, 'WINDOWS', True):
            result = workspace.host_runtime_env(env)
        self.assertEqual(result['PATH'].split(';'),
                         [str(tools / name) for name in workspace.QT_TOOL_DIRS] + [msys2])
        self.assertEqual(env['PATH'], msys2)  # a copy
        with mock.patch.object(config, 'WINDOWS', False):
            self.assertEqual(workspace.host_runtime_env(env), env)
        with mock.patch.object(config, 'WINDOWS', True), \
                self.assertRaisesRegex(workspace.WorkspaceError, 'correct it'):
            workspace.host_runtime_env({'DRIVELINK_QT_TOOLS': str(self.root / 'missing'), 'PATH': ''})

    def test_qt_and_msys2_are_not_detected_off_windows(self):
        self.make('Qt', '6.12.0', 'mingw_64')
        with mock.patch.object(config, 'WINDOWS', False):
            self.assertIsNone(workspace.resolve('qt.root', env={}).path)
            self.assertIsNone(workspace.resolve('msys2.ucrt_bin', env={}).path)

    def test_msys2_from_a_ucrt64_gcc_on_path(self):
        ucrt = self.make('m', 'ucrt64', 'bin')
        gcc = ucrt / f'gcc{EXE}'
        gcc.write_text('')
        gcc.chmod(0o755)
        other = self.make('strawberry', 'bin')
        (other / f'gcc{EXE}').write_text('')
        (other / f'gcc{EXE}').chmod(0o755)
        with mock.patch.object(config, 'WINDOWS', True):
            self.assertEqual(workspace.resolve('msys2.ucrt_bin', env={'PATH': str(ucrt)}).path, ucrt)
            self.assertIsNone(workspace.resolve('msys2.ucrt_bin', env={'PATH': str(other)}).path)

    def test_esp_idf_order(self):
        with mock.patch.object(config, 'WINDOWS', True):
            tried = workspace.resolve('esp_idf.path', env={}).tried
        self.assertEqual(tried, (self.root / 'esp/v5.5.2/esp-idf', *workspace.DEFAULT_IDF_WIN_DIRS,
                                 self.root / 'esp/esp-idf'))
        latest = self.make('esp', 'esp-idf')
        self.assertEqual(workspace.resolve('esp_idf.path', env={}).path, latest)

    def test_optional_items_are_left_to_esp_idf(self):
        found = workspace.resolve('esp_idf.tools_path', env={})
        self.assertEqual((found.path, found.source, found.tried), (None, '', ()))

    def test_the_fix_line_names_where_it_looked_and_how_to_set_it(self):
        with mock.patch.object(config, 'WINDOWS', True):
            line = workspace.fix(workspace.resolve('qt.root', env={}))
        self.assertIn(workspace.PRESET_QT_ROOT.as_posix(), line)
        self.assertIn('qt.root in the machine config', line)
        self.assertIn('DRIVELINK_QT_ROOT', line)


class VersionTest(Folder):
    def test_idf_version_reads_version_cmake(self):
        idf = self.make('idf', 'tools', 'cmake').parents[1]
        (idf / 'tools/cmake/version.cmake').write_text(
            'set(IDF_VERSION_MAJOR 5)\nset(IDF_VERSION_MINOR 5)\nset(IDF_VERSION_PATCH 2)\n')
        self.assertEqual(workspace.idf_version(idf), '5.5.2')
        self.assertIsNone(workspace.idf_version(self.root / 'missing'))

    def test_tool_versions(self):
        done = subprocess.CompletedProcess([], 0, stdout='16.2.0\n', stderr='')
        with mock.patch.object(workspace.subprocess, 'run', return_value=done) as run:
            self.assertEqual(workspace.gcc_version('g++'), '16.2.0')
            self.assertEqual(workspace.qt_version(Path('C:/Qt/6.12.0/mingw_64')), '16.2.0')
        self.assertEqual(run.call_args.args[0], [str(Path('C:/Qt/6.12.0/mingw_64/bin/qmake.exe')),
                                                 '-query', 'QT_VERSION'])
        with mock.patch.object(workspace.subprocess, 'run', side_effect=FileNotFoundError):
            self.assertIsNone(workspace.gcc_version('g++'))
        self.assertEqual(workspace.major('16.2.0'), 16)
        self.assertIsNone(workspace.major(None))


class HostWindowsLocationTest(Folder):
    """host-win with Qt somewhere else, and with a variable that names a missing folder."""

    def test_qt_elsewhere_reaches_the_configure_and_path(self):
        kit = self.make('Qt', '6.12.0', 'mingw_64')
        tools = self.make('Qt', 'Tools')
        for name in workspace.QT_TOOL_DIRS:
            self.make('Qt', 'Tools', name)
        done = subprocess.CompletedProcess([], 0, stdout='13.1.0\n', stderr='')
        env = {'PATH': 'C:/Windows', 'DRIVELINK_QT_ROOT': str(kit), 'DRIVELINK_QT_TOOLS': str(tools)}
        with mock.patch.dict(os.environ, env, clear=True), \
                mock.patch.object(workspace.subprocess, 'run', return_value=done):
            steps = plans.plan_host_win('2')
        self.assertEqual(steps[0].env['DRIVELINK_QT_CXX'], (tools / 'mingw1310_64/bin/g++.exe').as_posix())
        self.assertEqual(steps[0].env['DRIVELINK_QT_ROOT'], kit.as_posix())
        self.assertEqual(steps[0].env['PATH'].split(';')[0], str(tools / 'mingw1310_64/bin'))

    def test_a_qt_variable_at_a_missing_folder_stops_host_win_with_the_fix_line(self):
        missing = self.root / 'no-qt'
        with mock.patch.dict(os.environ, {'PATH': '', 'DRIVELINK_QT_ROOT': str(missing)}, clear=True):
            line = workspace.fix(workspace.resolve('qt.root'))
            with self.assertRaises(config.Unavailable) as error:
                plans.plan_host_win('2')
        self.assertEqual(str(error.exception), line)
        self.assertIn(f'DRIVELINK_QT_ROOT names {missing}', line)


class PassCacheTest(Folder):
    def test_moving_qt_changes_host_win_and_not_gen(self):
        by_name = {check.name: check for check in checks.CHECKS}
        listing = b'tools/validate.py\0'
        (self.root / 'tools').mkdir()
        (self.root / 'tools/validate.py').write_text('')
        first, second = self.make('qt-a'), self.make('qt-b')

        def prints(qt):
            with mock.patch.dict(os.environ, {'DRIVELINK_QT_ROOT': str(qt), 'DRIVELINK_QT_TOOLS': str(qt)}), \
                    mock.patch.object(config, 'CI', False), \
                    mock.patch.object(state, 'git', return_value=listing):
                return state.fingerprint(by_name['host-win']), state.fingerprint(by_name['gen'])

        host_a, gen_a = prints(first)
        host_b, gen_b = prints(second)
        self.assertNotEqual(host_a, host_b)
        self.assertEqual(gen_a, gen_b)

    def test_every_toolchain_name_is_a_resolver_item(self):
        for check in checks.CHECKS:
            for key in check.toolchain:
                self.assertIn(key, workspace.ITEMS, check.name)

    def test_a_broken_local_file_still_gives_a_fingerprint(self):
        self.local('[qt\n')
        self.assertTrue(workspace.fingerprint(('qt.root',)))
        self.assertEqual(workspace.fingerprint(()), '')


if __name__ == '__main__':
    unittest.main()
