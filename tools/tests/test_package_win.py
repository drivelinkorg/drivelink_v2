"""Hardware-free checks of the Windows packaging helpers (no builds, no ISCC)."""
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import package_win

MANIFEST = {'components': [
    {'name': 'Qt', 'dll_patterns': ['Qt6*.dll', 'qwindows.dll', 'qtquick2plugin.dll']},
    {'name': 'MinGW', 'dll_patterns': ['libgcc_s_seh-1.dll', 'libstdc++-6.dll']},
    {'name': 'Fonts', 'dll_patterns': []},
]}


class UnmappedTest(unittest.TestCase):
    def test_every_mapped_dll_passes(self):
        files = ['Qt6Core.dll', 'platforms/qwindows.dll', 'qml/QtQuick/qtquick2plugin.dll',
                 'libstdc++-6.dll']
        self.assertEqual(package_win.unmapped(files, MANIFEST), [])

    def test_matching_ignores_case(self):
        self.assertEqual(package_win.unmapped(['QT6CORE.DLL', 'platforms/QWindows.dll'], MANIFEST), [])
        self.assertEqual(package_win.unmapped(['Qt6Core.dll'], {'components': [
            {'dll_patterns': ['QT6*.DLL']}]}), [])

    def test_unknown_dll_is_reported_with_its_path(self):
        files = ['Qt6Core.dll', 'plugins/tls/qopensslbackend.dll', 'libwinpthread-1.dll']
        self.assertEqual(package_win.unmapped(files, MANIFEST),
                         ['libwinpthread-1.dll', 'plugins/tls/qopensslbackend.dll'])

    def test_pattern_applies_to_the_file_name_not_the_directory(self):
        self.assertEqual(package_win.unmapped(['Qt6/other.dll'], MANIFEST), ['Qt6/other.dll'])
        self.assertEqual(package_win.unmapped(['a\\b\\qwindows.dll'], MANIFEST), [])

    def test_only_dlls_count(self):
        files = ['drivelink-gui.exe', 'qtquickcontrols2.conf', 'qml/QtQuick/qmldir', 'Qt6Core.dll']
        self.assertEqual(package_win.unmapped(files, MANIFEST), [])

    def test_accepts_a_bare_component_list(self):
        self.assertEqual(package_win.unmapped(['x.dll'], MANIFEST['components']), ['x.dll'])

    def test_staged_dlls_walks_every_depth(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for name in ['a.dll', 'plugins/x/B.DLL', 'qml/q/r/c.dll', 'qml/q/qmldir', 'app.exe']:
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_bytes(b'')
            self.assertEqual(package_win.staged_dlls(root),
                             ['a.dll', 'plugins/x/B.DLL', 'qml/q/r/c.dll'])


class CleanEnvTest(unittest.TestCase):
    BASE = {'PATH': 'C:\\Qt\\Tools\\mingw1310_64\\bin;C:\\msys64\\ucrt64\\bin;C:\\Windows',
            'QT_PLUGIN_PATH': 'x', 'qt_qpa_platform': 'y', 'QML2_IMPORT_PATH': 'z',
            'QML_IMPORT_PATH': 'w', 'SystemRoot': 'D:\\Win', 'TEMP': 'C:\\tmp'}

    def test_path_is_only_the_windows_directories(self):
        env = package_win.clean_env(self.BASE)
        self.assertEqual(env['PATH'], 'D:\\Win\\System32;D:\\Win')

    def test_qt_and_qml_variables_are_dropped_case_insensitively(self):
        env = package_win.clean_env(self.BASE)
        self.assertEqual(sorted(env), ['PATH', 'SystemRoot', 'TEMP'])

    def test_default_system_root_and_input_untouched(self):
        base = {'Path': 'C:\\Qt', 'FOO': '1'}
        env = package_win.clean_env(base)
        self.assertEqual(env, {'FOO': '1', 'PATH': 'C:\\Windows\\System32;C:\\Windows'})
        self.assertEqual(base, {'Path': 'C:\\Qt', 'FOO': '1'})


class FindIsccTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        config = {'LOCALAPPDATA': str(self.root / 'local'),
                  'ProgramFiles(x86)': str(self.root / 'x86'),
                  'ProgramFiles': str(self.root / 'system'), 'PATH': ''}
        patch = mock.patch.dict(os.environ, config, clear=True)
        patch.start()
        self.addCleanup(patch.stop)

    def make(self, name):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.touch()
        return str(path)

    def test_explicit_and_environment_win_over_installed(self):
        self.make('local/Programs/Inno Setup 6/ISCC.exe')
        explicit = self.make('other/ISCC.exe')
        with mock.patch.dict(os.environ, {'DRIVELINK_ISCC': explicit}):
            self.assertEqual(package_win.find_iscc(), explicit)
            self.assertIsNone(package_win.find_iscc(self.root / 'missing.exe'))

    def test_per_user_before_system_folders(self):
        self.make('x86/Inno Setup 6/ISCC.exe')
        expected = self.make('local/Programs/Inno Setup 6/ISCC.exe')
        self.assertEqual(package_win.find_iscc(), expected)


class OutputNameTest(unittest.TestCase):
    def test_name_keeps_the_full_version(self):
        self.assertEqual(package_win.output_name('0.1.0'), 'DriveLink-0.1.0-setup.exe')
        self.assertEqual(package_win.output_name('0.1.0+g1da9074.dirty'),
                         'DriveLink-0.1.0+g1da9074.dirty-setup.exe')

    def test_name_matches_the_script_pattern(self):
        script = package_win.SCRIPT.read_text(encoding='utf-8')
        self.assertIn('OutputBaseFilename=DriveLink-{#AppVersion}-setup', script)


QT_ROOT = Path('C:/Qt/6.12.0/mingw_64')
QT_DIRS = [Path('C:/Qt/Tools') / name for name in package_win.workspace.QT_TOOL_DIRS]


def fake_qt(root=QT_ROOT, tools=Path('C:/Qt/Tools')):
    """Patch the resolver: the Qt kit at `root`, its tools at `tools`."""
    workspace = package_win.workspace
    found = {'qt.root': root, 'qt.tools': tools}

    def resolve(key, env=None, settings=None, **_kwargs):
        return workspace.Found(workspace.ITEMS[key], found.get(key), 'detected' if found.get(key) else '')
    return mock.patch.object(workspace, 'resolve', side_effect=resolve)


class QtLocationTest(unittest.TestCase):
    def run_build(self, **qt):
        calls = []

        def fake_run(argv, **kwargs):
            calls.append(([str(arg) for arg in argv], kwargs['env']))
            stdout = '13.1.0\n' if str(argv[0]).endswith('g++.exe') else ''
            return subprocess.CompletedProcess(argv, 0, stdout=stdout, stderr='')

        with tempfile.TemporaryDirectory() as folder, fake_qt(**qt), \
                mock.patch.object(package_win.workspace, 'gcc_version', return_value='13.1.0'), \
                mock.patch.object(package_win, 'run', side_effect=fake_run), \
                mock.patch.dict(os.environ, {'DRIVELINK_DEPS_CACHE': '', 'PATH': ''}, clear=False):
            package_win.build(Path(folder), 4)
        return calls

    def test_qt_at_the_preset_path_keeps_the_preset(self):
        calls = self.run_build()
        self.assertEqual(calls[0][0], ['cmake', '--preset', package_win.PRESET])
        self.assertEqual(calls[0][1]['DRIVELINK_QT_CXX'], (QT_DIRS[0] / 'g++.exe').as_posix())

    def test_qt_elsewhere_is_passed_to_the_release_configure(self):
        calls = self.run_build(root=Path('D:/Qt/6.12.0/mingw_64'), tools=Path('D:/Qt/Tools'))
        self.assertEqual(calls[0][1]['DRIVELINK_QT_CXX'], 'D:/Qt/Tools/mingw1310_64/bin/g++.exe')
        self.assertEqual(calls[0][1]['DRIVELINK_QT_ROOT'], 'D:/Qt/6.12.0/mingw_64')

    def test_a_missing_qt_is_a_missing_prerequisite_with_the_fix(self):
        with fake_qt(root=None, tools=None), self.assertRaisesRegex(package_win.Unavailable, 'DRIVELINK_QT_ROOT'):
            package_win.check_tools()


class BuildDepsCacheTest(unittest.TestCase):
    def setUp(self):
        for patcher in (fake_qt(), mock.patch.object(package_win.workspace, 'gcc_version', return_value='13.1.0')):
            patcher.start()
            self.addCleanup(patcher.stop)

    def test_build_passes_fetchcontent_base_dir_when_set(self):
        calls = []

        def fake_run(argv, **kwargs):
            calls.append(argv)
            if str(argv[0]).endswith('g++.exe'):
                return subprocess.CompletedProcess(argv, 0, stdout='13.1.0\n', stderr='')
            return subprocess.CompletedProcess(argv, 0, stdout='', stderr='')

        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder)
            with mock.patch.object(package_win, 'run', side_effect=fake_run), \
                    mock.patch.dict(os.environ, {'DRIVELINK_DEPS_CACHE': r'D:\a\_temp\drivelink-deps',
                                                 'PATH': ''}, clear=False):
                package_win.build(out, 4)
            self.assertIn('-DFETCHCONTENT_BASE_DIR=D:/a/_temp/drivelink-deps', calls[0])

            calls.clear()
            with mock.patch.object(package_win, 'run', side_effect=fake_run), \
                    mock.patch.dict(os.environ, {'DRIVELINK_DEPS_CACHE': '', 'PATH': ''}, clear=False):
                package_win.build(out, 4)
            self.assertFalse(any(str(arg).startswith('-DFETCHCONTENT_BASE_DIR=') for arg in calls[0]))


class InstallerTest(unittest.TestCase):
    def test_the_record_lies_beside_the_installer(self):
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder)
            (out / 'drivelink-app-0.3.1-windows-amd64.json').write_text('{}', encoding='utf-8')

            def iscc(argv, **kwargs):
                (out / 'DriveLink-0.3.2-setup.exe').write_bytes(b'installer')
                return subprocess.CompletedProcess(argv, 0)
            with mock.patch.object(package_win, 'find_iscc', return_value='ISCC.exe'), \
                    mock.patch.object(package_win, 'run', side_effect=iscc), \
                    mock.patch.object(package_win.version, 'commit', return_value=40 * 'a'), \
                    mock.patch('builtins.print'):
                package_win.installer(out / 'stage', out, None, '0.3.2')
            [path] = out.glob('*.json')
            self.assertEqual(path.name, 'drivelink-app-0.3.2-windows-amd64.json')
            record = json.loads(path.read_text(encoding='utf-8'))
            self.assertEqual(package_win.package_record.problems(record, out), [])
            self.assertEqual(record['files'][0]['role'], 'installer')
            self.assertEqual(record['target'], {'os': 'windows', 'arch': 'amd64'})


class FileListTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.stage = Path(folder.name)

    def test_it_names_every_file_and_itself(self):
        (self.stage / 'qml/QtQuick').mkdir(parents=True)
        (self.stage / 'qml/QtQuick/a.dll').touch()
        (self.stage / 'drivelink-gui.exe').touch()
        for _ in range(2):  # the second time the list is there already
            package_win.write_file_list(self.stage)
            self.assertEqual((self.stage / 'installed-files.txt').read_bytes(),
                             b'drivelink-gui.exe\r\ninstalled-files.txt\r\nqml\\QtQuick\\a.dll\r\n')

    def test_a_name_that_the_setup_would_misread_is_refused(self):
        (self.stage / 'f\u00fcr.txt').touch()
        with self.assertRaises(package_win.Failure):
            package_win.write_file_list(self.stage)


class SplitModeCliTest(unittest.TestCase):
    def test_no_smoke_and_no_installer_skips_smoke_and_iscc(self):
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder)
            with mock.patch.object(package_win.sys, 'platform', 'win32'), \
                    mock.patch.object(package_win, 'check_tools'), \
                    mock.patch.object(package_win.version, 'full', return_value='0.3.2'), \
                    mock.patch.object(package_win, 'build') as build_m, \
                    mock.patch.object(package_win, 'stage', return_value=out / 'stage') as stage_m, \
                    mock.patch.object(package_win, 'check_notices') as notices_m, \
                    mock.patch.object(package_win, 'smoke') as smoke_m, \
                    mock.patch.object(package_win, 'installer') as inst_m:
                code = package_win.main(['--out', str(out), '--no-smoke', '--no-installer'])
            self.assertEqual(code, 0)
            build_m.assert_called_once()
            stage_m.assert_called_once()
            notices_m.assert_called_once()
            smoke_m.assert_not_called()
            inst_m.assert_not_called()

    def test_smoke_only_and_installer_only_require_existing_stage(self):
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder).resolve()  # main() resolves --out; Windows runners' TEMP is an 8.3 short name
            with mock.patch.object(package_win.sys, 'platform', 'win32'):
                self.assertEqual(package_win.main(['--out', str(out), '--smoke-only']), 1)
                self.assertEqual(package_win.main(['--out', str(out), '--installer-only']), 1)

            (out / 'stage').mkdir()
            with mock.patch.object(package_win.sys, 'platform', 'win32'), \
                    mock.patch.object(package_win, 'smoke') as smoke_m:
                self.assertEqual(package_win.main(['--out', str(out), '--smoke-only']), 0)
            smoke_m.assert_called_once_with(out / 'stage')

            with mock.patch.object(package_win.sys, 'platform', 'win32'), \
                    mock.patch.object(package_win, 'find_iscc', return_value='C:/ISCC.exe'), \
                    mock.patch.object(package_win.version, 'full', return_value='0.3.2'), \
                    mock.patch.object(package_win, 'installer') as inst_m:
                self.assertEqual(package_win.main(['--out', str(out), '--installer-only']), 0)
            inst_m.assert_called_once_with(out / 'stage', out.resolve(), None, '0.3.2')

    def test_mutually_exclusive_split_flags_rejected(self):
        for bad in (['--smoke-only', '--installer-only'], ['--smoke-only', '--no-smoke'],
                    ['--installer-only', '--no-installer']):
            with self.subTest(bad=bad), mock.patch('sys.stderr', new=io.StringIO()):
                with self.assertRaises(SystemExit):
                    package_win.main(bad)


if __name__ == '__main__':
    unittest.main()
