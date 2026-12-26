"""Where this PC's toolchains are (docs/development.md, Toolchain locations).

Each item resolves in this order, and the first hit wins:

  1. its environment variable (CI sets these);
  2. `workspace.local.toml` at the repository root (gitignored);
  3. the per-user machine file (see docs/workspace.example.toml);
  4. detection in the usual install folders and on PATH.

A variable or local file entry that names a missing folder is an error with a
fix line. It never falls through to detection, so a typo is not hidden by
another install. tools/doctor.py prints the same fix lines.

Standard library only; reading the local file needs Python 3.11+ (tomllib).
"""
import dataclasses
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sysconfig

from . import config

LOCAL_FILE = 'workspace.local.toml'
TEMPLATE = 'docs/workspace.example.toml'
CONFIG_ENV = 'DRIVELINK_WORKSPACE_CONFIG'

QT_VERSION = '6.12.0'
QT_MINGW_GCC = '13.1.0'
UCRT_GCC_MAJOR = 16
IDF_VERSION = '5.5.2'
JSCPD_VERSION = '5.4.4'  # the pin in tools/requirements-dev.txt and tools/setup_linux.sh dup

# The lint tools' pins are in this file alone (static_analysis/D-30): item -> its package there.
LINT_REQUIREMENTS = 'tools/requirements-lint.txt'
LINT_PACKAGES = {'lint.ruff': 'ruff', 'lint.shellcheck': 'shellcheck-py', 'lint.actionlint': 'actionlint-py',
                 'lint.zizmor': 'zizmor'}
LINT_INSTALL = (f'install it: python -m pip install -r {LINT_REQUIREMENTS} on Windows, '
                'sudo sh tools/setup_linux.sh lint on Linux')

# Standard Qt installer locations.
PRESET_QT_ROOT = Path('C:/Qt/6.12.0/mingw_64')
PRESET_QT_TOOLS = Path('C:/Qt/Tools')
DEFAULT_UCRT_BIN = Path('C:/msys64/ucrt64/bin')
DEFAULT_IDF_WIN_DIRS = (
    Path(f'C:/esp/v{IDF_VERSION}/esp-idf'),
    Path(f'C:/Espressif/frameworks/esp-idf-v{IDF_VERSION}'),
)
QT_TOOL_DIRS = ('mingw1310_64/bin', 'CMake_64/bin', 'Ninja')  # inside qt.tools

# The fix for "ESP-IDF Python virtual environment ... not found" when
# export.ps1 runs (docs/development.md, "Export ESP-IDF first").
IDF_EXPORT_FIX = ('if the Python virtual environment is not found, point esp_idf.tools_path at the '
                  'folder that has python_env and esp_idf.python at the Python that built it, '
                  f'in {LOCAL_FILE} (python tools/doctor.py --for fw prints the lines)')


class WorkspaceError(config.Unavailable):
    """A toolchain is missing, or a setting names a folder that does not exist."""


class SettingError(WorkspaceError):
    """A setting is wrong. Nothing takes the place of what it names, also no CI image (containers.py)."""


@dataclasses.dataclass(frozen=True)
class Item:
    key: str        # the local file key, `table.name`
    variable: str   # the environment variable that overrides it
    what: str       # what it is, for messages
    install: str    # how to get it
    optional: bool = False  # not found: ESP-IDF picks its own
    kind: str = 'folder'


ITEMS = {item.key: item for item in (
    Item('qt.root', 'DRIVELINK_QT_ROOT', f'Qt {QT_VERSION} MinGW kit',
         f'install Qt {QT_VERSION} for MinGW (win64_mingw) with the Qt installer or aqt, '
         'as .github/actions/windows-qt does'),
    Item('qt.tools', 'DRIVELINK_QT_TOOLS', f"Qt's tools (MinGW {QT_MINGW_GCC}, CMake, Ninja)",
         "install Qt's MinGW 13.1, CMake and Ninja tools (tools_mingw1310, tools_cmake, tools_ninja) "
         'into the Tools folder beside the kit'),
    Item('msys2.ucrt_bin', 'DRIVELINK_UCRT_BIN', f'MSYS2 UCRT64 GCC {UCRT_GCC_MAJOR}',
         'install MSYS2, then in its UCRT64 shell: pacman -S mingw-w64-ucrt-x86_64-gcc'),
    # host-win links with it when found (GNU ld takes minutes per test program);
    # the installer's Release build keeps GNU ld.
    Item('qt.lld', 'DRIVELINK_LLD', 'lld for the Qt MinGW host build',
         'install MSYS2, then in its UCRT64 shell: pacman -S mingw-w64-ucrt-x86_64-lld',
         optional=True, kind='file'),
    Item('esp_idf.path', 'IDF_PATH', f'ESP-IDF v{IDF_VERSION}',
         f'install ESP-IDF v{IDF_VERSION} (Espressif\'s installer, or git clone -b v{IDF_VERSION} '
         f'--recursive https://github.com/espressif/esp-idf ~/esp/v{IDF_VERSION}/esp-idf, then its install script)'),
    Item('esp_idf.tools_path', 'IDF_TOOLS_PATH', 'ESP-IDF tools folder',
         "ESP-IDF's install script fills it", optional=True),
    Item('esp_idf.python', 'DRIVELINK_IDF_PYTHON', 'Python for ESP-IDF',
         'the Python that built the ESP-IDF virtual environment', optional=True),
    Item('arm.bin', 'DRIVELINK_ARM_TOOLCHAIN_BIN', 'Arm GNU Toolchain bin',
         'install the pinned toolchain with tools/setup_windows.py arm or tools/setup_linux.sh arm'),
    Item('pico.sdk', 'PICO_SDK_PATH', 'Pico SDK',
         'install the pinned SDK with tools/setup_windows.py pico or tools/setup_linux.sh arm'),
    Item('pico.picotool', 'DRIVELINK_PICOTOOL', 'picotool',
         'install picotool (tools/setup_windows.py picotool on Windows)', kind='file'),
    Item('stm32.programmer', 'DRIVELINK_STM32_PROGRAMMER_CLI', 'STM32_Programmer_CLI',
         'install STM32CubeProgrammer', kind='file'),
    Item('bench.inventory', 'DRIVELINK_BENCH_INVENTORY', 'Bench inventory',
         'fill in docs/bench.example.toml for this bench', kind='file'),
    Item('bench.lock', 'DRIVELINK_BENCH_LOCK', 'S3 bench lock', 'choose the shared bench state path',
         optional=True, kind='lock'),
    Item('bench.h723_lock', 'DRIVELINK_H723_BENCH_LOCK', 'H723 bench lock', 'choose the shared H723 lock path',
         optional=True, kind='lock'),
    Item('bench.fixture_lock', 'DRIVELINK_FIXTURE_LOCK', 'Fixture lock', 'choose the shared fixture lock path',
         optional=True, kind='lock'),
    Item('cache.ccache', 'DRIVELINK_CCACHE_BIN', 'ccache', 'install ccache', optional=True, kind='file'),
    Item('cache.deps', 'DRIVELINK_DEPS_CACHE', 'Dependency cache', 'choose a dependency cache folder',
         optional=True, kind='destination'),
    Item('windows.iscc', 'DRIVELINK_ISCC', 'Inno Setup compiler', 'install Inno Setup 6', kind='file'),
    Item('wsl.distro', 'DRIVELINK_WSL_DISTRO', 'WSL distribution', 'select an installed distribution',
         optional=True, kind='name'),
    Item('wsl.usbipd', 'DRIVELINK_USBIPD', 'usbipd', 'install usbipd-win', kind='file'),
    Item('debug.arm_gdb', 'DRIVELINK_ARM_GDB', 'Arm GDB', 'install Arm GNU Toolchain', kind='file'),
    Item('debug.openocd', 'DRIVELINK_OPENOCD', 'OpenOCD for Arm', 'install OpenOCD for the probe',
         optional=True, kind='file'),
    Item('debug.openocd_config', 'DRIVELINK_OPENOCD_CONFIG', 'OpenOCD probe/target configuration',
         'point to the configuration for the Arm probe and target', optional=True, kind='file'),
    Item('dup.jscpd', 'DRIVELINK_JSCPD', f'jscpd {JSCPD_VERSION}',
         f'install it: python -m pip install jscpd=={JSCPD_VERSION} on Windows (tools/requirements-dev.txt), '
         'sudo sh tools/setup_linux.sh dup on Linux', kind='file'),
    Item('lint.ruff', 'DRIVELINK_RUFF', 'ruff (Python lint)', LINT_INSTALL, kind='file'),
    Item('lint.shellcheck', 'DRIVELINK_SHELLCHECK', 'shellcheck (shell lint)', LINT_INSTALL, kind='file'),
    Item('lint.actionlint', 'DRIVELINK_ACTIONLINT', 'actionlint (workflow lint)', LINT_INSTALL, kind='file'),
    Item('lint.zizmor', 'DRIVELINK_ZIZMOR', 'zizmor (workflow security lint)', LINT_INSTALL, kind='file'),
    Item('debug.probe_serial', 'DRIVELINK_DEBUG_PROBE_SERIAL', 'Arm probe serial',
         'set the serial for your probe', optional=True, kind='name'),
)}


@dataclasses.dataclass(frozen=True)
class Found:
    item: Item
    path: Path = None    # None: not found, or (optional item) left to ESP-IDF
    source: str = ''     # 'variable', 'local file' or 'detected'; '' when not found
    tried: tuple = ()    # the folders detection looked in
    problem: str = ''    # an explicit setting that names a missing folder
    value: str = ''      # a non-path setting, such as a WSL distribution

    @property
    def ok(self):
        return (self.path is not None or bool(self.value)) and not self.problem


# --- The local file ----------------------------------------------------------

def local_file(root=None):
    return Path(root or config.ROOT) / LOCAL_FILE


def machine_file(env=None):
    env = os.environ if env is None else env
    if env.get(CONFIG_ENV):
        return Path(env[CONFIG_ENV]).expanduser().absolute()
    if config.WINDOWS:
        local = env.get('LOCALAPPDATA')
        return Path(local) / 'DriveLink' / 'workspace.toml' if local else None
    try:
        base = Path(env['XDG_CONFIG_HOME']) if env.get('XDG_CONFIG_HOME') else Path(env.get('HOME') or Path.home()) / '.config'
    except RuntimeError:
        return None
    return base / 'drivelink' / 'workspace.toml'


def machine_settings(env=None):
    env = os.environ if env is None else env
    path = machine_file(env)
    if path is None:
        return {}
    if env.get(CONFIG_ENV) and not path.is_file():
        raise SettingError(f'{CONFIG_ENV} names {path}, which is not a file')
    return local_settings(path)


def local_settings(path=None):
    """The local file's entries as {'table.name': 'value'}; {} when there is no file."""
    if path is None and os.environ.get(config.CI_IMAGE_VARIABLE):
        return {}  # the checkout's file names the host's folders, which a container doesn't have
    path = local_file() if path is None else Path(path)
    try:
        text = path.read_text(encoding='utf-8')
    except FileNotFoundError:
        return {}
    except (OSError, UnicodeDecodeError) as error:
        raise SettingError(f'{path}: {error}') from None
    import tomllib  # Python 3.11+, checked first by tools/doctor.py
    try:
        data = tomllib.loads(text)
    except tomllib.TOMLDecodeError as error:
        raise SettingError(f'{path}: {error}; fix it (template {TEMPLATE})') from None
    settings = {}
    for table, entries in data.items():
        if not isinstance(entries, dict):
            raise SettingError(f'{path}: {table} is not a table; see {TEMPLATE}')
        for name, value in entries.items():
            key = f'{table}.{name}'
            if key not in ITEMS:
                raise SettingError(f'{path}: unknown key {key} (known: {", ".join(ITEMS)})')
            if not isinstance(value, str) or not value.strip():
                raise SettingError(f'{path}: {key} must be a nonempty string in quotes')
            settings[key] = value.strip()
    return settings


def setting_path(value, base=None):
    """A setting as a Path: `~` expanded, relative paths from the repository root."""
    expanded = os.path.expanduser(value)
    path = Path(expanded)
    if path.is_absolute() or re.match(r'^[A-Za-z]:[\\/]', expanded):
        return path
    return (base or config.ROOT) / path


# --- Resolution ------------------------------------------------------------

def resolve(key, env=None, settings=None, *, override=None, windows=None):
    """Find one item. Never raises for a missing toolchain; see Found."""
    item = ITEMS[key]
    env = os.environ if env is None else env
    if override is not None:
        return explicit(item, str(override), 'argument', base=Path.cwd())
    value = (env.get(item.variable) or '').strip()
    if value:
        return explicit(item, value, 'variable')
    settings = local_settings() if settings is None else settings
    if key in settings:
        return explicit(item, settings[key], 'local file')
    machine = machine_settings(env)
    if key in machine:
        path = machine_file(env)
        return explicit(item, machine[key], 'machine file', base=path.parent, origin=path)
    if key == 'qt.tools':  # detected beside the kit: a wrong kit setting is its problem too
        root = resolve('qt.root', env, settings)
        if root.problem:
            return Found(item, None, '', problem=root.problem)
    tried = candidates(key, env, settings, windows=windows)
    for path in tried:
        if valid_path(item, path):
            return Found(item, path, 'detected', tuple(tried))
    return Found(item, None, '', tuple(tried))


def valid_path(item, path):
    if item.kind == 'file':
        return path.is_file()
    if item.kind == 'destination':
        return not path.exists() or path.is_dir()
    if item.kind == 'lock':
        return not path.exists() or path.is_file()
    return path.is_dir()


def explicit(item, value, source, *, base=None, origin=None):
    if item.kind == 'name':
        return Found(item, source=source, value=value)
    where = {'variable': item.variable, 'argument': item.what,
             'local file': f'{item.key} in {LOCAL_FILE}',
             'machine file': f'{item.key} in {origin}'}[source]
    if item.kind == 'lock' and source in ('argument', 'variable') and not Path(value).expanduser().is_absolute():
        return Found(item, source=source, problem=f'{where} requires an absolute path')
    path = setting_path(value, base)
    if valid_path(item, path):
        return Found(item, path, source)
    expected = 'file' if item.kind in ('file', 'lock') else 'folder'
    return Found(item, path, source, problem=f'{where} names {path}, which is not a {expected}')


def path_program(name, env):
    found = shutil.which(name, path=env.get('PATH', ''))
    return [Path(found).absolute()] if found else []


def python_scripts():
    """This Python's scripts folders: its own, then its user scheme's (pip --user)."""
    folders = []
    for scheme in (sysconfig.get_default_scheme(), f'{os.name}_user'):
        try:
            folder = sysconfig.get_path('scripts', scheme)
        except KeyError:
            continue
        if folder and Path(folder) not in folders:
            folders.append(Path(folder))
    return folders


def candidates(key, env, settings, *, windows=None):
    """The folders detection tries for `key`, in order."""
    if key == 'qt.root':
        if not config.WINDOWS:
            return []
        found = [PRESET_QT_ROOT, Path.home() / 'Qt' / QT_VERSION / 'mingw_64']
        qmake = shutil.which('qmake', path=env.get('PATH'))
        if qmake:
            found.append(Path(qmake).resolve().parent.parent)
        return found
    if key == 'qt.tools':
        root = resolve('qt.root', env, settings)
        # Tools/ beside the kit: <Qt>/<version>/mingw_64 -> <Qt>/Tools
        return [root.path.parent.parent / 'Tools'] if root.ok else []
    if key == 'msys2.ucrt_bin':
        if not config.WINDOWS:
            return []
        found = [DEFAULT_UCRT_BIN]
        gcc = shutil.which('gcc', path=env.get('PATH'))
        if gcc and 'ucrt64' in [part.casefold() for part in Path(gcc).parts]:
            found.append(Path(gcc).parent)
        return found
    if key == 'qt.lld':
        if not config.WINDOWS:
            return []
        ucrt = resolve('msys2.ucrt_bin', env, settings)
        found = [ucrt.path / 'ld.lld.exe'] if ucrt.ok else []
        return [*found, DEFAULT_UCRT_BIN / 'ld.lld.exe', *path_program('ld.lld', env)]
    if key == 'esp_idf.path':
        home = Path.home()
        found = [home / 'esp' / f'v{IDF_VERSION}' / 'esp-idf']
        if config.WINDOWS:
            found += list(DEFAULT_IDF_WIN_DIRS)
        return [*found, home / 'esp' / 'esp-idf']
    if key == 'esp_idf.python':
        # The venv records the interpreter the installer used. Choose it before
        # export derives the venv name from the first python on PATH.
        tools = resolve('esp_idf.tools_path', env, settings)
        if tools.problem:
            return []
        env_root = tools.path if tools.ok else Path.home() / '.espressif'
        interpreters = set()
        series = IDF_VERSION.rpartition('.')[0]
        for cfg in (env_root / 'python_env').glob(f'idf{series}_*/pyvenv.cfg'):
            try:
                metadata = cfg.read_text(encoding='utf-8', errors='replace')
            except OSError:
                continue
            match = re.search(r'^home\s*=\s*(.+)$', metadata, re.MULTILINE)
            if match:
                folder = Path(match[1].strip())
                if (folder / ('python.exe' if config.WINDOWS else 'python3')).is_file():
                    interpreters.add(folder)
        return sorted(interpreters) if len(interpreters) == 1 else []
    windows = config.WINDOWS if windows is None else windows
    local = env.get('LOCALAPPDATA')
    pinned = Path(local) / 'drivelink' / 'tools' if windows and local else None
    if key == 'arm.bin':
        stock = ([pinned / f'arm-gnu-toolchain-{config.ARM_TOOLCHAIN_VERSION}' / 'bin'] if pinned else
                 [Path(config.ARM_LINUX_PREFIX) / 'bin'] if not config.WINDOWS else [])
        return stock + [path.parent for path in path_program('arm-none-eabi-gcc', env)]
    if key == 'pico.sdk':
        return ([pinned / f'pico-sdk-{config.PICO_SDK_VERSION}'] if pinned else
                [Path(config.PICO_SDK_LINUX_PREFIX)] if not config.WINDOWS else [])
    if key == 'pico.picotool':
        stock = [pinned / f'picotool-{config.PICOTOOL_WIN_VERSION}' / 'picotool/picotool.exe'] if pinned else []
        return stock + path_program('picotool', env)
    if key == 'stm32.programmer':
        stock = [Path(env[name]) /
                 'STMicroelectronics/STM32Cube/STM32CubeProgrammer/bin/STM32_Programmer_CLI.exe'
                 for name in ('ProgramFiles', 'ProgramFiles(x86)') if config.WINDOWS and env.get(name)]
        return path_program('STM32_Programmer_CLI', env) + stock
    if key == 'bench.inventory':
        return [config.ROOT / 'bench.local.toml']
    if key == 'cache.ccache':
        if windows:
            return [pinned / f'ccache-{config.CCACHE_WIN_VERSION}' / 'ccache.exe'] if pinned else []
        return path_program('ccache', env)
    if key == 'windows.iscc':
        stock = [Path(env[name]) / folder / 'ISCC.exe'
                 for name, folder in (('LOCALAPPDATA', 'Programs/Inno Setup 6'),
                                      ('ProgramFiles(x86)', 'Inno Setup 6'), ('ProgramFiles', 'Inno Setup 6'))
                 if env.get(name)]
        return path_program('ISCC', env) + stock
    if key == 'wsl.usbipd':
        stock = [Path(env['ProgramFiles']) / 'usbipd-win/usbipd.exe'] if env.get('ProgramFiles') else []
        return path_program('usbipd', env) + stock
    if key == 'debug.arm_gdb':
        arm = resolve('arm.bin', env, settings)
        exe = 'arm-none-eabi-gdb.exe' if config.WINDOWS else 'arm-none-eabi-gdb'
        return ([arm.path / exe] if arm.ok else []) + path_program(exe, env)
    if key == 'debug.openocd':
        return path_program('openocd', env)
    if key == 'dup.jscpd':
        # pipx (setup_linux.sh dup) installs to /usr/local/bin; pip to this Python's scripts folder.
        exe = 'jscpd.exe' if windows else 'jscpd'
        return path_program('jscpd', env) + [folder / exe for folder in python_scripts()]
    if key in LINT_PACKAGES:
        # The same places, this Python's first: Ubuntu and CI's runners have an older shellcheck on PATH.
        name = key.partition('.')[2]
        return ([folder / (f'{name}.exe' if windows else name) for folder in python_scripts()] +
                path_program(name, env))
    return []


def fix(found):
    """The doctor's fix line for an item that is not found or is set wrong."""
    item = found.item
    if found.problem:
        return f'{item.what}: {found.problem}; correct it, or remove it to use detection'
    looked = f" (looked in {', '.join(p.as_posix() for p in found.tried)})" if found.tried else ''
    return (f'{item.what} not found{looked}; {item.install}, '
            f'or set {item.key} in the machine config (template {TEMPLATE}) or {item.variable}')


def failure(found):
    """The error of an item that is not found or is set wrong."""
    return (SettingError if found.problem else WorkspaceError)(fix(found))


def require(key, env=None, settings=None, *, override=None):
    """The item's folder, or WorkspaceError with the fix line."""
    found = resolve(key, env, settings) if override is None else resolve(key, env, settings, override=override)
    if not found.ok:
        raise failure(found)
    return found.path


def configured_value(key, env=None):
    found = resolve(key, env)
    if found.problem:
        raise SettingError(fix(found))
    return found.value or None


def inventory_path(override=None):
    if override is not None:
        return Path(override)
    found = resolve('bench.inventory')
    if found.problem:
        raise SettingError(fix(found))
    return found.path if found.ok else config.ROOT / 'bench.local.toml'


def host_cli_path(override=None):
    if override is not None:
        return Path(override)
    preset, suffix = ('windows-mingw', '.exe') if config.WINDOWS else ('linux', '')
    return config.ROOT / 'host/superbuild/build' / preset / 'cli' / f'drivelink-cli{suffix}'


# --- Qt --------------------------------------------------------------------

def qt_root(env=None):
    return require('qt.root', env)


def qt_tools(env=None):
    return require('qt.tools', env)


def qt_dirs(env=None):
    """Qt's MinGW bin, CMake bin and Ninja folders, in that order."""
    tools = qt_tools(env)
    return [tools / name for name in QT_TOOL_DIRS]


def host_runtime_env(env=None):
    """A copy of `env` (default: this process's) for running the Windows host programs.

    They link Qt's MinGW runtime. Another MinGW's libstdc++ earlier on PATH
    (MSYS2, Strawberry Perl) stops them at load with 0xC0000139, so Qt's tool
    folders go first. Off Windows, or with Qt's tools not found, PATH stays as
    it is; a setting that names a wrong folder raises WorkspaceError.
    """
    env = dict(os.environ if env is None else env)
    if config.WINDOWS:
        found = resolve('qt.tools', env)
        if found.problem:
            raise SettingError(fix(found))
        if found.ok:
            prepend_path(env, *(found.path / name for name in QT_TOOL_DIRS))
    return env


def qt_compiler(env=None):
    return qt_dirs(env)[0] / 'g++.exe'


def qt_cmake(env=None):
    return qt_dirs(env)[1] / 'cmake.exe'


def qt_ctest(env=None):
    return qt_dirs(env)[1] / 'ctest.exe'


def qt_ninja(env=None):
    return qt_dirs(env)[2] / 'ninja.exe'


def prepend_path(env, *directories, windows=None):
    windows = config.WINDOWS if windows is None else windows
    separator = ';' if windows else ':'
    paths = dict.fromkeys([*map(str, directories), *env.get('PATH', '').split(separator)])
    env['PATH'] = separator.join(path for path in paths if path)
    return env


# --- MSYS2 -----------------------------------------------------------------


def ucrt_bin(env=None):
    return require('msys2.ucrt_bin', env)


def ucrt_bin_or_none(env=None):
    found = resolve('msys2.ucrt_bin', env)
    if found.problem:
        raise SettingError(fix(found))
    return found.path if found.ok else None


# --- Versions --------------------------------------------------------------

def tool_output(argv, env=None):
    """stdout of a version query, stripped, or None when it cannot run."""
    try:
        return subprocess.run([str(arg) for arg in argv], env=env, capture_output=True, text=True,
                              errors='replace', check=True, timeout=15).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return None


def gcc_version(compiler, env=None):
    return tool_output([compiler, '-dumpfullversion'], env)


def qt_version(root, env=None):
    return tool_output([Path(root) / 'bin' / 'qmake.exe', '-query', 'QT_VERSION'], env)


def program_version(program, env=None):
    """The first x.y.z that `<program> --version` prints ("jscpd 5.4.4"), or None."""
    match = re.search(r'(\d+\.\d+\.\d+)', tool_output([program, '--version'], env) or '')
    return match[1] if match else None


def jscpd_version(program, env=None):
    return program_version(program, env)


def lint_versions(root=None):
    """{item: x.y.z} of the lint tools, from their one pin file.

    A package that wraps a program adds a number of its own: shellcheck-py 0.12.0.1 is shellcheck 0.12.0.
    """
    text = (Path(root or config.ROOT) / LINT_REQUIREMENTS).read_text(encoding='utf-8')
    pins = dict(re.findall(r'^([\w-]+)==(\d+\.\d+\.\d+)(?:\.\d+)?\s*(?:#.*)?$', text, re.MULTILINE))
    missing = [package for package in LINT_PACKAGES.values() if package not in pins]
    if missing:
        raise WorkspaceError(f'{LINT_REQUIREMENTS} has no pin for {", ".join(missing)}')
    return {key: pins[package] for key, package in LINT_PACKAGES.items()}


def lint_program(key, env=None, settings=None):
    """A lint tool at its pinned version, or WorkspaceError with the fix line."""
    found = resolve(key, env, settings)
    if not found.ok:
        raise failure(found)
    version, pin = program_version(found.path, env), lint_versions()[key]
    if version != pin:
        raise WorkspaceError(f'{found.path.as_posix()} reports {version or "no version"}, not {key.partition(".")[2]} '
                             f'{pin}; {found.item.install}, or point {key} or {found.item.variable} at that version')
    return found.path


def major(version):
    head = (version or '').split('.', 1)[0]
    return int(head) if head.isdigit() else None


def idf_version(path):
    """ESP-IDF's version from tools/cmake/version.cmake, or None."""
    try:
        text = (Path(path) / 'tools/cmake/version.cmake').read_text(encoding='utf-8', errors='replace')
    except OSError:
        return None
    parts = [re.search(rf'IDF_VERSION_{name}\s+(\d+)', text) for name in ('MAJOR', 'MINOR', 'PATCH')]
    return '.'.join(match.group(1) for match in parts) if all(parts) else None


# --- The pass cache ----------------------------------------------------------

def fingerprint(keys, env=None):
    """A hash of where `keys` resolve, for validate.py's pass cache."""
    if not keys:
        return ''
    try:
        settings = local_settings()
    except WorkspaceError as error:
        return hashlib.sha256(str(error).encode()).hexdigest()
    resolved = {}
    for key in sorted(keys):
        found = resolve(key, env, settings)
        resolved[key] = [found.path.as_posix() if found.path else None, found.problem]
    return hashlib.sha256(json.dumps(resolved, sort_keys=True).encode()).hexdigest()
