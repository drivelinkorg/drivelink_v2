"""Hardware-free checks of tools/doctor.py: lines, fixes, exit codes and presets."""
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import doctor
from validation import config, workspace


def found(key, path, source='detected'):
    return workspace.Found(workspace.ITEMS[key], Path(path), source)


def missing(key, problem=''):
    return workspace.Found(workspace.ITEMS[key], tried=(Path('/nowhere'),), problem=problem)


def resolver(**paths):
    """A workspace.resolve stand-in: keys given (dots as __) are found, the rest missing."""
    def resolve(key, env=None, settings=None):
        path = paths.get(key.replace('.', '__'))
        return found(key, path) if path else missing(key)
    return resolve


class PythonVersionTest(unittest.TestCase):
    def test_old_python_is_named_with_the_fix(self):
        message = doctor.too_old((3, 9, 7, 'final', 0))
        self.assertIn('Python 3.9.7', message)
        self.assertIn('3.11 or newer', message)

    def test_new_enough_python_says_nothing(self):
        self.assertEqual(doctor.too_old((3, 11, 0, 'final', 0)), '')
        self.assertEqual(doctor.too_old((3, 13, 1, 'final', 0)), '')


class LinuxGoalsTest(unittest.TestCase):
    def setUp(self):
        for target, value in ((config, 'WINDOWS'), (doctor.config, 'WINDOWS')):
            patch = mock.patch.object(target, value, False)
            patch.start()
            self.addCleanup(patch.stop)

    def names(self, goal):
        with mock.patch.object(doctor, 'run', return_value=mock.Mock(returncode=0)), \
                mock.patch.object(doctor.shutil, 'which', side_effect=lambda name: f'/usr/bin/{name}'):
            return [line.name for line in doctor.goal_lines(goal, {})]

    def test_quick_checks_packages_compilers_and_the_linux_host_packages(self):
        names = self.names('quick')
        self.assertIn('Python packages', names)
        self.assertIn('CMake and Ninja', names)
        self.assertIn('Native compilers (GCC)', names)
        self.assertIn('Linux host packages (tools/setup_linux.sh)', names)
        self.assertFalse([name for name in names if 'ESP-IDF' in name])

    def test_fw_checks_only_esp_idf(self):
        with mock.patch.object(workspace, 'resolve', side_effect=resolver()):
            names = self.names('fw')
        self.assertEqual(names[:2], ['ESP-IDF v5.5.2', 'ESP-IDF Python environment'])

    def test_missing_linux_packages_fix_is_setup_linux(self):
        with mock.patch.object(doctor, 'run', return_value=mock.Mock(returncode=1)):
            line = doctor.linux_packages_line('host')
        self.assertTrue(line.failed)
        self.assertEqual(line.fix, 'sudo sh tools/setup_linux.sh host')

    def test_missing_tool_on_path_is_named(self):
        with mock.patch.object(doctor.shutil, 'which', side_effect=lambda name: None if name == 'ninja' else name):
            [line] = doctor.path_tools_lines(('cmake', 'ninja'), 'CMake and Ninja', 'fix it')
        self.assertEqual((line.state, line.detail, line.fix), ('missing', 'not on PATH: ninja', 'fix it'))


class WindowsLinesTest(unittest.TestCase):
    def setUp(self):
        patch = mock.patch.object(config, 'WINDOWS', True)
        patch.start()
        self.addCleanup(patch.stop)

    def test_qt_at_the_wrong_version_is_wrong_with_the_fix(self):
        with mock.patch.object(workspace, 'resolve', side_effect=resolver(qt__root='D:/Qt/6.8.0/mingw_64')), \
                mock.patch.object(workspace, 'qt_version', return_value='6.8.0'):
            line = doctor.qt_kit_line({})
        self.assertEqual(line.state, 'wrong')
        self.assertIn('6.8.0', line.detail)
        self.assertIn('DRIVELINK_QT_ROOT', line.fix)

    def test_qt_at_the_right_version_says_where_and_how_it_was_found(self):
        with mock.patch.object(workspace, 'resolve',
                               side_effect=lambda key, env=None, settings=None:
                               found(key, 'D:/Qt/6.12.0/mingw_64', 'local file')), \
                mock.patch.object(workspace, 'qt_version', return_value=workspace.QT_VERSION):
            line = doctor.qt_kit_line({})
        self.assertEqual(line.state, 'ok')
        self.assertEqual(line.detail, f'D:/Qt/6.12.0/mingw_64 ({workspace.LOCAL_FILE})')

    def test_bad_explicit_setting_shows_the_resolver_fix_line(self):
        problem = missing('qt.root', problem='DRIVELINK_QT_ROOT names D:/Qt, which does not exist')
        with mock.patch.object(workspace, 'resolve', return_value=problem):
            line = doctor.qt_kit_line({})
        self.assertEqual(line.state, 'wrong')
        self.assertEqual(line.fix, workspace.fix(problem))

    def test_ucrt_gcc_must_be_major_16(self):
        with mock.patch.object(workspace, 'resolve', side_effect=resolver(msys2__ucrt_bin='C:/msys64/ucrt64/bin')):
            with mock.patch.object(workspace, 'gcc_version', return_value='16.1.0'):
                self.assertEqual(doctor.ucrt_line({}).state, 'ok')
            with mock.patch.object(workspace, 'gcc_version', return_value='15.2.0'):
                line = doctor.ucrt_line({})
        self.assertEqual(line.state, 'wrong')
        self.assertIn('pacman -Syu', line.fix)

    def esp_line(self, environ):
        """idf_tools_line with ~/.espressif empty but for Pythons, and C:/Espressif holding python_env."""
        with tempfile.TemporaryDirectory() as home:
            espressif = Path(home) / '.espressif'
            for version in ('3.9.0', '3.11.2'):
                (espressif / 'tools/idf-python' / version).mkdir(parents=True)
            installer = Path(home) / 'Espressif'
            (installer / 'python_env/idf5.5_py3.11_env').mkdir(parents=True)
            with mock.patch.object(doctor, 'espressif_homes', return_value=[espressif, installer]), \
                    mock.patch.dict(doctor.os.environ, environ, clear=True), \
                    mock.patch.object(doctor.toolchains, 'idf_tools_env',
                                      return_value={'IDF_TOOLS_PATH': str(espressif)}), \
                    mock.patch.object(workspace, 'resolve', side_effect=resolver()):
                return doctor.idf_tools_line({}), espressif, installer

    def test_known_esp_idf_failure_names_the_local_file_lines(self):
        line, espressif, installer = self.esp_line({})
        self.assertEqual(line.state, 'missing')
        self.assertIn('export.ps1 fails', line.detail)
        self.assertIn(f'[esp_idf] tools_path = "{installer.as_posix()}"', line.fix)
        self.assertIn(f'python = "{(espressif / "tools/idf-python/3.11.2").as_posix()}"', line.fix)
        self.assertNotIn('install.ps1', line.fix)
        self.assertNotIn('clear the IDF_TOOLS_PATH', line.fix)

    def test_idf_tools_path_variable_must_be_cleared_first(self):
        line, _, _ = self.esp_line({'IDF_TOOLS_PATH': 'D:/x'})
        self.assertIn('clear the IDF_TOOLS_PATH variable (it names D:/x)', line.fix)

    def test_local_file_line_naming_a_missing_folder_is_wrong(self):
        error = workspace.WorkspaceError('ESP-IDF Python: esp_idf.python names C:/nope')
        with mock.patch.dict(doctor.os.environ, {}, clear=True), \
                mock.patch.object(doctor.toolchains, 'idf_tools_env', side_effect=error):
            line = doctor.idf_tools_line({})
        self.assertEqual((line.state, line.fix), ('wrong', str(error)))

    def test_python_versions_sort_by_number(self):
        names = sorted((Path(name) for name in ('3.11.2', '3.9.0', '3.10.1')), key=doctor.version_key)
        self.assertEqual([path.name for path in names], ['3.9.0', '3.10.1', '3.11.2'])

    def test_host_goal_checks_qt_cmake_and_ninja(self):
        with mock.patch.object(workspace, 'resolve',
                               side_effect=resolver(qt__root='D:/Qt/6.12.0/mingw_64', qt__tools='D:/Qt/Tools')), \
                mock.patch.object(workspace, 'qt_version', return_value=workspace.QT_VERSION), \
                mock.patch.object(workspace, 'gcc_version', return_value=workspace.QT_MINGW_GCC), \
                mock.patch.object(doctor, 'wsl_line', return_value=doctor.Line('WSL', 'ok')):
            lines = {line.name: line for line in doctor.goal_lines('host', {})}
        self.assertEqual(lines["Qt's CMake and Ninja"].state, 'missing')  # no D:/Qt/Tools here


class OutputTest(unittest.TestCase):
    def run_main(self, argv, lines):
        out = io.StringIO()
        with mock.patch.object(doctor, 'report', return_value=lines):
            code = doctor.main(argv, out)
        return code, out.getvalue()

    def test_all_found_exits_0(self):
        code, text = self.run_main(['--for', 'quick'], [doctor.Line('Python 3.11+', 'ok', '3.13')])
        self.assertEqual(code, 0)
        self.assertIn('Everything this goal needs is here.', text)

    def test_anything_missing_exits_2_with_its_fix(self):
        lines = [doctor.Line('Python 3.11+', 'ok'), doctor.Line('Qt', 'missing', fix='install Qt')]
        code, text = self.run_main(['--for', 'host'], lines)
        self.assertEqual(code, 2)
        self.assertIn('fix: install Qt', text)
        self.assertIn('1 item to fix.', text)

    def test_json_carries_every_line(self):
        lines = [doctor.Line('Python 3.11+', 'ok'), doctor.Line('Qt', 'wrong', '6.8.0', 'install 6.12.0')]
        code, text = self.run_main(['--json'], lines)
        data = json.loads(text)
        self.assertEqual(code, 2)
        self.assertEqual((data['goal'], data['ok']), ('all', False))
        self.assertEqual(data['items'][1], {'name': 'Qt', 'state': 'wrong', 'detail': '6.8.0',
                                            'fix': 'install 6.12.0'})

    def test_broken_local_file_is_one_line_with_the_error(self):
        error = workspace.WorkspaceError('workspace.local.toml: unknown key qt.rot')
        with mock.patch.object(workspace, 'local_settings', side_effect=error):
            lines = doctor.report('quick')
        self.assertEqual(lines[-1].name, workspace.LOCAL_FILE)
        self.assertEqual(lines[-1].fix, str(error))


class PresetsTest(unittest.TestCase):
    def test_presets_inherit_the_committed_ones_at_this_qt(self):
        data = doctor.presets(Path('D:/Qt/6.12.0/mingw_64'), Path('D:/Qt/Tools'))
        configure = {preset['name']: preset for preset in data['configurePresets']}
        self.assertEqual(configure['windows-mingw-local']['inherits'], 'windows-mingw')
        self.assertEqual(configure['windows-mingw-release-local']['inherits'], 'windows-mingw-release')
        variables = configure['windows-mingw-local']['cacheVariables']
        self.assertEqual(variables['CMAKE_PREFIX_PATH'], 'D:/Qt/6.12.0/mingw_64')
        self.assertEqual(variables['CMAKE_CXX_COMPILER'], 'D:/Qt/Tools/mingw1310_64/bin/g++.exe')
        self.assertEqual([preset['configurePreset'] for preset in data['buildPresets']],
                         ['windows-mingw-local', 'windows-mingw-release-local'])

    def test_committed_presets_have_the_bases(self):
        presets = json.loads((config.ROOT / 'host/superbuild/CMakePresets.json').read_text(encoding='utf-8'))
        names = {preset['name'] for preset in presets['configurePresets']}
        self.assertLessEqual({'windows-mingw', 'windows-mingw-release'}, names)

    def test_write_presets_writes_the_user_file(self):
        with tempfile.TemporaryDirectory() as root:
            (Path(root) / 'host/superbuild').mkdir(parents=True)
            with mock.patch.object(config, 'ROOT', Path(root)), \
                    mock.patch.object(workspace, 'resolve',
                                      side_effect=resolver(qt__root='D:/Qt/6.12.0/mingw_64', qt__tools='D:/Qt/Tools')):
                line = doctor.write_presets({})
            written = json.loads((Path(root) / doctor.USER_PRESETS).read_text(encoding='utf-8'))
        self.assertEqual(line.state, 'ok')
        self.assertEqual(written['configurePresets'][0]['name'], 'windows-mingw-local')

    def test_write_presets_without_qt_writes_nothing(self):
        with tempfile.TemporaryDirectory() as root:
            with mock.patch.object(config, 'ROOT', Path(root)), \
                    mock.patch.object(workspace, 'resolve', side_effect=resolver()):
                line = doctor.write_presets({})
            self.assertFalse((Path(root) / doctor.USER_PRESETS).exists())
        self.assertTrue(line.failed)


if __name__ == '__main__':
    unittest.main()
