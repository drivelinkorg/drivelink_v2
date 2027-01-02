"""Step planners for every validation check."""
import dataclasses
import json
import os
from pathlib import Path
import subprocess
import sys

import faults
import s3_images

from . import config, toolchains, workspace

# The S3 aux target's three images, each in its own build directory under
# aux_controller/targets/esp32s3/build/.
AUX_S3_SPI = ['-B', 'build/spi', '-D', 'SDKCONFIG=build/spi/sdkconfig', '-D', 'SDKCONFIG_DEFAULTS=sdkconfig.defaults']
AUX_S3_I2C = ['-B', 'build/i2c', '-D', 'SDKCONFIG=build/i2c/sdkconfig',
              '-D', 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.board_i2c']
AUX_S3_I2C_100KHZ = ['-B', 'build/i2c_100khz', '-D', 'SDKCONFIG=build/i2c_100khz/sdkconfig',
                     '-D', 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.board_i2c;sdkconfig.i2c_100khz']

VSCODE_EXTENSION = '.vscode/extensions/drivelink-tests'
VSCODE_SETUP = f'npm --prefix {VSCODE_EXTENSION} ci'

ROS_PHASES = [
    ('superbuild (agent, vdev, cli)', 'superbuild', 'build'),
    ('colcon build', 'build', 'build'),
    ('colcon test', 'test', 'test'),
]


def idf_build(cwd, *options):
    def plan(jobs):
        env = toolchains.idf_env()
        idf_py = str(Path(env['IDF_PATH']) / 'tools' / 'idf.py')
        # idf.py has no job option for Ninja; the scheduler limits concurrent builds.
        return [config.Step('idf.py build', ['python', idf_py, *options, 'build'],
                            cwd=config.ROOT / cwd, env=env, warning_free=True, kind='build')]
    return plan


def fw_image_options(image):
    """idf.py options that build one ESP32-S3 image in its own directory.

    generic is the plain `build/` with the repo's `sdkconfig`, as before; the
    XiP images build in `build_<image>/` with their fragment.
    """
    if image == 'generic':
        return ()
    build = s3_images.build_dir(image).name
    return ('-B', build, '-D', f'SDKCONFIG={build}/sdkconfig', '-D', f'SDKCONFIG_DEFAULTS={s3_images.defaults(image)}')


def fw_image_check(image, env=None):
    """Verify that the image's settings reached its generated sdkconfig.h."""
    build = s3_images.build_dir(image, config.FW_S3)
    header = (build / 'config/sdkconfig.h').as_posix()
    return config.Step(f'{image} image settings', [config.python(), 'tools/s3_images.py', 'check', image, header],
                       env=env)


def build_folder_check(binary, env=None):
    """Verify that an ESP32-S3 app image doesn't hold the path of its build folder (issue 429)."""
    return config.Step(f'{Path(binary).stem} build folder', [config.python(), 'tools/s3_images.py', 'paths', binary],
                       env=env)


def s3_app(image):
    return (s3_images.build_dir(image, config.FW_S3) / 'drivelink_v2.bin').as_posix()


def fresh_step(image):
    """Delete an XiP image's build_<image>/sdkconfig (none for generic)."""
    if image == 'generic':
        return []
    return [config.Step(f'{image} fresh sdkconfig', [config.python(), 'tools/s3_images.py', 'fresh', image],
                        kind='build')]


def plan_fw_image(image):
    """Build one ESP32-S3 image at zero warnings, then check its settings and its paths.

    An XiP image's sdkconfig is rebuilt from its defaults every time, so a
    changed fragment is never hidden by the settings of an earlier build.
    """
    def plan(jobs):
        build = idf_build(config.FW_S3, *fw_image_options(image))(jobs)
        return [*fresh_step(image), *build, fw_image_check(image), build_folder_check(s3_app(image))]
    return plan


def fw_version_matches(image='generic'):
    """True when the image's S3 build already configured this checkout's exact version."""
    if config.CI:
        return False
    build = s3_images.build_dir(image, config.ROOT / config.FW_S3)
    desc = build / 'project_description.json'
    if not desc.is_file():
        return False
    try:
        built = json.loads(desc.read_text(encoding='utf-8')).get('project_version')
    except (OSError, ValueError):
        return False
    sys.path.insert(0, str(config.ROOT / 'tools'))
    import version
    return built == version.full()


def plan_fw_package(jobs):
    """Build and package every ESP32-S3 image (generic, r8-xip, r2-xip), one after another.

    Each image reconfigures when its cached version differs (or in CI), builds
    at zero warnings, has its settings and paths checked, then is packaged.
    """
    steps = []
    for image in s3_images.IMAGES:
        options = () if fw_version_matches(image) else ('reconfigure',)
        build = [dataclasses.replace(step, title=f'{image} {step.title}')
                 for step in idf_build(config.FW_S3, *fw_image_options(image), *options)(jobs)]
        env = build[0].env
        steps += [*fresh_step(image), *build, fw_image_check(image, env), build_folder_check(s3_app(image), env),
                  config.Step(f'{image} package', ['python', 'tools/package_fw.py', '--image', image],
                              env=env, kind='build')]
    return steps


def plan_fw_bench(jobs):
    """Build the generic bench image as tools/bench_fw.py does, at zero warnings, then run its check of the
    settings and the one of the paths."""
    sys.path.insert(0, str(config.ROOT / 'tools'))
    import bench_fw
    return [*idf_build(config.FW_S3, *bench_fw.idf_options('bench', 'generic'))(jobs),
            config.Step('bench image settings', [config.python(), 'tools/bench_fw.py', '_check-config', 'bench', 'generic']),
            build_folder_check(f'{config.FW_S3}/{bench_fw.build_dir("bench", "generic")}/drivelink_v2.bin')]


def unit_test_env():
    """Hardware-free tests use their own inventory and temporary Git repos."""
    env = dict(os.environ, DRIVELINK_WORKSPACE_CONFIG=str(config.ROOT / workspace.TEMPLATE))
    # Git launchers can inject indexed options with empty values. Windows
    # drops those values when Python tests restore os.environ after mocking it.
    for key in tuple(env):
        if key == 'GIT_CONFIG_COUNT' or key.startswith(('GIT_CONFIG_KEY_', 'GIT_CONFIG_VALUE_')):
            env.pop(key)
    for key in ('bench.inventory', 'bench.lock', 'bench.h723_lock', 'bench.fixture_lock'):
        env.pop(workspace.ITEMS[key].variable, None)
    return env


def plan_hil_unit(_jobs):
    py = config.python()
    env = unit_test_env()
    return [
        config.Step('bench library unit tests', [py, '-m', 'unittest', 'discover', '-s', 'bench/tests', '-t', '.'],
                    config.ROOT / 'host/test', env=env),
        config.Step('HIL harness unit tests',
                    [py, '-m', 'pytest', '-c', 'host/test/hil/pytest.ini', 'host/test/hil/tests'], env=env),
        config.Step('HIL runner tests', [py, '-m', 'unittest', 'discover', '-s', 'tools/tests/hil'], env=env),
        # tools/tests/test_bench_fw.py, test_h723_ota.py and test_wsl_serial.py run in the tools check.
    ]


def plan_dup(_jobs):
    """The duplication tests, then the gate, with the pinned jscpd (tools/dup/README.md)."""
    try:
        program = workspace.require('dup.jscpd')
    except workspace.WorkspaceError as error:
        raise config.Unavailable(str(error)) from None
    version = workspace.jscpd_version(program)
    if version != workspace.JSCPD_VERSION:
        raise config.Unavailable(f'{program} reports {version or "no version"}, not jscpd {workspace.JSCPD_VERSION}; '
                                 f'{workspace.ITEMS["dup.jscpd"].install}')
    py = config.python()
    env = dict(unit_test_env(), **{workspace.ITEMS['dup.jscpd'].variable: str(program)})
    return [
        config.Step('duplication tool tests', [py, '-m', 'unittest', 'discover', '-s', 'tools/tests/dup'], env=env),
        config.Step('duplication gate', [py, 'tools/dup.py', 'gate', '--jscpd', str(program)]),
    ]


def plan_lint(_jobs):
    """ruff, shellcheck, actionlint and zizmor at their pins, and the rule on suppressions (tools/lint.py)."""
    env = dict(os.environ)
    for key in workspace.LINT_PACKAGES:
        env[workspace.ITEMS[key].variable] = str(workspace.lint_program(key))
    return [config.Step('lint', [config.python(), 'tools/lint.py'], env=env)]


def codeql_steps(*arguments):
    """tools/codeql.py run, in WSL on Windows, where git can't list the files of a Windows worktree."""
    tool, languages = 'tools/codeql.py', [word for word in arguments if not word.startswith('-')]
    if config.WINDOWS:
        wsl, env = toolchains.wsl_command()
        inside = [*wsl, '--cd', str(config.ROOT), '--exec', 'python3', tool]
        files = 'build/codeql/files.txt'
        steps = [config.Step('list the files', [config.python(), tool, 'list', files])]
        arguments = (*arguments, f'--files={files}')
    else:
        inside, env, steps = [config.python(), tool], dict(os.environ), []
    check = subprocess.run([*inside, 'check', *languages], cwd=config.ROOT, env=env, capture_output=True, text=True,
                           encoding='utf-8', errors='replace')
    if check.returncode:
        raise config.Unavailable(('in WSL: ' if config.WINDOWS else '') + (check.stderr or check.stdout).strip())
    return [*steps, config.Step('CodeQL', [*inside, 'run', *arguments], env=env)]


def plan_codeql(_jobs):
    """CodeQL's security rules on what blocks a pull request."""
    return codeql_steps('python', 'javascript', 'actions')


def plan_codeql_cpp(_jobs):
    """The same on the C++. A public log only gets the number of findings (static_analysis/D-52)."""
    return codeql_steps('cpp', '--sarif=build/codeql/sarif', *(['--count-only'] if config.CI else []))


def plan_clang_tidy(jobs):
    """The rules of .clang-tidy on the C++ of the firmware and the shared libraries (tools/tidy.py). It
    configures the native and the STM32 builds, so it needs both compilers; it downloads clang-tidy itself."""
    toolchains.native_env()
    toolchains.arm_toolchain_env()
    return [config.Step('clang-tidy', [config.python(), 'tools/tidy.py', '--jobs', jobs], kind='build')]


def plan_clang_tidy_area(area, profile):
    """The same rules on one more area of tools/tidy.py: `host` or `ros`, with the packages of a setup_linux.sh
    profile. From Windows it runs in WSL, as host-linux does: only a Linux build has the agent and ROS 2."""
    def plan(jobs):
        probe = toolchains.linux_probe(profile)
        tool = ['tools/tidy.py', '--area', area, '--jobs', jobs]
        if probe is None:
            return [config.Step('clang-tidy', [config.python(), *tool], kind='build')]
        # Git in WSL can't read a Windows worktree, and CMake is slow on a Windows disk.
        wsl, env, home, wt_cache, wsl_ccache = probe
        env = toolchains.version_env(toolchains.wsl_cache_env(env, home, basedir=wt_cache, ccache=wsl_ccache))
        files = 'build/tidy/files.txt'
        return [
            config.Step('list the files', [config.python(), 'tools/tidy.py', '--write-list', files]),
            config.Step('clang-tidy', [*wsl, '--cd', str(config.ROOT), '--exec', 'python3', *tool, '--list', files,
                                       '--build', f'{wt_cache}/tidy'], env=env, kind='build'),
        ]
    return plan


def plan_layers(_jobs):
    """The tests of tools/layers.py, then the firmware against its table."""
    toolchains.need_yaml()
    py = config.python()
    return [
        config.Step('layer tool tests', [py, '-m', 'unittest', 'discover', '-s', 'tools/tests', '-p', 'test_layers.py'],
                    env=unit_test_env()),
        config.Step('firmware layers and banned calls', [py, 'tools/layers.py']),
    ]


def plan_gen(jobs):
    toolchains.need_yaml()
    py = config.python()
    return [
        config.Step('generated files are current', [py, 'tools/gen/gen.py', '--check']),
        config.Step('vendor manifest is valid', [py, 'tools/vendor.py', '--check']),
        config.Step('hwcaps generated files are current', [py, 'tools/hwcaps/gen.py', '--check']),
        config.Step('handbook references are current', [py, 'tools/handbook/reference.py', '--check']),
        config.Step('versions match VERSION', [py, 'tools/version.py', '--check']),
        config.Step('rules of the whole tree', [py, '-m', 'unittest', 'discover', '-s', 'tools/tests/repo/code'],
                    env=unit_test_env()),
        config.Step('fault catalog', [py, 'tools/faults.py', 'check']),
        config.Step('Python frame reference', [py, 'firmware/test/uart_comm/protocol.py']),
        config.Step('GUI Theme is current', [py, 'host/gui/theme/gen_theme.py', '--check']),
        config.Step('GUI Theme generator tests', [py, '-m', 'unittest', 'discover',
                                                  '-s', 'host/gui/theme', '-p', 'test_*.py']),
        config.Step('third-party notices are current', [py, 'host/gui/notices/gen_notices.py', '--check']),
        config.Step('firmware notices are current', [py, 'host/gui/notices/gen_notices.py', '--check',
                                                     '--manifest', f'{config.FW_S3}/notices/notices.json',
                                                     '--output', f'{config.FW_S3}/notices/THIRD_PARTY_NOTICES.txt']),
        config.Step('H723 firmware notices are current', [py, 'host/gui/notices/gen_notices.py', '--check',
                                                          '--manifest', f'{config.FW_H723}/notices/notices.json',
                                                          '--output', f'{config.FW_H723}/notices/THIRD_PARTY_NOTICES.txt']),
        config.Step('F411 firmware notices are current', [py, 'host/gui/notices/gen_notices.py', '--check',
                                                          '--manifest', f'{config.AUX_F411}/notices/notices.json',
                                                          '--output', f'{config.AUX_F411}/notices/THIRD_PARTY_NOTICES.txt']),
        config.Step('Fixture firmware notices are current', [py, 'host/gui/notices/gen_notices.py', '--check',
                                                             '--manifest', f'{config.FIXTURE_DIR}/notices/notices.json',
                                                             '--output', f'{config.FIXTURE_DIR}/notices/THIRD_PARTY_NOTICES.txt']),
        config.Step('CLI and agent package notices are current', [py, 'host/gui/notices/gen_notices.py', '--check',
                                                                  '--manifest', 'host/notices/notices.json',
                                                                  '--output', 'host/notices/THIRD_PARTY_NOTICES.txt']),
        config.Step('notices generator tests', [py, '-m', 'unittest', 'discover',
                                                '-s', 'host/gui/notices', '-p', 'test_*.py']),
    ]


def plan_tools(_jobs):
    """The tests of the scripts and generators, several files at a time (tools/unit_tests.py)."""
    toolchains.need_yaml()
    return [config.Step('script and generator tests', [config.python(), 'tools/unit_tests.py'])]


def plan_vscode(_jobs):
    """The extension of the test panel: its types, its tests in Node, and one in a real VS Code against a fake runner
    (hw_tests/D-92). VS Code is downloaded once, into build/vscode-test."""
    toolchains.need('node')
    folder = config.ROOT / VSCODE_EXTENSION
    if not (folder / 'node_modules').is_dir():
        raise config.Unavailable(f'the npm dependencies of the VS Code extension are missing; run: {VSCODE_SETUP}')
    screen = []
    if not config.WINDOWS and sys.platform != 'darwin' and not os.environ.get('DISPLAY'):
        toolchains.need('xvfb-run')
        screen = ['xvfb-run', '-a']
    return [
        config.Step('types', ['node', 'node_modules/typescript/bin/tsc'], folder),
        config.Step('tests in Node', ['node', '--test', 'test/*.test.ts'], folder),
        config.Step('test in VS Code', [*screen, 'node', 'test/vscode/launch.ts'], folder),
    ]


def plan_native(jobs, extra=(), build=None):
    toolchains.need_yaml()
    # The generator fixtures run Python at build time.
    return cmake_native_steps('firmware/test/native', jobs, [f'-DPython3_EXECUTABLE={config.python()}', *extra], build)


def plan_aux_native(jobs, extra=(), build=None):
    return cmake_native_steps('aux_controller/test/native', jobs, [*extra], build)


def plan_faults(choice):
    """The entries of the fault catalog that `choice` takes (tools/faults/README.md)."""
    def plan(jobs):
        toolchains.need_yaml()
        faults.need_toolchains(faults.read_catalog(config.ROOT).entries)
        return [config.Step('planted faults', [config.python(), 'tools/faults.py', 'run', choice, '--jobs', jobs], kind='build')]
    return plan


HOST_SUPERBUILD = 'host/superbuild'


def cmake_native_steps(source, jobs, extra, build=None):
    """Configure, build and test a native CMake test project with the native
    compilers (UCRT64 GCC on Windows), in its own `build/` unless another folder is named."""
    own_folder = build is None
    build = build or f'{source}/build'
    cmake, ctest = 'cmake', 'ctest'
    options = []
    if config.WINDOWS:
        # Name every tool so Strawberry (or Qt's MinGW) cannot win via PATH.
        qt_dirs, ucrt = workspace.qt_dirs(), workspace.ucrt_bin()
        cmake = (qt_dirs[1] / 'cmake.exe').as_posix()
        ctest = (qt_dirs[1] / 'ctest.exe').as_posix()
        ninja = (qt_dirs[2] / 'ninja.exe').as_posix()
        cc, cxx = [(ucrt / name).as_posix() for name in ('gcc.exe', 'g++.exe')]
        env = toolchains.native_env()
        if own_folder:
            build += '/ucrt64'  # never reuse a Strawberry CMake cache or object
        options = [f'-DCMAKE_C_COMPILER={cc}', f'-DCMAKE_CXX_COMPILER={cxx}',
                   f'-DCMAKE_MAKE_PROGRAM={ninja}']
    else:
        env = toolchains.native_env()
    return [
        config.Step('configure', [cmake, '-S', source, '-B', build, '-G', 'Ninja',
                                  *extra, *options], env=env, kind='build'),
        config.Step('build', [cmake, '--build', build, '--parallel', jobs], env=env, kind='build'),
        config.Step('test', [ctest, '--test-dir', build, '--output-on-failure'], env=env, kind='test'),
    ]


def deps_option(env):
    """The CMake option for the shared FetchContent folder, when there is one."""
    deps = (env if env is not None else os.environ).get('DRIVELINK_DEPS_CACHE')
    return [f'-DFETCHCONTENT_BASE_DIR={deps.replace(chr(92), "/") if config.WINDOWS else deps}'] if deps else []


def host_configure(preset, env, options=(), folder=None):
    """Configure the host superbuild in the preset's folder, or in another one, named from the root."""
    place = ['-S', HOST_SUPERBUILD, '-B', folder] if folder else []
    return config.Step('configure', ['cmake', '--preset', preset, *place, *options, *deps_option(env)],
                       config.ROOT if folder else config.ROOT / HOST_SUPERBUILD, env, kind='build')


def ros_configure(package, folder):
    """Configure one package of host/ros with our libraries from the source, so nothing has to be installed first."""
    env = toolchains.ros_env()
    return config.Step('configure', ['cmake', '-S', f'host/ros/{package}', '-B', folder, '-G', 'Ninja', '-DBUILD_TESTING=OFF',
                                     f'-DCMAKE_PROJECT_{package}_INCLUDE={(config.ROOT / "tools/tidy_ros.cmake").as_posix()}',
                                     *deps_option(env)], env=env, kind='build')


def plan_host(preset, configure_preset, jobs, env=None, ctest_cap=4):
    """The host superbuild and its tests; those labelled `agent` run in the agent check."""
    superbuild = config.ROOT / HOST_SUPERBUILD
    return [
        host_configure(configure_preset, env),
        config.Step('build', ['cmake', '--build', '--preset', preset, '--parallel', jobs], superbuild, env, kind='build'),
        config.Step('test', ['ctest', '--preset', preset, '--parallel', toolchains.ctest_jobs(jobs, cap=ctest_cap),
                             '-LE', 'agent', '--no-tests=error'], superbuild, env, kind='test'),
        config.Step('installed packages', [config.python(), 'host/test/install_smoke.py', '--build',
                                           f'host/superbuild/build/{preset}'], config.ROOT, env, kind='test'),
    ]


def qt_kit_env():
    return toolchains.host_env(windows=True)


def plan_host_win(jobs):
    return plan_host('windows-mingw', 'windows-mingw', jobs, qt_kit_env())


def plan_installer(jobs):
    """The Release staging directory, its self-contained smoke and the installer."""
    env = qt_kit_env()  # the same Qt MinGW 13.1 prerequisites
    workspace.qt_root()  # windeployqt and the kit's plugins
    iscc = str(workspace.require('windows.iscc'))
    py = config.python()
    return [
        config.Step('build and stage', [py, 'tools/package_win.py', '--jobs', jobs, '--no-smoke', '--no-installer'],
                    env=env, kind='build'),
        config.Step('staged smoke', [py, 'tools/package_win.py', '--smoke-only'],
                    env=env, kind='test'),
        config.Step('Inno Setup installer', [py, 'tools/package_win.py', '--installer-only', '--iscc', iscc],
                    env=env, kind='build'),
    ]


# Qt's qmllint on the module DriveLink.Style; host/gui/.qmllint.ini makes a warning an error.
QMLLINT_TARGET = 'drivelink_gui_style_qmllint'


def plan_host_linux(jobs):
    probe = toolchains.linux_probe()
    if probe is None:
        env = toolchains.debuggable(toolchains.ccache_env())
        steps = plan_host('linux', 'linux', jobs, env=env)
        lint = config.Step('qmllint', ['cmake', '--build', '--preset', 'linux', '--target', QMLLINT_TARGET],
                           config.ROOT / 'host/superbuild', env, kind='test')
        return [*steps[:2], lint, *steps[2:]]
    # From Windows the Linux build runs in WSL. Both the `src` symlink and the
    # build dir live under ~/.cache/drivelink/<worktree_key>/ (Linux fs, outside
    # /tmp), so CCACHE_BASEDIR makes the paths alike in every worktree with no rename locks.
    wsl, env, home, wt_cache, wsl_ccache = probe
    env = toolchains.debuggable(toolchains.wsl_cache_env(env, home, basedir=wt_cache, ccache=wsl_ccache))
    src = f'{wt_cache}/src'
    build = f'{wt_cache}/host-linux'
    deps = env['DRIVELINK_DEPS_CACHE']

    def inside(title, cwd, *command, kind='test'):
        return config.Step(title, [*wsl, '--cd', str(cwd), '--exec', *command], env=env, kind=kind)
    superbuild = config.ROOT / 'host/superbuild'
    return [
        inside('configure', superbuild, 'cmake', '--preset', 'linux', '-S', f'{src}/host/superbuild',
               '-B', build, f'-DFETCHCONTENT_BASE_DIR={deps}', kind='build'),
        inside('build', superbuild, 'cmake', '--build', build, '--parallel', jobs, kind='build'),
        inside('qmllint', superbuild, 'cmake', '--build', build, '--target', QMLLINT_TARGET),
        inside('test', superbuild, 'ctest', '--test-dir', build, '--output-on-failure',
               '--parallel', toolchains.ctest_jobs(jobs), '-LE', 'agent', '--no-tests=error', kind='test'),
        inside('installed packages', config.ROOT, 'python3', 'host/test/install_smoke.py', '--build', build, kind='test'),
    ]


def no_gui_build(jobs, probe, *targets):
    """(steps, build folder, inside): the superbuild without the GUI, configured and built, on Windows in WSL.
    `probe` is from linux_probe; `targets` limits what is built. inside(title, *command) makes a test step
    that runs where the build did."""
    superbuild = config.ROOT / HOST_SUPERBUILD
    if probe is None:
        env, source = toolchains.debuggable(toolchains.ccache_env()), []
        build = str(superbuild / 'build/linux-no-gui')
    else:
        # As host-linux: the WSL build directory is on the Linux filesystem.
        wsl, env, home, wt_cache, wsl_ccache = probe
        env = toolchains.debuggable(toolchains.wsl_cache_env(env, home, basedir=wt_cache, ccache=wsl_ccache))
        build = f'{wt_cache}/agent'
        source = ['-S', f'{wt_cache}/src/{HOST_SUPERBUILD}', '-B', build]

    def inside(title, *command, kind='test', folder=config.ROOT):
        if probe is None:
            return config.Step(title, list(command), folder, env, kind=kind)
        return config.Step(title, [*wsl, '--cd', str(folder), '--exec', *command], env=env, kind=kind)
    steps = [
        inside('configure', 'cmake', '--preset', 'linux-no-gui', *source, *deps_option(env), kind='build', folder=superbuild),
        inside('build', 'cmake', '--build', build, '--parallel', jobs, *(['--target', *targets] if targets else []),
               kind='build', folder=superbuild),
    ]
    return steps, build, inside


def plan_agent(jobs):
    """drivelink-agent: the GUI-less superbuild, then the tests labelled `agent`."""
    steps, build, inside = no_gui_build(jobs, toolchains.linux_probe('agent'))
    return [*steps, inside('test', 'ctest', '--test-dir', build, '--output-on-failure', '-L', 'agent', '--no-tests=error')]


def emulator_build(jobs, runner, *programs):
    """What the runner of an emulator needs: (steps that build the CLI and `programs`, its build folder, inside, python), on Windows in
    WSL. Unavailable when the runner's --check says that the system can't run it."""
    if config.WINDOWS:
        probe, python = toolchains.linux_probe('agent'), 'python3'
        inside, env = [*probe[0], '--cd', str(config.ROOT), '--exec'], probe[1]
    else:
        # Not linux_probe: CI runs qemu-s3 in ESP-IDF's container, which brings its own CMake.
        toolchains.need('cmake', 'ninja', 'g++')
        probe, python = None, config.python()
        inside, env = [], None
    system = subprocess.run([*inside, python, runner, '--check'], cwd=config.ROOT, env=env,
                            capture_output=True, text=True, errors='replace')
    if system.returncode:
        raise config.Unavailable(('in WSL: ' if config.WINDOWS else '') + (system.stderr or system.stdout).strip())
    return *no_gui_build(jobs, probe, 'drivelink-cli', *programs), python


def plan_qemu_s3(jobs):
    """The CLI, then the smoke tests in QEMU on the images of fw-s3-package and fw-s3-bench (tools/qemu_s3.py)."""
    steps, build, inside, python = emulator_build(jobs, 'tools/qemu_s3.py', 'drivelink-cli-test')
    return [*steps, inside('smoke tests in QEMU', python, 'tools/qemu_s3.py', '--cli', f'{build}/cli/drivelink-cli')]


def plan_renode_h723(jobs):
    """The CLI and the program that writes the NOR's settings, then the rules of our models and the scenarios on the
    images of fw-h723 (tools/renode_h723.py)."""
    steps, build, inside, python = emulator_build(jobs, 'tools/renode_h723.py')
    seed = f'{build}/h723-kv-seed'
    return [
        *steps,
        inside('seed: configure', 'cmake', '-S', 'firmware/test/native', '-B', seed, '-G', 'Ninja', kind='build'),
        inside('seed: build', 'cmake', '--build', seed, '--parallel', jobs, '--target', 'h723_kv_seed', kind='build'),
        inside('rules of the models', python, 'tools/renode_h723.py', '--models'),
        inside('scenarios in Renode', python, 'tools/renode_h723.py', '--cli', f'{build}/cli/drivelink-cli',
               '--seed', f'{seed}/h723_kv_seed'),
    ]


def sanitizer_steps(jobs, profile, builds, programs=(), tests=''):
    """Configure, build and test sanitizer builds (cmake/DriveLinkSanitize.cmake), on Windows in WSL.

    `builds` holds the (name, source, sanitizer) of each. `programs` and `tests`, a CTest
    pattern, limit what is built and run."""
    probe = toolchains.linux_probe(profile)
    if probe is None:
        env = toolchains.ccache_env()
        sources, root = config.ROOT.as_posix(), f'{config.ROOT.as_posix()}/build'

        def inside(title, *command, kind='test'):
            return config.Step(title, list(command), env=env, kind=kind)
    else:
        wsl, env, home, wt_cache, wsl_ccache = probe
        env = toolchains.wsl_cache_env(env, home, basedir=wt_cache, ccache=wsl_ccache)
        sources, root = f'{wt_cache}/src', wt_cache

        def inside(title, *command, kind='test'):
            return config.Step(title, [*wsl, '--cd', str(config.ROOT), '--exec', *command], env=env, kind=kind)
    deps = env.get('DRIVELINK_DEPS_CACHE')
    steps = []
    for name, source, sanitizer in builds:
        build = f'{root}/san-{name}'
        options = []
        if source == HOST_SUPERBUILD:
            options = ['-DCMAKE_BUILD_TYPE=Debug', '-DDRIVELINK_BUILD_GUI=OFF',
                       *([f'-DFETCHCONTENT_BASE_DIR={deps}'] if deps else [])]
        steps += [
            inside(f'{name}: configure', 'cmake', '-S', f'{sources}/{source}', '-B', build, '-G', 'Ninja',
                   f'-DDRIVELINK_SANITIZE={sanitizer}', *options, kind='build'),
            inside(f'{name}: build', 'cmake', '--build', build, '--parallel', jobs,
                   *(['--target', 'sanitizer_control', *programs] if programs else []), kind='build'),
            inside(f'{name}: test', 'python3', 'tools/sanitizers.py', build, '--parallel', toolchains.ctest_jobs(jobs),
                   *(['--', '-R', tests] if tests else [])),
        ]
    return steps


def plan_san_native(jobs):
    return sanitizer_steps(jobs, 'base', [('aux-native', 'aux_controller/test/native', 'address'),
                                          ('native', 'firmware/test/native', 'address')])


def plan_san_host(jobs):
    """Every host and agent test but the GUI's: pytest, which the HIL suite needs, is in the `host` profile."""
    return sanitizer_steps(jobs, 'host', [('host', HOST_SUPERBUILD, 'address')])


def plan_san_thread(jobs):
    return sanitizer_steps(jobs, 'agent', [('thread', HOST_SUPERBUILD, 'thread')],
                           programs=('host_tests', 'host_concurrency_tests', 'vdev_tests', 'vdev_model_tests'),
                           tests='^(host-unit|host-concurrency|host-vdev-unit|host-vdev-models)$')


def plan_deb(jobs):
    """The Linux release build, its staged smoke and the .deb packages (build/deb/):
    drivelink-cli and drivelink-agent, and the GUI's drivelink where Ubuntu's Qt
    meets its floor (26.04, the WSL distro; not 24.04)."""
    profile = 'host'
    if not config.WINDOWS:
        sys.path.insert(0, str(config.ROOT / 'tools'))
        import package_linux
        profile = 'host' if package_linux.gui_supported(*package_linux.os_release()) else 'agent'
    probe = toolchains.linux_probe(profile)
    if probe is None:
        base = ['python3', 'tools/package_linux.py']
        env = toolchains.ccache_env()
    else:
        # WSL's git cannot read a Windows worktree: pass this checkout's version.
        # The stage needs a Linux filesystem (dpkg-deb checks file modes).
        wsl, env, home, wt_cache, wsl_ccache = probe
        env = toolchains.wsl_cache_env(env, home, basedir=wt_cache, ccache=wsl_ccache)
        sys.path.insert(0, str(config.ROOT / 'tools'))
        import version
        env = dict(env, DRIVELINK_VERSION_FULL=version.full(), DRIVELINK_COMMIT=version.commit(),
                   DRIVELINK_SOURCE_DIR=f'{wt_cache}/src',
                   WSLENV=':'.join(filter(None, [env.get('WSLENV'), 'DRIVELINK_VERSION_FULL', 'DRIVELINK_COMMIT',
                                               'DRIVELINK_SOURCE_DIR'])))
        build = f'{wt_cache}/linux-release'
        base = [*wsl, '--cd', str(config.ROOT), '--exec', 'python3', 'tools/package_linux.py', '--build-dir', build]
    return [
        config.Step('build and stage', [*base, '--jobs', jobs, '--stage-only'], env=env, kind='build'),
        config.Step('staged smoke', [*base, '--smoke-only'], env=env, kind='test'),
        config.Step('create .deb packages', [*base, '--pack-only'], env=env, kind='build'),
    ]


def plan_apt_repo(jobs):
    """The H3d apt repository built from the `deb` check's packages (build/deb, or
    DRIVELINK_APT_DEBS: CI passes every release's) with a throwaway key, then
    checked by apt itself: signature, indices, resolution, and that another key,
    no signature or a changed index is refused."""
    probe = toolchains.linux_probe('base')
    debs = os.environ.get('DRIVELINK_APT_DEBS') or 'build/deb'
    if probe is None:
        toolchains.need('gpg', 'dpkg-deb', 'apt-get')
        out = (config.ROOT / 'build/apt').as_posix()
        wrap, env = [], None
    else:
        # The repository is written on the Linux filesystem (pool copies, file modes).
        wsl, env, home, wt_cache, _ = probe
        out = f'{wt_cache}/apt-repo'
        wrap = [*wsl, '--cd', str(config.ROOT), '--exec']
    key = f'{out}-key.asc'
    tool = [*wrap, 'python3', 'tools/apt_repo.py']
    complete = []
    if config.CI:
        arches = os.environ.get('DRIVELINK_APT_ARCHES', '').strip()
        complete = ['--complete', *arches.split()] if arches else ['--complete']
    return [
        config.Step('build (throwaway key)', [*tool, 'build', '--debs', debs, '--out', out, '--clean',
                                              '--throwaway-key', '--public-key-out', key, *complete], env=env, kind='build'),
        config.Step('verify with apt', [*tool, 'verify', '--repo', out, '--key', key], env=env, kind='test'),
    ]


def plan_ros(jobs):
    """drivelink_hardware (H4a): the agent, vdev and CLI from the superbuild, then
    colcon build and test of protocol/, host/libdrivelink and host/ros against
    the installed ROS 2 (Lyrical in WSL; the ROS image's distribution in CI)."""
    probe = toolchains.linux_probe('ros')
    if probe is None:
        build, wrap, env = (config.ROOT / 'build/ros').as_posix(), [], toolchains.ccache_env()
        argv_prefix = [*wrap, 'sh', 'tools/ros_check.sh']
    else:
        wsl, env, home, wt_cache, wsl_ccache = probe
        env = toolchains.wsl_cache_env(env, home, basedir=wt_cache, ccache=wsl_ccache)
        build = f'{wt_cache}/ros'
        src = f'{wt_cache}/src'
        argv_prefix = [*wsl, '--exec', 'sh', '-c',
                       'cd "$1" && shift && exec sh tools/ros_check.sh "$@"', '--', src]
    env = dict(toolchains.version_env(env), DRIVELINK_JOBS=jobs)
    return [config.Step(title, [*argv_prefix, phase, build], env=env, warning_free=True, kind=kind)
            for title, phase, kind in ROS_PHASES]


def plan_ros_jazzy(jobs):
    """Run the source checks in Docker with a read-only checkout and a build volume."""
    toolchains.need_docker()
    image = 'drivelink-ros:jazzy'
    env = dict(toolchains.version_env(None), DRIVELINK_JOBS=jobs)
    deps = f'/cache/deps-{toolchains.deps_cache_key()}'
    run = ['docker', 'run', '--rm', '-v', f'{config.ROOT}:/src:ro', '-w', '/src',
           '-v', 'drivelink-ros-jazzy:/cache', '-e', 'DRIVELINK_VERSION_FULL', '-e', 'DRIVELINK_JOBS',
           '-e', 'CCACHE_DIR=/cache/ccache', '-e', 'CCACHE_BASEDIR=/src', '-e', 'CCACHE_NOHASHDIR=1',
           '-e', f'DRIVELINK_DEPS_CACHE={deps}', image]
    build = f'/cache/{config.worktree_key()}'
    return [config.Step('image (ros:jazzy + setup_linux.sh ros)',
                        ['docker', 'build', '-q', '-t', image, '--build-arg', 'DISTRO=jazzy',
                         '-f', str(config.ROOT / 'tools/ros.Dockerfile'), str(config.ROOT / 'tools')], env=env, kind='build'),
            *(config.Step(title, [*run, 'sh', 'tools/ros_check.sh', phase, build], env=env, warning_free=True, kind=kind)
              for title, phase, kind in ROS_PHASES)]


def plan_ros_deb(jobs):
    package = ['python3', 'tools/package_ros.py', '--jobs', jobs]
    if config.CI:
        return [config.Step('Bloom build', package, warning_free=True, kind='build')]
    run = [*toolchains.ros_deb_docker(), '-v', 'drivelink-ros-deb-cache:/cache',
           '-e', 'CCACHE_DIR=/cache/ccache', '-e', 'DRIVELINK_DEPS_CACHE=/cache/deps']
    env = toolchains.version_env(None)
    steps = []
    for distro in ('jazzy', 'lyrical'):
        image = f'drivelink-ros-deb:{distro}'
        steps.extend((
            config.Step(f'{distro} package build image',
                        ['docker', 'build', '-q', '-t', image, '--build-arg', f'DISTRO={distro}',
                         '--build-arg', 'PROFILE=ros-deb', '-f', str(config.ROOT / 'tools/ros.Dockerfile'),
                         str(config.ROOT / 'tools')], kind='build'),
            config.Step(f'{distro} Bloom build', [*run, '-e', 'DRIVELINK_VERSION_FULL', image,
                                                  *package, '--out', f'/out/{distro}'],
                        env=env, warning_free=True, kind='build'),
        ))
    return steps


def plan_ros_deb_install(jobs):
    smoke = ['python3', 'host/test/apt_repo_smoke.py', '--ros']
    if config.CI:
        return [config.Step('signed apt install and launch', [*smoke, '--repo', 'apt-repo/apt',
                                                             '--key', 'apt-repo/apt-key.asc'], kind='test')]
    run = toolchains.ros_deb_docker()
    smoke += ['--repo', '/out/apt', '--key', '/out/apt-key.asc']
    image = 'drivelink-ros-deb:jazzy'
    deps = f'/cache/deps-{toolchains.deps_cache_key()}'
    pkg_cmd = [*run, '-e', 'DRIVELINK_VERSION_FULL', '-e', 'DRIVELINK_COMMIT', '-v', 'drivelink-ros-jazzy:/cache',
               '-e', 'CCACHE_DIR=/cache/ccache', '-e', 'CCACHE_BASEDIR=/src', '-e', 'CCACHE_NOHASHDIR=1',
               '-e', f'DRIVELINK_DEPS_CACHE={deps}', image,
               'python3', 'tools/package_linux.py', '--out', '/out/linux-jazzy',
               '--build-dir', f'/cache/{config.worktree_key()}/linux-release']
    import version
    # The container's git can't read a Windows worktree, and the package record names the commit.
    pkg_env = dict(toolchains.version_env(None), DRIVELINK_COMMIT=version.commit())
    return [
        config.Step('Ubuntu 24.04 agent and CLI build and stage', [*pkg_cmd, '--jobs', jobs, '--stage-only'],
                    env=pkg_env, kind='build'),
        config.Step('Ubuntu 24.04 agent and CLI staged smoke', [*pkg_cmd, '--smoke-only'],
                    env=pkg_env, kind='test'),
        config.Step('Ubuntu 24.04 agent and CLI .deb packages', [*pkg_cmd, '--pack-only'],
                    env=pkg_env, kind='build'),
        config.Step('sign the two suites (throwaway key)',
                    [*run, image, 'python3', 'tools/apt_repo.py', 'build', '--debs', 'build/deb',
                     '--debs', '/out/linux-jazzy', '--debs', '/out/jazzy', '--debs', '/out/lyrical',
                     '--out', '/out/apt', '--clean', '--throwaway-key', '--public-key-out', '/out/apt-key.asc'],
                    kind='build'),
        *(config.Step(f'{distro} signed apt install and launch',
                      [*run, '-v', f'drivelink-apt-cache-{distro}:/var/cache/apt/archives', f'ros:{distro}',
                       'sh', '-c', 'rm -f /etc/apt/apt.conf.d/docker-clean && exec "$@"', '--', *smoke],
                      kind='test')
          for distro in ('jazzy', 'lyrical')),
    ]


def plan_docs(_jobs):
    """The agent-doc check (tools/agent_docs.py, handbook/D-19), then what the plans,
    decision logs and skills must keep true."""
    toolchains.need_yaml()
    py = config.python()
    return [
        config.Step('agent docs: links, AGENTS.md symlinks, component READMEs, index, decision IDs',
                    [py, 'tools/agent_docs.py', 'check']),
        config.Step('open hardware checks', [py, 'tools/hwchecks.py', 'check']),
        config.Step('plans, decision logs, skills and agent configs',
                    [py, '-m', 'unittest', 'discover', '-s', 'tools/tests/repo/records'], env=unit_test_env()),
    ]


def plan_guide(jobs):
    toolchains.need_yaml()
    toolchains.need('node', 'npm')
    if not (config.ROOT / 'guide/node_modules').is_dir():
        raise config.Unavailable(f'guide npm dependencies missing; run: {toolchains.GUIDE_SETUP}')
    toolchains.need_guide_chromium()  # renders Mermaid (handbook/D-37)
    py = config.python()
    return [
        config.Step('guide unit tests', [py, '-m', 'unittest', 'discover', '-s', 'guide/tests'], env=unit_test_env(),
                    kind='test'),
        config.Step('build Astro guide and search', [py, 'tools/guide.py', 'build'], warning_free=True, kind='build'),
        config.Step('check the built guide', [py, 'tools/guide.py', 'check'], kind='test'),
    ]


def plan_aux_s3(jobs):
    app = 'aux_controller/targets/esp32s3'
    steps = []
    for options in (AUX_S3_SPI, AUX_S3_I2C, AUX_S3_I2C_100KHZ):
        build = options[1]  # after -B
        image = 's3aux_' + Path(build).name
        # The package needs this checkout's version, which IDF reads when it configures.
        steps += [*idf_build(app, *options, 'reconfigure')(jobs), build_folder_check(f'{app}/{build}/drivelink_aux_s3.bin')]
        steps.append(config.Step(f'{image} package', ['python', 'tools/package_fw.py', '--image', image],
                                 env=steps[-2].env, kind='build'))
    return steps


def plan_fw_s3_hil_app(jobs):
    app = 'firmware/test/uart_comm'
    return [*idf_build(app)(jobs), build_folder_check(f'{app}/build/uart_comm_test.bin')]


def stm32_build_plan(jobs, source, build, defines, suffix=''):
    """Configure and build one STM32 image in `build` with the Arm toolchain and `defines`
    (`NAME=value` cache entries), with zero warnings."""
    env = toolchains.arm_toolchain_env()
    cmake = workspace.qt_cmake().as_posix() if config.WINDOWS else 'cmake'
    toolchain = (config.ROOT / 'firmware/platforms/stm32/cmake/arm-none-eabi.cmake').as_posix()
    configure = [cmake, '-S', source, '-B', build, '-G', 'Ninja', f'-DCMAKE_TOOLCHAIN_FILE={toolchain}',
                 *(f'-D{define}' for define in defines)]
    if config.WINDOWS:
        configure.append(f'-DCMAKE_MAKE_PROGRAM={workspace.qt_ninja().as_posix()}')
    return [
        config.Step('configure' + suffix, configure, env=env, warning_free=True, kind='build'),
        config.Step('build' + suffix, [cmake, '--build', build, '--parallel', jobs],
                    env=env, warning_free=True, kind='build'),
    ]


def plan_stm32(jobs, source, startup_option, modes, defines=()):
    """Configure and build an STM32 target with the Arm toolchain, once per bench startup mode
    (`build`, then `build/startup-<mode>`), with zero warnings."""
    steps = []
    for mode in modes:
        build = f'{source}/build'
        suffix = ''
        if mode != 'off':
            build += f'/startup-{mode}'
            suffix = f' ({mode})'
        steps.extend(stm32_build_plan(jobs, source, build, (f'{startup_option}={mode}', *defines), suffix))
    return steps


def plan_fw_h723(jobs, modes=config.H723_STARTUP_TESTS):
    return plan_stm32(jobs, config.FW_H723, 'DRIVELINK_H723_BENCH_STARTUP', modes)


def plan_aux_f411(jobs):
    """The F411 aux images: the SPI aux image (9c) and the IWDG hang image, then the I2C images at
    400 and 100 kHz in their own folders (9d, aux_controller/D-20) and the hang image with the I2C
    bootloader (10b1), then the packages of the three normal images. Each folder also builds the aux
    bootloader of its bus (boot_spi, boot_i2c; 10a, aux_controller/D-29), which the linker fails if it
    outgrows its region."""
    steps = plan_stm32(jobs, config.AUX_F411, 'DRIVELINK_F411_BENCH_STARTUP', config.F411_STARTUP_TESTS,
                       ('DRIVELINK_F411_LINK=spi',))
    for link, folder in config.F411_I2C_BUILD_DIRS.items():
        steps.extend(stm32_build_plan(jobs, config.AUX_F411, f'{config.AUX_F411}/{folder}',
                                      ('DRIVELINK_F411_BENCH_STARTUP=off', f'DRIVELINK_F411_LINK={link}'),
                                      f' ({link})'))
    steps.extend(stm32_build_plan(jobs, config.AUX_F411, f'{config.AUX_F411}/{config.F411_I2C_HANG_BUILD_DIR}',
                                  ('DRIVELINK_F411_BENCH_STARTUP=hang', 'DRIVELINK_F411_LINK=i2c'), ' (hang, i2c)'))
    return [*steps, config.Step('packages', [config.python(), 'tools/package_f411.py'], kind='build')]


def plan_fw_h723_package(jobs):
    """Configure (which refreshes the version) and build the normal app, then package it."""
    build = plan_fw_h723(jobs, ('off',))
    return [*build, config.Step('package', [config.python(), 'tools/package_h723.py'], kind='build')]


def plan_fixture(jobs):
    env = toolchains.pico_sdk_env()
    cmake = workspace.qt_cmake().as_posix() if config.WINDOWS else 'cmake'
    build = f'{config.FIXTURE_DIR}/build'
    configure = [cmake, '-S', config.FIXTURE_DIR, '-B', build, '-G', 'Ninja']
    if config.WINDOWS:
        configure.append(f'-DCMAKE_MAKE_PROGRAM={workspace.qt_ninja().as_posix()}')
    return [
        config.Step('configure', configure, env=env, warning_free=True, kind='build'),
        config.Step('build', [cmake, '--build', build, '--parallel', jobs],
                    env=env, warning_free=True, kind='build'),
    ]
