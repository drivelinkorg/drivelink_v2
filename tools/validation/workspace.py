"""Where this PC's toolchains are (plans/workspace_portability/design.md §3).

Each item resolves in this order, and the first hit wins:

  1. its environment variable (CI sets these);
  2. `workspace.local.toml` at the repository root (gitignored; the template
     is docs/workspace.example.toml);
  3. detection in the usual install folders.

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

from . import config

LOCAL_FILE = 'workspace.local.toml'
TEMPLATE = 'docs/workspace.example.toml'

QT_VERSION = '6.12.0'
QT_MINGW_GCC = '13.1.0'
UCRT_GCC_MAJOR = 16
IDF_VERSION = '5.5.2'

# The paths the windows-mingw presets in host/superbuild/CMakePresets.json
# name. When Qt is elsewhere the planners pass -D options instead.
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


@dataclasses.dataclass(frozen=True)
class Item:
    key: str        # the local file key, `table.name`
    variable: str   # the environment variable that overrides it
    what: str       # what it is, for messages
    install: str    # how to get it
    optional: bool = False  # not found: ESP-IDF picks its own


ITEMS = {item.key: item for item in (
    Item('qt.root', 'DRIVELINK_QT_ROOT', f'Qt {QT_VERSION} MinGW kit',
         f'install Qt {QT_VERSION} for MinGW (win64_mingw) with the Qt installer or aqt, '
         'as .github/actions/windows-qt does'),
    Item('qt.tools', 'DRIVELINK_QT_TOOLS', f"Qt's tools (MinGW {QT_MINGW_GCC}, CMake, Ninja)",
         "install Qt's MinGW 13.1, CMake and Ninja tools (tools_mingw1310, tools_cmake, tools_ninja) "
         'into the Tools folder beside the kit'),
    Item('msys2.ucrt_bin', 'DRIVELINK_UCRT_BIN', f'MSYS2 UCRT64 GCC {UCRT_GCC_MAJOR}',
         'install MSYS2, then in its UCRT64 shell: pacman -S mingw-w64-ucrt-x86_64-gcc'),
    Item('esp_idf.path', 'IDF_PATH', f'ESP-IDF v{IDF_VERSION}',
         f'install ESP-IDF v{IDF_VERSION} (Espressif\'s installer, or git clone -b v{IDF_VERSION} '
         f'--recursive https://github.com/espressif/esp-idf ~/esp/v{IDF_VERSION}/esp-idf, then its install script)'),
    Item('esp_idf.tools_path', 'IDF_TOOLS_PATH', 'ESP-IDF tools folder',
         "ESP-IDF's install script fills it", optional=True),
    Item('esp_idf.python', 'DRIVELINK_IDF_PYTHON', 'Python for ESP-IDF',
         'the Python that built the ESP-IDF virtual environment', optional=True),
)}


@dataclasses.dataclass(frozen=True)
class Found:
    item: Item
    path: Path = None    # None: not found, or (optional item) left to ESP-IDF
    source: str = ''     # 'variable', 'local file' or 'detected'; '' when not found
    tried: tuple = ()    # the folders detection looked in
    problem: str = ''    # an explicit setting that names a missing folder

    @property
    def ok(self):
        return self.path is not None and not self.problem


# --- The local file ----------------------------------------------------------

def local_file(root=None):
    return Path(root or config.ROOT) / LOCAL_FILE


def local_settings(path=None):
    """The local file's entries as {'table.name': 'value'}; {} when there is no file."""
    path = local_file() if path is None else Path(path)
    try:
        text = path.read_text(encoding='utf-8')
    except FileNotFoundError:
        return {}
    except (OSError, UnicodeDecodeError) as error:
        raise WorkspaceError(f'{path}: {error}') from None
    import tomllib  # Python 3.11+, checked first by tools/doctor.py
    try:
        data = tomllib.loads(text)
    except tomllib.TOMLDecodeError as error:
        raise WorkspaceError(f'{path}: {error}; fix it (template {TEMPLATE})') from None
    settings = {}
    for table, entries in data.items():
        if not isinstance(entries, dict):
            raise WorkspaceError(f'{path}: {table} is not a table; see {TEMPLATE}')
        for name, value in entries.items():
            key = f'{table}.{name}'
            if key not in ITEMS:
                raise WorkspaceError(f'{path}: unknown key {key} (known: {", ".join(ITEMS)})')
            if not isinstance(value, str) or not value.strip():
                raise WorkspaceError(f'{path}: {key} must be a folder path in quotes')
            settings[key] = value.strip()
    return settings


def setting_path(value):
    """A setting as a Path: `~` expanded, relative paths from the repository root."""
    expanded = os.path.expanduser(value)
    path = Path(expanded)
    if path.is_absolute() or re.match(r'^[A-Za-z]:[\\/]', expanded):
        return path
    return config.ROOT / path


# --- Resolution ------------------------------------------------------------

def resolve(key, env=None, settings=None):
    """Find one item. Never raises for a missing toolchain; see Found."""
    item = ITEMS[key]
    env = os.environ if env is None else env
    value = (env.get(item.variable) or '').strip()
    if value:
        return explicit(item, value, 'variable')
    settings = local_settings() if settings is None else settings
    if key in settings:
        return explicit(item, settings[key], 'local file')
    if key == 'qt.tools':  # detected beside the kit: a wrong kit setting is its problem too
        root = resolve('qt.root', env, settings)
        if root.problem:
            return Found(item, None, '', problem=root.problem)
    tried = candidates(key, env, settings)
    for folder in tried:
        if folder.is_dir():
            return Found(item, folder, 'detected', tuple(tried))
    return Found(item, None, '', tuple(tried))


def explicit(item, value, source):
    path = setting_path(value)
    if path.is_dir():
        return Found(item, path, source)
    where = item.variable if source == 'variable' else f'{item.key} in {LOCAL_FILE}'
    return Found(item, path, source, problem=f'{where} names {path}, which is not a folder')


def candidates(key, env, settings):
    """The folders detection tries for `key`, in order."""
    home = Path.home()
    if key == 'qt.root':
        if not config.WINDOWS:
            return []
        found = [PRESET_QT_ROOT, home / 'Qt' / QT_VERSION / 'mingw_64']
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
    if key == 'esp_idf.path':
        found = [home / 'esp' / f'v{IDF_VERSION}' / 'esp-idf']
        if config.WINDOWS:
            found += list(DEFAULT_IDF_WIN_DIRS)
        return [*found, home / 'esp' / 'esp-idf']
    return []  # esp_idf.tools_path and esp_idf.python: ESP-IDF picks its own


def fix(found):
    """The doctor's fix line for an item that is not found or is set wrong."""
    item = found.item
    if found.problem:
        return f'{item.what}: {found.problem}; correct it, or remove it to use detection'
    looked = f" (looked in {', '.join(p.as_posix() for p in found.tried)})" if found.tried else ''
    return (f'{item.what} not found{looked}; {item.install}, '
            f'or set {item.key} in {LOCAL_FILE} (template {TEMPLATE}) or {item.variable}')


def require(key, env=None, settings=None):
    """The item's folder, or WorkspaceError with the fix line."""
    found = resolve(key, env, settings)
    if not found.ok:
        raise WorkspaceError(fix(found))
    return found.path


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
            raise WorkspaceError(fix(found))
        if found.ok:
            env['PATH'] = os.pathsep.join([*(str(found.path / name) for name in QT_TOOL_DIRS),
                                           env.get('PATH', '')])
    return env


def qt_compiler(env=None):
    return qt_dirs(env)[0] / 'g++.exe'


def qt_cmake(env=None):
    return qt_dirs(env)[1] / 'cmake.exe'


def qt_ctest(env=None):
    return qt_dirs(env)[1] / 'ctest.exe'


def qt_ninja(env=None):
    return qt_dirs(env)[2] / 'ninja.exe'


def same_path(a, b):
    def norm(path):
        return str(path).replace('\\', '/').rstrip('/').casefold()
    return norm(a) == norm(b)


def qt_cmake_options(env=None):
    """-D options for a windows-mingw preset when Qt is not where the preset says."""
    root, tools = qt_root(env), qt_tools(env)
    if same_path(root, PRESET_QT_ROOT) and same_path(tools, PRESET_QT_TOOLS):
        return []
    compiler = tools / QT_TOOL_DIRS[0] / 'g++.exe'
    return [f'-DCMAKE_CXX_COMPILER={compiler.as_posix()}', f'-DCMAKE_PREFIX_PATH={root.as_posix()}']


# --- MSYS2 -----------------------------------------------------------------

def ucrt_bin(env=None):
    return require('msys2.ucrt_bin', env)


def ucrt_bin_or_none(env=None):
    """MSYS2 UCRT64's bin, or None when not found; a setting naming a missing folder raises."""
    found = resolve('msys2.ucrt_bin', env)
    if found.problem:
        raise WorkspaceError(fix(found))
    return found.path if found.ok else None


# --- Versions --------------------------------------------------------------

def tool_output(argv, env=None):
    """stdout of a version query, stripped, or None when it cannot run."""
    try:
        return subprocess.run([str(arg) for arg in argv], env=env, capture_output=True, text=True,
                              errors='replace', check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return None


def gcc_version(compiler, env=None):
    return tool_output([compiler, '-dumpfullversion'], env)


def qt_version(root, env=None):
    return tool_output([Path(root) / 'bin' / 'qmake.exe', '-query', 'QT_VERSION'], env)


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
