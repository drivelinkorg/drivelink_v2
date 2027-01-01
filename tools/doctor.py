#!/usr/bin/env python3
"""Check this PC's tools for DriveLink work and say how to fix what is missing.

    python tools/doctor.py [--for setup|quick|fw|host|bench|debug|guide|cloud|all] [--json] [--write-presets] [--write-jtag] [--write-debug]

One line per item: found (where, which version, and whether a variable,
workspace.local.toml or detection found it), missing, or the wrong version,
each with the exact fix. Toolchain locations come from
tools/validation/workspace.py, as tools/validate.py finds them; the template
for the local file is docs/workspace.example.toml.

  --for quick   Python packages, jscpd and the lint tools (what `validate.py quick` needs; it
                compiles nothing)
  --for fw      ESP-IDF v5.5.2 and its tools folder (the fw-s3 checks)
  --for host    the host toolchain: Qt's MinGW kit and the WSL distro on
                Windows, the Linux packages elsewhere
  --for bench   bench.local.toml parses, its ports are connected, and the
                bench lock path is usable. Shows whether VS Code is new
                enough for the test panel, which never fails
  --for guide   Node.js 22, PyYAML, the guide's npm dependencies and the
                Chromium that renders its Mermaid diagrams (with its Linux
                libraries)
  --for cloud   a Claude cloud session (docs/cloud.md): the quick packages, native
                compilers, Docker for CI's images, and GitHub over REST
  --for all     everything above but cloud (the default)

Every goal also checks that the AGENTS.md files are symlinks on disk.
  --write-presets  write host/superbuild/CMakeUserPresets.json (gitignored)
                with windows-mingw-local presets at the Qt this PC has, for
                an IDE when Qt is not at C:/Qt
  --write-jtag  write drivelink.jtagGdb into .vscode/settings.json (gitignored)
                with the ESP-IDF GDB path for .vscode/launch.json
  --write-debug  on Windows, write drivelink.hostGdb (Qt's MinGW) and
                drivelink.nativeGdb (MSYS2 UCRT64) there, with their folders
                (hostBin, nativeBin), for its vdev and native test entries; on
                Linux they take gdb from PATH
A settings.json with comments isn't written: both print the settings to add.

Exit 0 when everything the goal needs is present, 2 otherwise.
Standard library only; it needs Python 3.11 or newer and says so first.
"""
import sys

MIN_PYTHON = (3, 11)


def too_old(version_info):
    """The message for a Python older than MIN_PYTHON, or ''. Kept to old syntax."""
    if tuple(version_info[:2]) >= MIN_PYTHON:
        return ''
    found = '.'.join(str(part) for part in version_info[:3])
    return ('doctor: DriveLink needs Python 3.11 or newer; this is Python ' + found + ' ('
            + sys.executable + '). Install Python 3.11+ (https://www.python.org/downloads/, '
            'or your package manager) and run it with that Python.\n')


if __name__ == '__main__' and too_old(sys.version_info):
    sys.stderr.write(too_old(sys.version_info))
    sys.exit(2)

import argparse
import dataclasses
import importlib.util
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import types

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
import bench_port
import github_rest
import jtag
from validation import config, containers, plans, toolchains, workspace

GOALS = ('setup', 'quick', 'fw', 'host', 'bench', 'debug', 'guide', 'cloud', 'all')
PACKAGES = (('pytest', 'pytest'), ('serial', 'pyserial'), ('yaml', 'PyYAML'))
UBUNTU_PACKAGES = {'pytest': 'python3-pytest', 'pyserial': 'python3-serial', 'PyYAML': 'python3-yaml'}
RUN_TIMEOUT = 300  # seconds; a tool that hangs (a stuck wsl.exe) reads as not there
WSL_DISTRO = 'Ubuntu-26.04'
GUIDE_NODE = (22, 23, 4)  # the oldest one Astro runs on: guide/package.json engines; the major: guide/.nvmrc
USER_PRESETS = 'host/superbuild/CMakeUserPresets.json'
VSCODE_SETTINGS = '.vscode/settings.json'
JTAG_GDB_SETTING = 'drivelink.jtagGdb'
UCRT_GDB_PACKAGE = 'mingw-w64-ucrt-x86_64-gdb'
SOURCES = {'variable': 'variable', 'local file': workspace.LOCAL_FILE,
           'machine file': 'machine config', 'detected': 'detected'}


@dataclasses.dataclass
class Line:
    name: str
    state: str          # ok, missing, wrong or info
    detail: str = ''
    fix: str = ''

    @property
    def failed(self):
        return self.state in ('missing', 'wrong')


def run(argv, **kwargs):
    """A finished process, or None when it cannot start."""
    try:
        return subprocess.run([str(arg) for arg in argv], capture_output=True, text=True,
                              errors='replace', timeout=RUN_TIMEOUT, **kwargs)
    except (OSError, subprocess.TimeoutExpired):
        return None


def where(found):
    return f'{found.path.as_posix()} ({SOURCES[found.source]})'


def resolved(key, settings):
    """(Found, Line or None): the Line says what is wrong when it is not found."""
    found = workspace.resolve(key, settings=settings)
    if found.ok:
        return found, None
    item = found.item
    return found, Line(item.what, 'wrong' if found.problem else 'missing', fix=workspace.fix(found))


# --- Items -------------------------------------------------------------------

def python_line():
    return Line(f'Python {MIN_PYTHON[0]}.{MIN_PYTHON[1]}+', 'ok',
                f'{platform.python_version()} at {Path(sys.executable).as_posix()}')


def importable(module):
    try:
        return importlib.util.find_spec(module) is not None
    except ValueError:  # already imported without a spec, so present
        return True


def packages_line():
    missing = [package for module, package in PACKAGES if not importable(module)]
    names = ', '.join(package for _, package in PACKAGES)
    if not missing:
        return Line('Python packages', 'ok', names)
    return Line('Python packages', 'missing', 'missing ' + ', '.join(missing), install_fix(missing))


def install_fix(packages):
    """The command that installs these Python packages for this Python."""
    if config.WINDOWS or sys.prefix != sys.base_prefix:  # pip works here (Windows, or a virtual env)
        return f'{Path(sys.executable).as_posix()} -m pip install ' + ' '.join(packages)
    # Ubuntu's Python refuses pip outside a virtual environment (docs/setup.md).
    return 'sudo apt-get install ' + ' '.join(UBUNTU_PACKAGES[name] for name in packages)


def jscpd_line(settings):
    """jscpd at the pinned version, for the dup check."""
    found, problem = resolved('dup.jscpd', settings)
    if problem:
        return problem
    item = found.item
    version = workspace.jscpd_version(found.path)
    if version == workspace.JSCPD_VERSION:
        return Line(item.what, 'ok', where(found))
    return Line(item.what, 'wrong', f'{found.path.as_posix()} reports {version or "no version"}',
                f'{item.install}, or point dup.jscpd or {item.variable} at jscpd {workspace.JSCPD_VERSION}')


def lint_lines(settings):
    """The lint tools at the versions of tools/requirements-lint.txt, for the lint check."""
    lines = []
    for key, pin in workspace.lint_versions().items():
        found, problem = resolved(key, settings)
        if problem:
            lines.append(problem)
            continue
        item, version = found.item, workspace.program_version(found.path)
        lines.append(Line(item.what, 'ok', f'{pin}, {where(found)}') if version == pin else
                     Line(item.what, 'wrong', f'{found.path.as_posix()} reports {version or "no version"}, not {pin}',
                          f'{item.install}, or point {key} or {item.variable} at version {pin}'))
    return lines


def path_tools_lines(names, what, fix):
    missing = [name for name in names if not shutil.which(name)]
    if missing:
        return [Line(what, 'missing', 'not on PATH: ' + ', '.join(missing), fix)]
    return [Line(what, 'ok', ', '.join(Path(shutil.which(name)).as_posix() for name in names))]


def qt_tools_lines(settings):
    """Qt's CMake and Ninja, and its MinGW 13.1.0 (Windows)."""
    found, problem = resolved('qt.tools', settings)
    if problem:
        return [problem]
    mingw, cmake, ninja = (found.path / name for name in workspace.QT_TOOL_DIRS)
    missing = [tool.as_posix() for tool in (cmake / 'cmake.exe', cmake / 'ctest.exe', ninja / 'ninja.exe')
               if not tool.is_file()]
    return [Line("Qt's CMake and Ninja", 'missing' if missing else 'ok',
                 'missing ' + ', '.join(missing) if missing else where(found),
                 workspace.ITEMS['qt.tools'].install if missing else '')]


def mingw_line(settings):
    found, problem = resolved('qt.tools', settings)
    if problem:
        return problem
    compiler = found.path / workspace.QT_TOOL_DIRS[0] / 'g++.exe'
    version = workspace.gcc_version(compiler)
    what = f'Qt MinGW GCC {workspace.QT_MINGW_GCC}'
    if version == workspace.QT_MINGW_GCC:
        return Line(what, 'ok', f'{compiler.as_posix()} ({SOURCES[found.source]})')
    return Line(what, 'missing' if version is None else 'wrong',
                f'found {version} at {compiler.as_posix()}' if version else f'no compiler at {compiler.as_posix()}',
                workspace.ITEMS['qt.tools'].install)


def qt_kit_line(settings):
    found, problem = resolved('qt.root', settings)
    if problem:
        return problem
    version = workspace.qt_version(found.path)
    what = workspace.ITEMS['qt.root'].what
    if version == workspace.QT_VERSION:
        return Line(what, 'ok', where(found))
    return Line(what, 'wrong', f'qmake reports {version or "nothing"} at {where(found)}',
                f'{workspace.ITEMS["qt.root"].install}, or point qt.root in {workspace.LOCAL_FILE} '
                'or DRIVELINK_QT_ROOT at it')


def ucrt_line(settings):
    found, problem = resolved('msys2.ucrt_bin', settings)
    if problem:
        return problem
    item = workspace.ITEMS['msys2.ucrt_bin']
    compiler = found.path / 'gcc.exe'
    version = workspace.gcc_version(compiler)
    if workspace.major(version) == workspace.UCRT_GCC_MAJOR:
        return Line(item.what, 'ok', f'GCC {version}, {where(found)}')
    return Line(item.what, 'wrong' if version else 'missing',
                f'found GCC {version} at {compiler.as_posix()}' if version else f'no gcc.exe in {where(found)}',
                'update MSYS2 (pacman -Syu in its UCRT64 shell)' if version else item.install)


def linux_packages_line(profile):
    done = run(['sh', config.ROOT / 'tools/setup_linux.sh', '--check', profile])
    what = f'Linux {profile} packages (tools/setup_linux.sh)'
    if done is not None and done.returncode == 0:
        return Line(what, 'ok', 'all installed')
    return Line(what, 'missing', 'tools/setup_linux.sh --check ' + profile + ' failed',
                f'sudo sh tools/setup_linux.sh {profile}')


def wsl_line():
    distro = workspace.configured_value('wsl.distro')
    what = f'WSL distro ({distro or "the default"}) with the host packages'
    fix = (f'wsl --install -d {WSL_DISTRO}, then: wsl -d {WSL_DISTRO} -u root sh tools/setup_linux.sh host '
           '(DRIVELINK_WSL_DISTRO picks another distro)')
    if not shutil.which('wsl.exe'):
        return Line(what, 'missing', 'wsl.exe is not on PATH', fix)
    wsl = ['wsl.exe', *(['-d', distro] if distro else [])]
    done = run([*wsl, '--cd', config.ROOT, '--exec', 'sh', 'tools/setup_linux.sh', '--check', 'host'],
               env=dict(os.environ, WSL_UTF8='1'))
    if done is not None and done.returncode == 0:
        return Line(what, 'ok', 'tools/setup_linux.sh --check host passes')
    return Line(what, 'missing', 'the distro or its packages are missing', fix)


def esp_idf_line(settings):
    found, problem = resolved('esp_idf.path', settings)
    if problem:
        return problem
    item = found.item
    version = workspace.idf_version(found.path)
    if version == workspace.IDF_VERSION:
        return Line(item.what, 'ok', where(found))
    return Line(item.what, 'wrong', f'version {version or "unknown"} at {where(found)}',
                f'{item.install}, or point esp_idf.path in {workspace.LOCAL_FILE} or IDF_PATH at it')


def python_envs(tools):
    folder = Path(tools) / 'python_env'
    return sorted(entry.name for entry in folder.iterdir() if entry.is_dir()) if folder.is_dir() else []


def espressif_homes():
    """Where ESP-IDF's Windows installers put their tools folder."""
    return [Path.home() / '.espressif', Path('C:/Espressif')]


def version_key(path):
    """Sorts 3.9.0 before 3.11.2."""
    return tuple(int(part) if part.isdigit() else -1 for part in path.name.split('.'))


def idf_tools_line(settings):
    """The tools folder export will use has ESP-IDF's Python env (the known failure)."""
    what = 'ESP-IDF Python environment'
    if os.environ.get('IDF_PYTHON_ENV_PATH'):
        return Line(what, 'ok', f"exported: {Path(os.environ['IDF_PYTHON_ENV_PATH']).as_posix()}")
    try:
        env = toolchains.idf_tools_env(os.environ)
    except workspace.WorkspaceError as error:  # a local-file line naming a missing folder
        return Line(what, 'wrong', fix=str(error))
    tools = Path(env.get('IDF_TOOLS_PATH') or Path.home() / '.espressif')
    envs = python_envs(tools)
    if envs:
        return Line(what, 'ok', f'{", ".join(envs)} in {tools.as_posix()}')
    idf = workspace.resolve('esp_idf.path', settings=settings)
    if not config.WINDOWS:
        install = f'{idf.path.as_posix()}/install.sh esp32s3' if idf.ok else 'ESP-IDF install.sh esp32s3'
        return Line(what, 'missing', f'no python_env in {tools.as_posix()}', f'run {install}')
    # Windows: name the folders this PC has, as the lines to add.
    homes = espressif_homes()
    with_env = next((home for home in homes if python_envs(home)), None)
    pythons = sorted((p for home in homes for p in (home / 'tools/idf-python').glob('*') if p.is_dir()),
                     key=version_key)
    lines = [f'[esp_idf] tools_path = "{(with_env or homes[0]).as_posix()}"']
    if pythons:
        lines.append(f'python = "{pythons[-1].as_posix()}"')
    fix = ('add to the machine config: ' + '; '.join(lines)
           + ('' if with_env else ' (after running ESP-IDF\'s install.ps1 esp32s3)'))
    if os.environ.get('IDF_TOOLS_PATH'):  # the variable comes before the local file
        named = Path(os.environ['IDF_TOOLS_PATH']).as_posix()
        fix = f'clear the IDF_TOOLS_PATH variable (it names {named}), then {fix}'
    return Line(what, 'missing', f'no python_env in {tools.as_posix()}, so export.ps1 fails', fix)


def optional_lines(settings):
    lines = []
    for key in ('esp_idf.tools_path', 'esp_idf.python'):
        found = workspace.resolve(key, settings=settings)
        if found.problem:
            lines.append(Line(found.item.what, 'wrong', fix=workspace.fix(found)))
        elif found.ok:
            lines.append(Line(found.item.what, 'info', where(found)))
    return lines


# --- Repository and bench ------------------------------------------------------

def tracked_symlinks(root=None):
    """The AGENTS.md files git tracks as symlinks (mode 120000), or None without git."""
    root = root or config.ROOT
    done = run(['git', '-C', root, 'ls-files', '-s', '-z'])
    if done is None or done.returncode != 0:
        return None
    entries = (entry.split('\t', 1) for entry in done.stdout.split('\0') if '\t' in entry)
    return [path for meta, path in entries if meta.startswith('120000 ') and Path(path).name == 'AGENTS.md']


def symlinks_line(root=None):
    root = root or config.ROOT
    what = 'AGENTS.md symlinks'
    tracked = tracked_symlinks(root)
    if tracked is None:
        return Line(what, 'info', 'not a git checkout; not checked')
    broken = [path for path in tracked if not (root / path).is_symlink()]
    if not broken:
        return Line(what, 'ok', f'{len(tracked)} symlinks')
    turn_on = ('turn on Developer Mode (Settings > System > For developers), then ' if config.WINDOWS else '')
    return Line(what, 'wrong', f'{len(broken)} of {len(tracked)} are plain files',
                f'{turn_on}git config core.symlinks true, then git checkout -- ' + ' '.join(broken))


def bench_module():
    host_test = str(config.ROOT / 'host/test')
    if host_test not in sys.path:
        sys.path.insert(0, host_test)
    import bench.inventory
    import bench.lock
    return bench


def port_specs(path):
    """(name, spec with .resolve() and .usb_serial) for every port the inventory names, all boards."""
    names = bench_port.board_names(path)
    specs = []
    for board in names:
        inventory = bench_port.load(path, board)
        specs.append((f'board {board} protocol', inventory.main.protocol))
    specs += [(f'{aux.name} console', aux.console) for aux in inventory.auxes.values() if aux.name not in names]
    if inventory.fixture is not None:
        fixture = inventory.fixture
        specs.append(('fixture', types.SimpleNamespace(resolve=fixture.resolve_port, usb_serial=fixture.usb_serial)))
    return inventory, specs


def bench_lines(path=None, strict=True):
    """strict (--for bench): no inventory or an unplugged board fails; for all, they only inform."""
    bench = bench_module()
    absent = 'missing' if strict else 'info'
    what = 'bench.local.toml'
    locks = [
        lock_line('Bench lock path', bench.lock.bench_lock_path, 'DRIVELINK_BENCH_LOCK'),
        lock_line('H723 lock path', lambda: bench.lock.board_lock_path('h723'), 'DRIVELINK_H723_BENCH_LOCK'),
        lock_line('Fixture lock path', bench.lock.fixture_lock_path, 'DRIVELINK_FIXTURE_LOCK'),
    ]
    try:
        path = workspace.inventory_path(path)
    except workspace.WorkspaceError as error:
        return [Line(what, 'wrong', fix=str(error)), *locks]
    if not path.is_file():
        return [Line(what, absent, f'no {path.as_posix()}' + ('' if strict else ' (needed only at a bench)'),
                     'set bench.inventory in the machine config or DRIVELINK_BENCH_INVENTORY '
                     'to your verified inventory (docs/bench.example.toml)'), *locks]
    try:
        if not bench_port.board_names(path):
            raise bench_port.PortError(f'{path.as_posix()}: no [boards.*] table')
        inventory, specs = port_specs(path)
    except bench_port.PortError as error:
        return [Line(what, 'wrong', fix=str(error)), *locks]
    boards = ', '.join(bench_port.board_names(path))
    lines = [Line(what, 'ok', f'bench {inventory.name!r}, boards {boards}')]
    by_serial = [name for name, spec in specs if getattr(spec, 'usb_serial', None)]
    if not importable('serial'):
        lines.append(Line('Bench ports', 'missing' if strict and by_serial else 'info',
                          'not checked without pyserial',
                          install_fix(['pyserial']) if by_serial else ''))
    else:
        for name, spec in specs:
            try:
                port = spec.resolve()
            except AssertionError as error:  # find_port: one USB serial, several ports
                ports = error.args[0][2] if error.args and len(error.args[0]) > 2 else '?'
                lines.append(Line(f'Bench port: {name}', 'wrong', f'its USB serial matches several ports ({ports})',
                                  'give each adapter a unique USB serial, or set port = "..." for it in '
                                  'bench.local.toml'))
            except RuntimeError as error:
                lines.append(Line(f'Bench port: {name}', absent, str(error),
                                  'connect it, or correct its usb_serial or port in bench.local.toml'))
            else:
                lines.append(Line(f'Bench port: {name}', 'ok', port))
    return [*lines, *locks]


def vscode_line():
    """Whether VS Code is new enough for the test panel's extension. It never fails: the runner works without it."""
    what = 'VS Code (hardware tests in its Testing panel)'
    extension = config.ROOT / plans.VSCODE_EXTENSION
    engine = json.loads((extension / 'package.json').read_text(encoding='utf-8'))['engines']['vscode'].lstrip('^')
    setup = f'setup: {plans.VSCODE_EXTENSION}/README.md'
    code = shutil.which('code')
    done = run([code, '--version']) if code else None
    version = done.stdout.split('\n')[0].strip() if done is not None and done.returncode == 0 else ''
    if not re.fullmatch(r'\d+\.\d+\.\d+', version):
        return Line(what, 'info', f'no version from `code` on PATH; the panel needs {engine} or later; {setup}')
    if version_key(Path(version)) < version_key(Path(engine)):
        return Line(what, 'info', f'{version} is too old, the panel needs {engine} or later; {setup}')
    return Line(what, 'ok', f'{version}; {setup}')


def lock_line(what, locate, variable):
    try:
        path = locate()
    except (OSError, config.Unavailable, ValueError, subprocess.SubprocessError) as error:
        return Line(what, 'wrong', fix=str(error))
    folder = path.parent
    while not folder.exists() and folder != folder.parent:
        folder = folder.parent
    if not folder.is_dir() or not os.access(folder, os.W_OK):
        return Line(what, 'wrong', f'{folder.as_posix()} is not writable',
                    f'point {variable} at a folder you can write to')
    return Line(what, 'ok', path.as_posix())


def tool_line(key, settings, *, optional=False):
    found, problem = resolved(key, settings)
    if not problem:
        return Line(found.item.what, 'ok', where(found))
    if optional and problem.state == 'missing':
        problem.state = 'info'
        problem.detail = 'needed only when this capability is used'
    return problem


def environment_line(name, provider, tools, fix):
    try:
        env = provider()
        toolchains.need(*tools, path=env.get('PATH'))
    except config.Unavailable as error:
        return Line(name, 'missing', str(error), fix)
    return Line(name, 'ok', ', '.join(tools))


def s3_environment_line():
    return environment_line('ESP-IDF export and build/debug tools', toolchains.idf_env,
                            ('xtensa-esp32s3-elf-g++', 'xtensa-esp32s3-elf-gdb', 'openocd', 'cmake', 'ninja'),
                            'check IDF_PATH, IDF_TOOLS_PATH and DRIVELINK_IDF_PYTHON (docs/setup.md)')


def embedded_lines():
    return [
        s3_environment_line(),
        environment_line('H723 build tools', toolchains.arm_toolchain_env,
                         ('arm-none-eabi-g++', 'arm-none-eabi-objcopy', 'arm-none-eabi-size', 'cmake', 'ninja'),
                         'set arm.bin or DRIVELINK_ARM_TOOLCHAIN_BIN to the pinned Arm toolchain bin'),
        environment_line('Fixture SDK and build tools', toolchains.pico_sdk_env,
                         ('arm-none-eabi-g++', 'cmake', 'ninja'), 'check pico.sdk or PICO_SDK_PATH'),
    ]


def probe_line(serial):
    what = 'Arm USB debug probe'
    if not serial:
        return Line(what, 'missing', fix='set debug.probe_serial or DRIVELINK_DEBUG_PROBE_SERIAL')
    if config.WINDOWS:
        shell = shutil.which('pwsh') or shutil.which('powershell')
        query = ('Get-PnpDevice -PresentOnly | Where-Object {$_.InstanceId -like "USB\\*"} | '
                 'ForEach-Object {$_.InstanceId.Split([char]92)[-1]}')
        result = run([shell, '-NoProfile', '-NonInteractive', '-Command', query]) if shell else None
        serials = result.stdout.splitlines() if result and result.returncode == 0 else []
    else:
        serials = []
        for path in Path('/sys/bus/usb/devices').glob('*/serial'):
            try:
                serials.append(path.read_text(encoding='utf-8').strip())
            except (OSError, UnicodeError):
                continue
    if serial.casefold() in {value.strip().casefold() for value in serials}:
        return Line(what, 'ok', 'configured USB serial enumerates')
    return Line(what, 'missing', 'configured USB serial did not enumerate',
                'connect the probe to this OS and verify debug.probe_serial')


# --- Goals -------------------------------------------------------------------

def node_line():
    """Node.js at the guide's major version and new enough, with npm and npx."""
    major = GUIDE_NODE[0]
    what = f'Node.js {major} (node, npm, npx)'
    fix = f'install Node.js {".".join(map(str, GUIDE_NODE))} or a later {major}.x (https://nodejs.org/)'
    missing = [name for name in ('node', 'npm', 'npx') if not shutil.which(name)]
    if missing:
        return Line(what, 'missing', 'not on PATH: ' + ', '.join(missing), fix)
    done = run([shutil.which('node'), '--version'])
    version = done.stdout.strip() if done is not None and done.returncode == 0 else ''
    match = re.fullmatch(r'v(\d+)\.(\d+)\.(\d+)', version)
    found = tuple(map(int, match.groups())) if match else (0,)
    if found[0] != major or found < GUIDE_NODE:
        return Line(what, 'wrong', f'node reports {version or "no version"}', fix)
    return Line(what, 'ok', f'{version} at {Path(shutil.which("node")).as_posix()}')


def guide_lines(strict=True):
    """The guide build's tools (--for guide). For all, a missing one only informs."""
    lines = [node_line()]
    lines.append(Line('PyYAML', 'ok', 'importable') if importable('yaml')
                 else Line('PyYAML', 'missing', f'not importable by {Path(sys.executable).as_posix()}',
                           install_fix(['PyYAML'])))
    if not config.WINDOWS:
        lines.append(linux_packages_line('guide'))
    if not (config.ROOT / 'guide/node_modules').is_dir():
        lines.append(Line('Guide npm dependencies', 'missing', 'guide/node_modules is missing',
                          toolchains.GUIDE_SETUP))
    else:
        lines.append(Line('Guide npm dependencies', 'ok', 'guide/node_modules'))
    chromium = toolchains.guide_chromium()
    lines.append(Line('Guide Chromium (Playwright, renders Mermaid)', 'ok', chromium.as_posix()) if chromium
                 else Line('Guide Chromium (Playwright, renders Mermaid)', 'missing',
                           "Playwright's browser is not installed", toolchains.guide_chromium_fix()))
    if not strict:
        for line in lines:
            if line.state == 'missing':
                line.state = 'info'
                line.detail += ' (needed only to build the guide)'
    return lines


def docker_lines():
    """Docker, which runs the checks whose toolchain a cloud session lacks. Nothing is started or pulled."""
    if not shutil.which('docker'):
        return [Line('Docker', 'missing', 'not on PATH', 'install Docker; without it these checks are left to CI: '
                     + ', '.join(containers.IMAGES))]
    if not toolchains.docker_running():
        if config.CLOUD and shutil.which('dockerd'):
            return [Line('Docker', 'ok', 'installed; the first command that needs it starts the daemon')]
        return [Line('Docker', 'missing', 'the daemon is not running', 'start the Docker daemon')]
    here = [key for key in sorted(set(containers.IMAGES.values()))
            if any(containers.docker('image', 'inspect', ref).returncode == 0 for ref in containers.refs(key))]
    return [Line('Docker', 'ok', 'running'),
            Line("CI's images", 'info', (', '.join(here) or 'none') + ' on this machine; the others are pulled when needed')]


def github_line():
    what = 'GitHub over REST'
    try:
        github = github_rest.GitHub()
        github.get('')
    except github_rest.GitHubError as error:
        return Line(what, 'missing', str(error), 'gh auth login on a PC; in a cloud session, start it on this repository')
    return Line(what, 'ok', github.repo)


def cloud_lines():
    lines = path_tools_lines(('cmake', 'ctest', 'ninja', 'gcc', 'g++'), 'Native compilers, CMake and Ninja',
                             'sudo sh tools/setup_linux.sh base')
    return [*lines, *docker_lines(), github_line()]


def goal_lines(goal, settings):
    windows = config.WINDOWS
    lines = []
    if goal in ('setup', 'quick', 'cloud', 'all'):
        lines += [packages_line(), jscpd_line(settings), *lint_lines(settings)]
    if goal in ('setup', 'all'):
        if windows:
            lines += qt_tools_lines(settings)
            lines.append(ucrt_line(settings))
        else:
            lines += path_tools_lines(('cmake', 'ctest', 'ninja'), 'CMake and Ninja',
                                      'sudo sh tools/setup_linux.sh base')
            lines += path_tools_lines(('gcc', 'g++'), 'Native compilers (GCC)', 'sudo sh tools/setup_linux.sh base')
    if goal in ('setup', 'host', 'all'):
        if windows:
            if goal == 'host':  # host-win and the installer use Qt's CMake and Ninja too
                lines += qt_tools_lines(settings)
            lines += [qt_kit_line(settings), mingw_line(settings)]
        else:
            lines.append(linux_packages_line('host'))
    if goal in ('setup', 'host', 'all') and windows:
        lines.append(wsl_line())
    if goal in ('setup', 'fw', 'debug', 'all'):
        lines += [esp_idf_line(settings), idf_tools_line(settings), *optional_lines(settings), jtag_gdb_line()]
        if goal in ('debug', 'setup'):
            lines.append(s3_environment_line())
        else:
            lines += embedded_lines()
    if goal in ('debug', 'all'):
        lines += debug_gdb_lines()
        lines += [tool_line('debug.arm_gdb', settings), tool_line('debug.openocd', settings, optional=True),
                  tool_line('debug.openocd_config', settings, optional=True)]
    if goal in ('setup', 'host', 'all') and windows:
        lines += [tool_line('qt.lld', settings, optional=True), tool_line('windows.iscc', settings, optional=True)]
    if goal in ('bench', 'all'):
        lines += [tool_line('stm32.programmer', settings, optional=goal == 'all'),
                  tool_line('pico.picotool', settings, optional=True)]
        if windows:
            lines.append(tool_line('wsl.usbipd', settings, optional=True))
        lines += bench_lines(strict=goal == 'bench')
        lines.append(vscode_line())
    if goal in ('guide', 'all'):
        lines += guide_lines(strict=goal == 'guide')
    if goal == 'cloud':
        lines += cloud_lines()
    if goal == 'all':
        lines.append(tool_line('cache.ccache', settings, optional=True))
    return lines


def report(goal):
    try:
        settings = workspace.local_settings()
        machine = workspace.machine_settings()
    except workspace.WorkspaceError as error:
        return [python_line(), Line("Workspace configuration", 'wrong', fix=str(error))]
    lines = [python_line(), symlinks_line()]
    if machine:
        lines.append(Line('Machine config', 'ok', workspace.machine_file().as_posix()))
    if settings:
        lines.append(Line(workspace.LOCAL_FILE, 'info', ', '.join(sorted(settings))))
    seen = set()
    for line in goal_lines(goal, settings):
        if (line.name, line.state, line.detail) not in seen:  # quick and host share lines
            seen.add((line.name, line.state, line.detail))
            lines.append(line)
    return lines


def presets(root, tools):
    """CMakeUserPresets.json: windows-mingw-local presets at this Qt."""
    mingw, cmake, ninja = ((tools / name).as_posix() for name in workspace.QT_TOOL_DIRS)
    local = {'cacheVariables': {'CMAKE_CXX_COMPILER': f'{mingw}/g++.exe',
                                'CMAKE_PREFIX_PATH': root.as_posix(),
                                'CMAKE_MAKE_PROGRAM': f'{ninja}/ninja.exe'},
             'environment': {'PATH': f'{mingw};{cmake};{ninja};$penv{{PATH}}'}}
    names = (('windows-mingw-local', 'windows-mingw'), ('windows-mingw-release-local', 'windows-mingw-release'))
    return {
        'version': 6,  # CMakePresets.json's: an included file may not be newer
        'configurePresets': [{'name': name, 'inherits': base, 'binaryDir': f'${{sourceDir}}/build/{name}', **local}
                             for name, base in names],
        'buildPresets': [{'name': name, 'configurePreset': name} for name, _ in names],
        'testPresets': [{'name': 'windows-mingw-local', 'configurePreset': 'windows-mingw-local',
                         'output': {'outputOnFailure': True}}],
    }


def write_presets(settings):
    root = workspace.resolve('qt.root', settings=settings)
    tools = workspace.resolve('qt.tools', settings=settings)
    for found in (root, tools):
        if not found.ok:
            return Line('CMake user presets', 'missing', 'Qt is needed', workspace.fix(found))
    path = config.ROOT / USER_PRESETS
    path.write_text(json.dumps(presets(root.path, tools.path), indent=2) + '\n', encoding='utf-8')
    return Line('CMake user presets', 'ok', f'wrote {USER_PRESETS}: windows-mingw-local, windows-mingw-release-local')


LINE_COMMENT = re.compile(r'^\s*//.*$', re.MULTILINE)


def read_vscode_settings(path):
    """Parse .vscode/settings.json (supporting // line comments), or {} when absent."""
    if not path.is_file():
        return {}
    data = json.loads(LINE_COMMENT.sub('', path.read_text(encoding='utf-8')))
    if not isinstance(data, dict):
        raise ValueError('expected a JSON object')
    return data


def gdb_setting_line(what, key, option, purpose, root=None):
    """Check a GDB path in .vscode/settings.json (info when unset so CI stays green)."""
    command = f'python tools/doctor.py {option}'
    path = Path(root or config.ROOT) / VSCODE_SETTINGS
    try:
        data = read_vscode_settings(path)
    except (OSError, UnicodeDecodeError, ValueError) as error:
        return Line(what, 'wrong', f'{VSCODE_SETTINGS}: {error}', f'fix the JSON or run {command}')
    value = data.get(key)
    if value is None or value == '':
        return Line(what, 'info', f'not set in {VSCODE_SETTINGS} (needed only for {purpose})', command)
    if not isinstance(value, str):
        return Line(what, 'wrong', f'{key} in {VSCODE_SETTINGS} must be a path string', command)
    gdb = Path(value)
    if gdb.is_file():
        return Line(what, 'ok', f'{gdb.as_posix()} ({VSCODE_SETTINGS})')
    return Line(what, 'wrong', f'{value} does not exist', command)


def write_vscode_settings(what, option, values, root=None):
    """Write these paths into .vscode/settings.json and keep every other setting. A file with
    comments, which json can't write back, stays as it is: the line says what to add."""
    path = Path(root or config.ROOT) / VSCODE_SETTINGS
    try:
        data = read_vscode_settings(path)
    except (OSError, UnicodeDecodeError, ValueError) as error:
        return Line(what, 'wrong', f'{VSCODE_SETTINGS}: {error}', f'fix {VSCODE_SETTINGS} before running {option}')
    if data.items() >= values.items():
        return Line(what, 'ok', f'{", ".join(values)} already in {VSCODE_SETTINGS}: {next(iter(values.values()))}')
    if path.is_file() and LINE_COMMENT.search(path.read_text(encoding='utf-8')):
        lines = ', '.join(f'{json.dumps(key)}: {json.dumps(value)}' for key, value in values.items())
        return Line(what, 'wrong', f'{VSCODE_SETTINGS} has comments, which {option} would drop, so nothing was written',
                    f'set in it yourself: {lines}')
    data.update(values)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')
    return Line(what, 'ok', f'wrote {", ".join(values)} in {VSCODE_SETTINGS}: {next(iter(values.values()))}')


def jtag_gdb_line(root=None):
    return gdb_setting_line('VS Code JTAG GDB', JTAG_GDB_SETTING, '--write-jtag', 'VS Code JTAG', root)


def write_jtag_setting(root=None, env=None):
    """Write drivelink.jtagGdb into .vscode/settings.json from the ESP-IDF environment."""
    what = 'VS Code JTAG GDB'
    try:
        gdb = jtag.gdb_path(env)
    except (config.Unavailable, jtag.ToolError) as error:
        return Line(what, 'missing', str(error), 'run python tools/doctor.py --for fw')
    return write_vscode_settings(what, '--write-jtag', {JTAG_GDB_SETTING: gdb}, root)


@dataclasses.dataclass(frozen=True)
class DebugGdb:
    """The gdb of one Windows compiler. Its folder also holds the runtime DLLs of what that compiler built,
    and launch.json puts it first on the program's PATH: the debugger only appends it, behind any other MinGW."""
    what: str
    setting: str
    folder_setting: str
    item: str       # the workspace item of the toolchain
    program: str    # in the item's folder
    install: str


DEBUG_GDBS = (
    DebugGdb('VS Code host GDB', 'drivelink.hostGdb', 'drivelink.hostBin', 'qt.tools',
             f'{workspace.QT_TOOL_DIRS[0]}/gdb.exe',
             workspace.ITEMS['qt.tools'].install),
    DebugGdb('VS Code native test GDB', 'drivelink.nativeGdb', 'drivelink.nativeBin', 'msys2.ucrt_bin', 'gdb.exe',
             f'in the MSYS2 UCRT64 shell: pacman -S {UCRT_GDB_PACKAGE}'),
)


def path_gdb_line():
    """Linux: the debug entries of .vscode/launch.json name no gdb, so it comes from PATH."""
    what, gdb = 'VS Code debug GDB', shutil.which('gdb')
    if gdb:
        return Line(what, 'ok', f'{gdb} from PATH; Linux needs no setting')
    return Line(what, 'missing', 'gdb is not on PATH; Linux needs no setting', 'sudo apt-get install gdb')


def debug_gdb_lines(root=None):
    """Check what the vdev and native test entries of .vscode/launch.json need. Missing only informs."""
    if not config.WINDOWS:
        line = path_gdb_line()
        return [line if line.state == 'ok' else dataclasses.replace(line, state='info')]
    lines = []
    for gdb in DEBUG_GDBS:
        line = gdb_setting_line(gdb.what, gdb.setting, '--write-debug', 'VS Code debugging', root)
        if line.state == 'ok':
            data = read_vscode_settings(Path(root or config.ROOT) / VSCODE_SETTINGS)
            if Path(str(data.get(gdb.folder_setting))) != Path(data[gdb.setting]).parent:
                line = Line(gdb.what, 'wrong', f'{gdb.folder_setting} in {VSCODE_SETTINGS} is not the folder of its gdb',
                            'python tools/doctor.py --write-debug')
        lines.append(line)
    return lines


def write_debug_settings(settings, root=None):
    """Write the gdb paths that are there. A missing one doesn't stop the other."""
    if not config.WINDOWS:
        return [path_gdb_line()]
    lines = []
    for gdb in DEBUG_GDBS:
        found, problem = resolved(gdb.item, settings)
        program = None if problem else found.path / gdb.program
        if problem:
            lines.append(dataclasses.replace(problem, name=gdb.what))
        elif program.is_file():
            values = {gdb.setting: program.as_posix(), gdb.folder_setting: str(program.parent)}  # a PATH entry, so native
            lines.append(write_vscode_settings(gdb.what, '--write-debug', values, root))
        else:
            lines.append(Line(gdb.what, 'missing', f'no {program.as_posix()}', gdb.install))
    return lines


def print_lines(goal, lines, out):
    print(f'DriveLink doctor ({goal}) on {platform.system()}, from {config.ROOT.as_posix()}', file=out)
    width = max(len(line.state) for line in lines)
    for line in lines:
        text = f'  {line.state:<{width}}  {line.name}' + (f': {line.detail}' if line.detail else '')
        print(text, file=out)
        if line.fix:
            print(f'  {"":<{width}}  fix: {line.fix}', file=out)
    failed = sum(line.failed for line in lines)
    print(f'{failed} item{"s" if failed != 1 else ""} to fix.' if failed
          else 'Everything this goal needs is here.', file=out)


def configure(entries, write, out):
    path = workspace.machine_file()
    if path is None:
        raise ValueError(f'set {workspace.CONFIG_ENV} to a config path')
    tables = {}
    for entry in entries:
        key, separator, value = entry.partition('=')
        if not separator or key not in workspace.ITEMS or not value.strip():
            raise ValueError(f'expected a known table.key=value, got {entry!r}')
        table, name = key.split('.')
        values = tables.setdefault(table, {})
        if name in values:
            raise ValueError(f'{key} was specified twice')
        values[name] = value
    body = ''.join(f'[{table}]\n' +
                   ''.join(f'{name} = {json.dumps(value, ensure_ascii=False)}\n' for name, value in values.items()) +
                   '\n' for table, values in tables.items())
    if not write:
        print(f'Machine configuration at {path.as_posix()}\n\n{body}', end='', file=out)
        return 0
    path.parent.mkdir(parents=True, exist_ok=True)
    # Exclusive create preserves an existing config, including its comments.
    stream = path.open('x', encoding='utf-8')
    try:
        with stream:
            stream.write(body)
    except OSError:
        path.unlink(missing_ok=True)
        raise
    print(f'Wrote {path.as_posix()}', file=out)
    return 0


def main(argv=None, out=None):
    out = out or sys.stdout
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--for', dest='goal', choices=GOALS, default='all', help='what to check (default: all)')
    parser.add_argument('--json', action='store_true', help='print the lines as JSON')
    parser.add_argument('--write-presets', action='store_true',
                        help=f'write {USER_PRESETS} with presets at this PC\'s Qt')
    parser.add_argument('--write-jtag', action='store_true',
                        help=f'write {JTAG_GDB_SETTING} into {VSCODE_SETTINGS} from ESP-IDF')
    parser.add_argument('--write-debug', action='store_true',
                        help=f'write {" and ".join(gdb.setting for gdb in DEBUG_GDBS)} into {VSCODE_SETTINGS} on Windows')
    parser.add_argument('--probe', action='store_true', help='enumerate the configured Arm probe by USB serial')
    parser.add_argument('--set', action='append', default=[], metavar='TABLE.KEY=VALUE',
                        help='preview a setting for the machine configuration (repeatable)')
    parser.add_argument('--write-config', action='store_true', help='create the previewed machine config')
    args = parser.parse_args(argv)
    if args.set or args.write_config:
        if not args.set:
            parser.error('--write-config requires at least one --set')
        try:
            return configure(args.set, args.write_config, out)
        except (ValueError, OSError) as error:
            print(f'doctor: {error}', file=sys.stderr)
            return 2
    lines = report(args.goal)
    if args.probe and not any(line.name == 'Workspace configuration' and line.failed for line in lines):
        lines.append(probe_line(workspace.configured_value('debug.probe_serial')))
    if args.write_presets:
        try:
            lines.append(write_presets(workspace.local_settings()))
        except workspace.WorkspaceError:
            pass  # report() has the local file's line already
    if args.write_debug:
        try:
            lines += write_debug_settings(workspace.local_settings())
        except workspace.WorkspaceError:
            pass  # the same
    if args.write_jtag:
        lines.append(write_jtag_setting())
    failed = any(line.failed for line in lines)
    if args.json:
        json.dump({'goal': args.goal, 'ok': not failed,
                   'items': [dataclasses.asdict(line) for line in lines]}, out, indent=2)
        out.write('\n')
    else:
        print_lines(args.goal, lines, out)
    return 2 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
