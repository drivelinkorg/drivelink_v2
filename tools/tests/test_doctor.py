"""Hardware-free checks of tools/doctor.py: lines, fixes, exit codes and presets."""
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
sys.path.insert(0, str(Path(__file__).resolve().parent))
import doctor
from test_bench_port import fake_ports
from validation import config, containers, toolchains, workspace


def found(key, path, source='detected'):
    return workspace.Found(workspace.ITEMS[key], Path(path), source)


def missing(key, problem=''):
    return workspace.Found(workspace.ITEMS[key], tried=(Path('/nowhere'),), problem=problem)


def resolver(**paths):
    """A workspace.resolve stand-in: keys given (dots as __) are found, the rest missing."""
    def resolve(key, env=None, settings=None, **_kwargs):
        path = paths.get(key.replace('.', '__'))
        return found(key, path) if path else missing(key)
    return resolve


def validation_tools_by_goal():
    """{goal: the names of its lines} on a Linux PC, with fake lines for jscpd and the lint tools."""
    with mock.patch.object(doctor, 'jscpd_line', return_value=doctor.Line('jscpd', 'ok')), \
            mock.patch.object(doctor, 'lint_lines', return_value=[doctor.Line('ruff', 'ok')]), \
            mock.patch.object(doctor, 'run', return_value=mock.Mock(returncode=0, stdout='')), \
            mock.patch.object(config, 'WINDOWS', False), mock.patch.object(doctor, 'cloud_lines', return_value=[]), \
            mock.patch.object(doctor.shutil, 'which', side_effect=lambda name, **_kwargs: f'/usr/bin/{name}'):
        return {goal: [item.name for item in doctor.goal_lines(goal, {})] for goal in ('setup', 'quick', 'cloud', 'bench')}


class PythonVersionTest(unittest.TestCase):
    def test_old_python_is_named_with_the_fix(self):
        message = doctor.too_old((3, 9, 7, 'final', 0))
        self.assertIn('Python 3.9.7', message)
        self.assertIn('3.11 or newer', message)

    def test_new_enough_python_says_nothing(self):
        self.assertEqual(doctor.too_old((3, 11, 0, 'final', 0)), '')
        self.assertEqual(doctor.too_old((3, 13, 1, 'final', 0)), '')


class OnLinux(unittest.TestCase):
    def setUp(self):
        for target, value in ((config, 'WINDOWS'), (doctor.config, 'WINDOWS')):
            patch = mock.patch.object(target, value, False)
            patch.start()
            self.addCleanup(patch.stop)


class LinuxGoalsTest(OnLinux):

    def names(self, goal):
        with mock.patch.object(doctor, 'run', return_value=mock.Mock(returncode=0, stdout='')), \
                mock.patch.object(doctor.shutil, 'which', side_effect=lambda name, **_kwargs: f'/usr/bin/{name}'):
            return [line.name for line in doctor.goal_lines(goal, {})]

    def test_quick_needs_no_compiler(self):
        with mock.patch.object(doctor, 'jscpd_line', return_value=doctor.Line('jscpd', 'ok')), \
                mock.patch.object(doctor, 'lint_lines', return_value=[doctor.Line('ruff', 'ok')]):
            self.assertEqual(self.names('quick')[:3], ['Python packages', 'jscpd', 'ruff'])
            for name in ('CMake and Ninja', 'Native compilers (GCC)', 'Linux host packages (tools/setup_linux.sh)'):
                self.assertNotIn(name, self.names('quick'))
                with mock.patch.object(workspace, 'resolve', side_effect=resolver()):
                    self.assertIn(name, self.names('setup'))

    def test_fw_checks_all_embedded_profiles(self):
        with mock.patch.object(workspace, 'resolve', side_effect=resolver()):
            names = self.names('fw')
        self.assertEqual(names[:2], ['ESP-IDF v5.5.2', 'ESP-IDF Python environment'])
        self.assertIn('H723 build tools', names)
        self.assertIn('Fixture SDK and build tools', names)

    def test_missing_linux_packages_fix_is_setup_linux(self):
        with mock.patch.object(doctor, 'run', return_value=mock.Mock(returncode=1)):
            line = doctor.linux_packages_line('host')
        self.assertTrue(line.failed)
        self.assertEqual(line.fix, 'sudo sh tools/setup_linux.sh host')

    def test_missing_tool_on_path_is_named(self):
        with mock.patch.object(doctor.shutil, 'which', side_effect=lambda name: None if name == 'ninja' else name):
            [line] = doctor.path_tools_lines(('cmake', 'ninja'), 'CMake and Ninja', 'fix it')
        self.assertEqual((line.state, line.detail, line.fix), ('missing', 'not on PATH: ninja', 'fix it'))


class GuideGoalTest(OnLinux):
    def lines(self, goal='guide', chromium=None, node='v22.24.0'):
        with mock.patch.object(doctor, 'run', return_value=mock.Mock(returncode=0, stdout=node + '\n')), \
                mock.patch.object(doctor.shutil, 'which', side_effect=lambda name, **_kwargs: f'/usr/bin/{name}'), \
                mock.patch.object(toolchains, 'guide_chromium', return_value=chromium):
            return {line.name: line for line in doctor.goal_lines(goal, {})}

    def test_missing_chromium_fails_the_guide_goal_with_the_setup_fix(self):
        line = self.lines()['Guide Chromium (Playwright, renders Mermaid)']
        self.assertEqual(line.state, 'missing')
        self.assertEqual(line.fix, toolchains.guide_chromium_fix())
        self.assertIn('python tools/dev.py guide setup', line.fix)
        self.assertIn('sudo sh tools/setup_linux.sh guide', line.fix)
        with mock.patch.object(config, 'WINDOWS', True):
            self.assertEqual(toolchains.guide_chromium_fix(), 'python tools/dev.py guide setup')

    def test_guide_goal_checks_node_yaml_packages_modules_and_chromium(self):
        lines = self.lines(chromium=Path('/cache/chrome'))
        self.assertEqual(lines['Guide Chromium (Playwright, renders Mermaid)'].state, 'ok')
        self.assertEqual(lines['Node.js 22 (node, npm, npx)'].state, 'ok')
        self.assertIn('PyYAML', lines)
        self.assertIn('Linux guide packages (tools/setup_linux.sh)', lines)
        self.assertIn('Guide npm dependencies', lines)
        self.assertNotIn('Python packages', lines)  # pytest and pyserial are not the guide's

    def test_another_node_major_is_wrong(self):
        line = self.lines(node='v20.11.0')['Node.js 22 (node, npm, npx)']
        self.assertEqual((line.state, line.detail), ('wrong', 'node reports v20.11.0'))

    def test_node_must_be_new_enough_for_astro(self):
        for version, state in (('v22.23.3', 'wrong'), ('v22.9.10', 'wrong'), ('v22.23.4', 'ok'),
                               ('v22.100.0', 'ok'), ('v24.1.0', 'wrong'), ('nonsense', 'wrong')):
            with self.subTest(version=version):
                line = self.lines(node=version)['Node.js 22 (node, npm, npx)']
                self.assertEqual(line.state, state)
        self.assertIn('22.23.4 or a later 22.x', line.fix)

    def test_node_minimum_matches_the_guides_engines(self):
        package = json.loads((config.ROOT / 'guide/package.json').read_text(encoding='utf-8'))
        self.assertEqual(package['engines']['node'], '^' + '.'.join(map(str, doctor.GUIDE_NODE)))

    def test_all_only_informs_about_the_guide(self):
        line = self.lines('all')['Guide Chromium (Playwright, renders Mermaid)']
        self.assertEqual(line.state, 'info')
        self.assertFalse(line.failed)
        self.assertIn('guide', doctor.GOALS)


class JscpdLineTest(unittest.TestCase):
    def line(self, version, path='/usr/local/bin/jscpd'):
        resolve = resolver(dup__jscpd=path) if path else resolver()
        with mock.patch.object(workspace, 'resolve', side_effect=resolve), \
                mock.patch.object(workspace, 'jscpd_version', return_value=version):
            return doctor.jscpd_line({})

    def test_missing_names_the_install(self):
        line = self.line(None, path=None)
        self.assertEqual(line.state, 'missing')
        self.assertIn('tools/setup_linux.sh dup', line.fix)
        self.assertIn(f'jscpd=={workspace.JSCPD_VERSION}', line.fix)

    def test_wrong_version_is_wrong_with_the_fix(self):
        line = self.line('5.3.0')
        self.assertEqual(line.state, 'wrong')
        self.assertIn('reports 5.3.0', line.detail)
        self.assertIn('DRIVELINK_JSCPD', line.fix)
        self.assertEqual(self.line(None).state, 'wrong')

    def test_the_pinned_version_is_ok(self):
        line = self.line(workspace.JSCPD_VERSION)
        self.assertEqual((line.state, line.detail), ('ok', '/usr/local/bin/jscpd (detected)'))

    def test_the_goals_that_run_validation_check_it(self):
        goals = validation_tools_by_goal()
        for goal in ('setup', 'quick', 'cloud'):
            self.assertIn('jscpd', goals[goal])
        self.assertNotIn('jscpd', goals['bench'])

    def test_the_pin_matches_requirements_and_setup_linux(self):
        root = Path(__file__).resolve().parents[2]
        requirements = (root / 'tools/requirements-dev.txt').read_text(encoding='utf-8')
        setup = (root / 'tools/setup_linux.sh').read_text(encoding='utf-8')
        self.assertIn(f'jscpd=={workspace.JSCPD_VERSION}\n', requirements)
        self.assertIn(f'jscpd_version="{workspace.JSCPD_VERSION}"', setup)



class LintLinesTest(unittest.TestCase):
    """lint_lines: each lint tool at its pin in tools/requirements-lint.txt."""

    def lines(self, version, **paths):
        paths = paths or {f'lint__{name}': f'/usr/local/bin/{name}' for name in ('ruff', 'shellcheck', 'actionlint',
                                                                                  'zizmor')}
        with mock.patch.object(workspace, 'resolve', side_effect=resolver(**paths)), \
                mock.patch.object(workspace, 'program_version', side_effect=version):
            return {line.name.split()[0]: line for line in doctor.lint_lines({})}

    def test_the_pinned_versions_are_ok(self):
        pins = {key.partition('.')[2]: pin for key, pin in workspace.lint_versions().items()}
        lines = self.lines(lambda path: pins[Path(path).name])
        self.assertEqual({name: line.state for name, line in lines.items()}, dict.fromkeys(pins, 'ok'))
        self.assertIn(pins['ruff'], lines['ruff'].detail)

    def test_missing_or_another_version_gives_the_install_command(self):
        lines = self.lines(lambda path: '0.0.1', lint__ruff='/usr/bin/ruff')
        self.assertEqual({name: line.state for name, line in lines.items()},
                         {'ruff': 'wrong', 'shellcheck': 'missing', 'actionlint': 'missing', 'zizmor': 'missing'})
        self.assertIn('/usr/bin/ruff reports 0.0.1, not ', lines['ruff'].detail)
        for line in lines.values():
            self.assertIn('pip install -r tools/requirements-lint.txt', line.fix)
            self.assertIn('tools/setup_linux.sh lint', line.fix)

    def test_setup_linux_installs_the_pins_of_the_one_file(self):
        root = Path(__file__).resolve().parents[2]
        setup = (root / 'tools/setup_linux.sh').read_text(encoding='utf-8')
        self.assertIn('lint_file=$(dirname "$0")/requirements-lint.txt', setup)
        # It takes a package's name less `-py` as the program, and the file's `name==version` lines as they stand.
        for key, package in workspace.LINT_PACKAGES.items():
            self.assertEqual(package.removesuffix('-py'), key.partition('.')[2])
            self.assertRegex((root / workspace.LINT_REQUIREMENTS).read_text(encoding='utf-8'),
                             rf'(?m)^{package}==[0-9.]+$')

    def test_the_goals_that_run_validation_check_them(self):
        goals = validation_tools_by_goal()
        self.assertEqual([goal for goal, names in goals.items() if 'ruff' in names], ['setup', 'quick', 'cloud'])



class CloudTest(unittest.TestCase):
    """--for cloud: Docker, CI's images and GitHub, without starting or pulling anything."""

    def lines(self, tools=('docker', 'dockerd'), running=True, cloud=True, images=()):
        def docker(*args):
            return mock.Mock(returncode=0 if args[-1] in images else 1)
        with mock.patch.object(doctor.shutil, 'which', side_effect=lambda name: name if name in tools else None), \
                mock.patch.object(toolchains, 'docker_running', return_value=running), \
                mock.patch.object(toolchains, 'start_docker', side_effect=AssertionError), \
                mock.patch.object(config, 'CLOUD', cloud), \
                mock.patch.object(containers, 'docker', side_effect=docker):
            return doctor.docker_lines()

    def test_a_stopped_daemon_is_fine_only_in_a_cloud_session(self):
        self.assertEqual([line.state for line in self.lines(running=False)], ['ok'])
        self.assertEqual([line.state for line in self.lines(running=False, cloud=False)], ['missing'])

    def test_no_docker_names_the_checks_left_to_ci(self):
        line, = self.lines(tools=())
        self.assertEqual(line.state, 'missing')
        self.assertIn('fw-h723', line.fix)

    def test_the_images_on_this_machine_are_named(self):
        self.assertIn('none on this machine', self.lines()[1].detail)
        self.assertIn('image-arm on this machine', self.lines(images=(containers.refs('image-arm')[1],))[1].detail)

    def test_github(self):
        with mock.patch.object(doctor.github_rest.GitHub, 'get'):
            self.assertEqual(doctor.github_line().state, 'ok')
        with mock.patch.object(doctor.github_rest.GitHub, 'get',
                               side_effect=doctor.github_rest.Unavailable('no login')):
            self.assertEqual((doctor.github_line().state, doctor.github_line().detail), ('missing', 'no login'))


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
        self.assertEqual(lines[-1].name, "Workspace configuration")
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
        self.assertEqual(variables['CMAKE_MAKE_PROGRAM'], 'D:/Qt/Tools/Ninja/ninja.exe')
        self.assertIn('D:/Qt/Tools/Ninja', configure['windows-mingw-local']['environment']['PATH'])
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


BENCH = """
[bench]
name = "desk-test"

[boards.main]
kind = "esp32s3"
device_id = "02444c010203"
protocol = { usb_serial = "5A7B000001", role = "main" }

[boards.main.harness]
unconnected = []

[boards.main.equipment]
tags = ["bare"]
driver_supply = false
motor = false
"""


class SymlinkTest(unittest.TestCase):
    """A clone made with core.symlinks=false has AGENTS.md files as plain text."""

    def clone(self, symlinks):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        source = Path(temporary.name) / 'source'
        source.mkdir()
        git = ['git', '-c', 'user.name=t', '-c', 'user.email=t@example.invalid', '-c', 'init.defaultBranch=main']
        subprocess.run([*git, 'init', '-q', source], check=True)
        (source / 'CLAUDE.md').write_text('rules\n')
        (source / 'sub').mkdir()
        (source / 'sub/CLAUDE.md').write_text('sub rules\n')
        os.symlink('CLAUDE.md', source / 'AGENTS.md')
        os.symlink('CLAUDE.md', source / 'sub/AGENTS.md')
        subprocess.run([*git, '-C', source, 'add', '-A'], check=True)
        subprocess.run([*git, '-C', source, 'commit', '-q', '-m', 'x'], check=True)
        clone = Path(temporary.name) / 'clone'
        subprocess.run(['git', '-c', f'core.symlinks={str(symlinks).lower()}', 'clone', '-q', source, clone],
                       check=True)
        return clone

    @unittest.skipUnless(hasattr(os, 'symlink') and os.name != 'nt', 'needs symlinks')
    def test_a_clone_without_symlinks_is_flagged_with_the_fix(self):
        line = doctor.symlinks_line(self.clone(symlinks=False))
        self.assertEqual(line.state, 'wrong')
        self.assertEqual(line.detail, '2 of 2 are plain files')
        self.assertIn('git config core.symlinks true', line.fix)
        self.assertIn('git checkout -- AGENTS.md sub/AGENTS.md', line.fix)

    @unittest.skipUnless(hasattr(os, 'symlink') and os.name != 'nt', 'needs symlinks')
    def test_a_clone_with_symlinks_passes(self):
        line = doctor.symlinks_line(self.clone(symlinks=True))
        self.assertEqual((line.state, line.detail), ('ok', '2 symlinks'))

    def test_windows_fix_starts_with_developer_mode(self):
        with mock.patch.object(doctor, 'tracked_symlinks', return_value=['AGENTS.md']), \
                mock.patch.object(config, 'WINDOWS', True), \
                tempfile.TemporaryDirectory() as root:
            (Path(root) / 'AGENTS.md').write_text('x')
            line = doctor.symlinks_line(Path(root))
        self.assertTrue(line.fix.startswith('turn on Developer Mode'))


class VscodeLineTest(unittest.TestCase):
    @staticmethod
    def line(version, code='/usr/bin/code'):
        done = None if version is None else mock.Mock(returncode=0, stdout=f'{version}\n5333c1dd\nx64\n')
        with mock.patch.object(doctor.shutil, 'which', return_value=code), mock.patch.object(doctor, 'run', return_value=done):
            return doctor.vscode_line()

    def test_it_compares_the_version_with_the_extensions_engine_and_never_fails(self):
        for version, state, detail in (('1.151.0', 'ok', '1.151.0; setup: '), ('1.160.2', 'ok', '1.160.2; '),
                                       ('1.99.3', 'info', '1.99.3 is too old, the panel needs 1.151.0 or later'),
                                       ('Usage: code', 'info', 'no version from'), (None, 'info', 'no version from')):
            with self.subTest(version):
                line = self.line(version)
                self.assertEqual((line.state, line.failed), (state, False))
                self.assertIn(detail, line.detail)
        self.assertEqual(self.line('1.151.0', code=None).state, 'info')
        readme = self.line(None).detail.partition('setup: ')[2]
        self.assertTrue((config.ROOT / readme).is_file())

    def test_the_bench_goal_shows_it(self):
        self.assertIn('VS Code (hardware tests in its Testing panel)', validation_tools_by_goal()['bench'])


class BenchGoalTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.path = Path(temporary.name) / 'bench.local.toml'
        environ = mock.patch.dict(os.environ)
        environ.start()
        self.addCleanup(environ.stop)
        os.environ.pop('DRIVELINK_BENCH_LOCK', None)
        module = doctor.bench_module().lock
        patch = mock.patch.object(module, '_primary_worktree_root', return_value=self.path.parent)
        patch.start()
        self.addCleanup(patch.stop)

    def lines(self, ports=(), strict=True):
        with fake_ports(*ports):
            return {line.name: line for line in doctor.bench_lines(self.path, strict=strict)}

    def test_no_inventory_fails_the_bench_goal_but_only_informs_all(self):
        self.assertEqual(self.lines()['bench.local.toml'].state, 'missing')
        self.assertEqual(self.lines(strict=False)['bench.local.toml'].state, 'info')

    def test_connected_board_resolves(self):
        self.path.write_text(BENCH)
        lines = self.lines([('COM9', '5A7B000001')])
        self.assertEqual(lines['bench.local.toml'].state, 'ok')
        self.assertEqual((lines['Bench port: board main protocol'].state,
                          lines['Bench port: board main protocol'].detail), ('ok', 'COM9'))
        self.assertEqual(lines['Bench lock path'].state, 'ok')

    def test_unplugged_board_is_missing(self):
        self.path.write_text(BENCH)
        self.assertEqual(self.lines([('COM4', 'OTHER')])['Bench port: board main protocol'].state, 'missing')
        self.assertEqual(self.lines([('COM4', 'OTHER')], strict=False)['Bench port: board main protocol'].state,
                         'info')

    def test_broken_inventory_is_wrong_with_the_reason(self):
        self.path.write_text(BENCH.replace('device_id = "02444c010203"', 'device_id = "nope"'))
        line = self.lines()['bench.local.toml']
        self.assertEqual(line.state, 'wrong')
        self.assertIn('device_id', line.fix)

    def test_install_fix_uses_ubuntu_packages_outside_a_virtual_env(self):
        with mock.patch.object(doctor.config, 'WINDOWS', False), \
                mock.patch.object(doctor.sys, 'prefix', doctor.sys.base_prefix):
            self.assertEqual(doctor.install_fix(['pytest', 'pyserial']),
                             'sudo apt-get install python3-pytest python3-serial')
        with mock.patch.object(doctor.config, 'WINDOWS', True):
            self.assertIn('-m pip install PyYAML', doctor.install_fix(['PyYAML']))

    def test_a_hung_tool_reads_as_not_there(self):
        with mock.patch.object(doctor.subprocess, 'run',
                               side_effect=doctor.subprocess.TimeoutExpired('wsl.exe', 1)):
            self.assertIsNone(doctor.run(['wsl.exe']))

    def test_without_pyserial_usb_serial_ports_fail_the_bench_goal(self):
        self.path.write_text(BENCH)
        with mock.patch.object(doctor, 'importable', return_value=False):
            self.assertEqual(self.lines()['Bench ports'].state, 'missing')
            with mock.patch.object(doctor.config, 'WINDOWS', True):
                self.assertIn('pip install pyserial', self.lines()['Bench ports'].fix)
            self.assertEqual(self.lines(strict=False)['Bench ports'].state, 'info')

    def test_one_usb_serial_on_two_ports_is_wrong_even_for_all(self):
        self.path.write_text(BENCH)
        line = self.lines([('COM9', '5A7B000001'), ('COM10', '5A7B000001')], strict=False)
        self.assertEqual(line['Bench port: board main protocol'].state, 'wrong')

    def test_every_board_is_checked_and_an_h723_only_bench_is_fine(self):
        from test_bench_port import H723_ONLY
        self.path.write_text(H723_ONLY)
        lines = self.lines([('COM10', '0123456789ABCDEF01234567')], strict=False)
        self.assertEqual(lines['bench.local.toml'].state, 'ok')
        self.assertEqual(lines['Bench port: board h723 protocol'].detail, 'COM10')

    def test_the_lock_path_is_checked_without_an_inventory(self):
        os.environ['DRIVELINK_BENCH_LOCK'] = 'relative/bench.lock'
        self.assertEqual(self.lines()['Bench lock path'].state, 'wrong')

    def test_lock_path_must_be_absolute_and_writable(self):
        self.path.write_text(BENCH)
        os.environ['DRIVELINK_BENCH_LOCK'] = 'relative/bench.lock'
        self.assertEqual(self.lines([('COM9', '5A7B000001')])['Bench lock path'].state, 'wrong')
        os.environ['DRIVELINK_BENCH_LOCK'] = str(self.path.parent / 'new' / 'bench.lock')
        self.assertEqual(self.lines([('COM9', '5A7B000001')])['Bench lock path'].state, 'ok')


class JtagSettingTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)

    def test_unset_setting_only_informs(self):
        line = doctor.jtag_gdb_line(self.root)
        self.assertEqual(line.state, 'info')
        self.assertIn('--write-jtag', line.fix)

    def test_valid_missing_and_corrupt_setting_states(self):
        gdb = self.root / 'xtensa-esp32s3-elf-gdb.exe'
        gdb.write_text('', encoding='utf-8')
        settings = self.root / doctor.VSCODE_SETTINGS
        settings.parent.mkdir(parents=True)
        settings.write_text(f'// comment\n{{"{doctor.JTAG_GDB_SETTING}": "{gdb.as_posix()}"}}\n', encoding='utf-8')
        self.assertEqual(doctor.jtag_gdb_line(self.root).state, 'ok')

        gdb.unlink()
        self.assertEqual(doctor.jtag_gdb_line(self.root).state, 'wrong')

        settings.write_text('{not json', encoding='utf-8')
        self.assertEqual(doctor.jtag_gdb_line(self.root).state, 'wrong')

    def test_write_jtag_setting_creates_preserves_and_guards(self):
        gdb = (self.root / 'bin/xtensa-esp32s3-elf-gdb').as_posix()
        settings = self.root / doctor.VSCODE_SETTINGS
        settings.parent.mkdir(parents=True)
        settings.write_text('{"editor.tabSize": 2}\n', encoding='utf-8')
        with mock.patch.object(doctor.jtag, 'gdb_path', return_value=gdb):
            line = doctor.write_jtag_setting(self.root)
        self.assertEqual(line.state, 'ok')
        written = json.loads(settings.read_text(encoding='utf-8'))
        self.assertEqual(written, {'editor.tabSize': 2, doctor.JTAG_GDB_SETTING: gdb})

        commented = '// mine\n{\n  // tabs\n  "editor.tabSize": 2\n}\n'
        settings.write_text(commented, encoding='utf-8')
        with mock.patch.object(doctor.jtag, 'gdb_path', return_value=gdb):
            line = doctor.write_jtag_setting(self.root)
        self.assertEqual(line.state, 'wrong')
        self.assertIn(f'"{doctor.JTAG_GDB_SETTING}": "{gdb}"', line.fix)
        self.assertEqual(settings.read_text(encoding='utf-8'), commented)

        settings.write_text('{bad', encoding='utf-8')
        with mock.patch.object(doctor.jtag, 'gdb_path', return_value=gdb):
            self.assertEqual(doctor.write_jtag_setting(self.root).state, 'wrong')
        self.assertEqual(settings.read_text(encoding='utf-8'), '{bad')

        with mock.patch.object(doctor.jtag, 'gdb_path', side_effect=doctor.config.Unavailable('no idf')):
            self.assertEqual(doctor.write_jtag_setting(self.root).state, 'missing')


class DebugSettingsTest(unittest.TestCase):
    """--write-debug and the lines of --for debug."""

    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.settings = self.root / doctor.VSCODE_SETTINGS
        self.settings.parent.mkdir(parents=True)
        self.settings.write_text('{"editor.tabSize": 2, "drivelink.jtagGdb": "x"}\n', encoding='utf-8')
        self.gdbs = {'drivelink.hostGdb': self.root / 'Tools/mingw1310_64/bin/gdb.exe',
                     'drivelink.nativeGdb': self.root / 'ucrt64/bin/gdb.exe'}
        for gdb in self.gdbs.values():
            gdb.parent.mkdir(parents=True)
            gdb.touch()

    def write(self, *, windows=True, **paths):
        paths = paths or {'qt__tools': self.root / 'Tools', 'msys2__ucrt_bin': self.root / 'ucrt64/bin'}
        with mock.patch.object(config, 'WINDOWS', windows), \
                mock.patch.object(workspace, 'resolve', side_effect=resolver(**paths)):
            return doctor.write_debug_settings({}, self.root)

    def states(self, windows=True):
        with mock.patch.object(config, 'WINDOWS', windows):
            return [line.state for line in doctor.debug_gdb_lines(self.root)]

    def written(self):
        return doctor.read_vscode_settings(self.settings)

    def test_windows_writes_both_and_keeps_the_other_settings(self):
        self.assertEqual(self.states(), ['info', 'info'])
        self.assertEqual([line.state for line in self.write()], ['ok', 'ok'])
        self.assertEqual(self.written(), {'editor.tabSize': 2, 'drivelink.jtagGdb': 'x',
                                          **{key: gdb.as_posix() for key, gdb in self.gdbs.items()},
                                          'drivelink.hostBin': str(self.gdbs['drivelink.hostGdb'].parent),
                                          'drivelink.nativeBin': str(self.gdbs['drivelink.nativeGdb'].parent)})
        self.assertEqual(self.states(), ['ok', 'ok'])

    def test_a_file_with_comments_is_left_alone_and_the_lines_to_add_make_it_right(self):
        before = '// mine\n{\n  // tabs\n  "editor.tabSize": 2\n}\n'
        self.settings.write_text(before, encoding='utf-8')
        lines = self.write()
        self.assertEqual([line.state for line in lines], ['wrong', 'wrong'])
        self.assertEqual(self.settings.read_text(encoding='utf-8'), before)
        added = ', '.join(line.fix.partition(': ')[2] for line in lines)
        after = before.replace('  "editor', f'  {added},\n  "editor')
        self.settings.write_text(after, encoding='utf-8')
        self.assertEqual(self.states(), ['ok', 'ok'])
        self.assertEqual([line.state for line in self.write()], ['ok', 'ok'])  # nothing left to write
        self.assertEqual(self.settings.read_text(encoding='utf-8'), after)

    def test_a_gdb_without_its_folder_is_wrong(self):
        self.write()
        data = self.written()
        del data['drivelink.hostBin']
        data['drivelink.nativeBin'] = str(self.root)
        self.settings.write_text(json.dumps(data), encoding='utf-8')
        self.assertEqual(self.states(), ['wrong', 'wrong'])

    def test_a_missing_gdb_is_reported_with_its_fix_and_the_other_one_written(self):
        self.gdbs['drivelink.nativeGdb'].unlink()
        host, native = self.write()
        self.assertEqual((host.state, native.state), ('ok', 'missing'))
        self.assertIn('pacman -S mingw-w64-ucrt-x86_64-gdb', native.fix)
        self.assertNotIn('drivelink.nativeGdb', self.written())

    def test_a_missing_toolchain_is_reported_with_its_fix(self):
        host, native = self.write(qt__tools=self.root / 'Tools')
        self.assertEqual((host.state, native.state, native.name), ('ok', 'missing', 'VS Code native test GDB'))
        self.assertIn('install MSYS2', native.fix)

    def test_a_broken_settings_file_is_left_alone(self):
        self.settings.write_text('{bad', encoding='utf-8')
        self.assertEqual([line.state for line in self.write()], ['wrong', 'wrong'])
        self.assertEqual(self.settings.read_text(encoding='utf-8'), '{bad')

    def test_linux_takes_gdb_from_path_and_writes_nothing(self):
        before = self.settings.read_text(encoding='utf-8')
        for gdb, written, reported in (('/usr/bin/gdb', 'ok', 'ok'), (None, 'missing', 'info')):
            with self.subTest(gdb=gdb), mock.patch.object(doctor.shutil, 'which', return_value=gdb):
                [line] = self.write(windows=False)
                self.assertEqual(line.state, written)
                self.assertIn('Linux needs no setting', line.detail)
                self.assertEqual(self.states(windows=False), [reported])
        self.assertEqual(self.settings.read_text(encoding='utf-8'), before)

    def test_the_debug_goal_has_the_lines(self):
        with mock.patch.object(doctor, 'debug_gdb_lines', return_value=[doctor.Line('GDB lines', 'ok')]), \
                mock.patch.object(doctor, 's3_environment_line', return_value=doctor.Line('IDF', 'ok')), \
                mock.patch.object(doctor, 'idf_tools_line', return_value=doctor.Line('tools', 'ok')):
            self.assertIn('GDB lines', [line.name for line in doctor.goal_lines('debug', {})])

    def test_the_option_writes_and_reports(self):
        with mock.patch.object(doctor, 'report', return_value=[]), mock.patch.object(workspace, 'local_settings', return_value={}), \
                mock.patch.object(doctor, 'write_debug_settings', return_value=[doctor.Line('GDB', 'missing')]) as write:
            out = io.StringIO()
            self.assertEqual(doctor.main(['--write-debug'], out=out), 2)
        write.assert_called_once_with({})
        self.assertIn('GDB', out.getvalue())


if __name__ == '__main__':
    unittest.main()
