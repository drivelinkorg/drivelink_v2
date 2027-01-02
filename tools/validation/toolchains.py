"""Toolchain discovery, environment setup, and cache wiring."""
import functools
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

from . import config, workspace


def need(*tools, path=None):
    missing = [tool for tool in tools if not shutil.which(tool, path=path)]
    if missing:
        raise config.Unavailable('not on PATH: ' + ', '.join(missing))


def need_yaml():
    try:
        import yaml  # noqa: F401  (the generator needs it)
    except ImportError:
        raise config.Unavailable(f'PyYAML is missing for {sys.executable}') from None


GUIDE_SETUP = 'python tools/dev.py guide setup'


def guide_chromium():
    """The Chromium that Playwright in guide/node_modules launches to render Mermaid
    (handbook/D-37), or None: no Node, no guide dependencies, or no browser installed."""
    node = shutil.which('node')
    if not node or not (config.ROOT / 'guide/node_modules/playwright').is_dir():
        return None
    try:
        result = subprocess.run(
            [node, '-e', "process.stdout.write(require('playwright').chromium.executablePath())"],
            cwd=config.ROOT / 'guide', capture_output=True, text=True, errors='replace', timeout=60)
    except (OSError, subprocess.TimeoutExpired):
        return None
    path = result.stdout.strip() if result.returncode == 0 else ''
    return Path(path) if path and Path(path).is_file() else None


def guide_chromium_fix():
    """The command that installs the guide's browser (and, on Linux, its libraries)."""
    if config.WINDOWS:
        return GUIDE_SETUP
    return f'{GUIDE_SETUP}, and sudo sh tools/setup_linux.sh guide for its libraries'


def need_guide_chromium():
    if guide_chromium() is None:
        raise config.Unavailable(f"the guide's Chromium (Playwright) is missing; run: {guide_chromium_fix()}")


def docker_running():
    return subprocess.run(['docker', 'info', '--format', '{{.ServerVersion}}'],
                          capture_output=True, text=True, errors='replace').returncode == 0


def start_docker(wait=30):
    """Start the daemon of a cloud session, which has Docker but runs no services. It
    outlives this command; its log is /tmp/dockerd.log."""
    with open('/tmp/dockerd.log', 'ab') as log:
        subprocess.Popen(['dockerd'], stdin=subprocess.DEVNULL, stdout=log, stderr=log, start_new_session=True)
    deadline = time.monotonic() + wait
    while time.monotonic() < deadline:
        if docker_running():
            return True
        time.sleep(0.5)
    return False


def need_docker():
    """For the checks with a Docker run of their own (ROS), which a cloud session leaves to CI."""
    if config.CLOUD:
        raise config.Unavailable('a cloud session leaves this check to CI (docs/cloud.md)')
    need_running_docker()


def need_running_docker():
    need('docker')
    if docker_running():
        return
    if not (config.CLOUD and shutil.which('dockerd')):
        raise config.Unavailable('Docker is not running: start Docker Desktop or the Docker daemon')
    if not start_docker():
        raise config.Unavailable('dockerd did not start in this cloud session: see /tmp/dockerd.log')


def parse_env(text, marker):
    """The NAME=VALUE lines after `marker`. Names are upper case, as os.environ has them."""
    env = {}
    for line in text.split(marker, 1)[1].splitlines():
        name, sep, value = line.partition('=')
        if sep and name:
            env[name.upper()] = value
    return env


def idf_tools_env(env):
    """Environment used by either ESP-IDF export script."""
    env = dict(env)
    settings = workspace.local_settings()
    tools = workspace.resolve('esp_idf.tools_path', env, settings)
    if tools.problem:
        raise workspace.SettingError(workspace.fix(tools))  # never falls through
    if tools.ok:
        env['IDF_TOOLS_PATH'] = str(tools.path)
    python = workspace.resolve('esp_idf.python', env, settings)
    if python.problem:
        raise workspace.SettingError(workspace.fix(python))
    if python.ok:
        env['PATH'] = os.pathsep.join((str(python.path), env.get('PATH', '')))
    return env


@functools.cache
def idf_env():
    """The caller's exported environment, or the platform's IDF export script."""
    env = dict(os.environ)
    if env.get('IDF_PATH') and env.get('IDF_PYTHON_ENV_PATH'):
        return idf_ccache_env(env)  # exported already: CI, or an IDF shell
    idf = workspace.require('esp_idf.path', env)
    env = idf_tools_env(env)
    env['IDF_PATH'] = str(idf)
    env.pop('MSYSTEM', None)  # set by Git Bash; ESP-IDF refuses to run under MSYS
    marker = '---validate-env---'
    export = idf / ('export.ps1' if config.WINDOWS else 'export.sh')
    if not export.is_file():
        raise config.Unavailable(f'ESP-IDF export script missing: {export}')
    if config.WINDOWS:
        shell = shutil.which('pwsh') or shutil.which('powershell')
        if not shell:
            raise config.Unavailable('PowerShell not found; install PowerShell 7 or use an ESP-IDF shell')
        env['DRIVELINK_IDF_EXPORT_SCRIPT'] = str(export)
        script = (f". $env:DRIVELINK_IDF_EXPORT_SCRIPT; '{marker}'; "
                  "Get-ChildItem Env: | ForEach-Object { $_.Name + '=' + $_.Value }")
        argv = [shell, '-NoProfile', '-NonInteractive', '-Command', script]
    else:
        argv = ['bash', '-c', '. "$1" >&2 && env -0', 'drivelink-idf', str(export)]
    try:
        done = subprocess.run(argv, env=env, capture_output=True, text=True, errors='replace', timeout=90)
    except (OSError, subprocess.TimeoutExpired) as error:
        raise config.Unavailable(f'ESP-IDF export failed: {error}') from None
    if config.WINDOWS:
        exported = parse_env(done.stdout, marker) if marker in done.stdout else {}
        exported.pop('DRIVELINK_IDF_EXPORT_SCRIPT', None)
    else:
        exported = dict(item.split('=', 1) for item in done.stdout.split('\0') if '=' in item)
    if not exported.get('IDF_PYTHON_ENV_PATH'):
        errors = [line for line in (done.stdout + done.stderr).splitlines() if 'ERROR' in line]
        raise config.Unavailable('ESP-IDF export failed' + (f' ({errors[0]})' if errors else '')
                                 + '; ' + workspace.IDF_EXPORT_FIX)
    return idf_ccache_env(exported)


def idf_ccache_env(env, *, windows=None):
    """env with the IDF builds on DriveLink's ccache: the same folder and size limit
    as the CMake checks, and on Windows the pinned ccache ahead of the one IDF's
    export puts on PATH (that one keeps its own 5 GB folder, %LOCALAPPDATA%/ccache).
    idf.py finds ccache on PATH; IDF_CCACHE_ENABLE comes from the export."""
    is_win = config.WINDOWS if windows is None else windows
    env = dict(env)
    if config.CI:
        # A base folder makes the source paths relative, which hides from `s3_images.py paths`
        # what a build without ccache stores. CI's checkout is always in the same folder.
        env.pop('CCACHE_BASEDIR', None)
    else:
        env.setdefault('CCACHE_BASEDIR', str(config.ROOT))
    env.setdefault('CCACHE_NOHASHDIR', '1')
    launcher = find_ccache(env, windows=is_win)
    if not launcher:
        return env
    if is_win:
        workspace.prepend_path(env, Path(launcher).parent, windows=True)
    resolved_dir = default_ccache_dir(env, windows=is_win)
    if resolved_dir:
        env.setdefault('CCACHE_DIR', resolved_dir)
    env.setdefault('CCACHE_COMPILERCHECK', 'content')
    env.setdefault('CCACHE_MAXSIZE', config.CCACHE_LOCAL_MAXSIZE)
    return env


def windows_ccache_dir(env=None):
    src = os.environ if env is None else env
    local_app_data = src.get('LOCALAPPDATA', '')
    if not local_app_data:
        return None
    return Path(local_app_data) / 'drivelink' / 'tools' / f'ccache-{config.CCACHE_WIN_VERSION}'


def windows_ccache_exe(env=None):
    """Return the pinned executable path used by the CI cache action."""
    directory = windows_ccache_dir(env)
    return directory / 'ccache.exe' if directory is not None else None


def windows_arm_dir(env=None):
    src = os.environ if env is None else env
    local_app_data = src.get('LOCALAPPDATA', '')
    if not local_app_data:
        return None
    return Path(local_app_data) / 'drivelink' / 'tools' / f'arm-gnu-toolchain-{config.ARM_TOOLCHAIN_VERSION}'


def windows_pico_sdk_dir(env=None):
    src = os.environ if env is None else env
    local_app_data = src.get('LOCALAPPDATA', '')
    if not local_app_data:
        return None
    return Path(local_app_data) / 'drivelink' / 'tools' / f'pico-sdk-{config.PICO_SDK_VERSION}'


def windows_picotool_dir(env=None):
    src = os.environ if env is None else env
    local_app_data = src.get('LOCALAPPDATA', '')
    if not local_app_data:
        return None
    return Path(local_app_data) / 'drivelink' / 'tools' / f'picotool-{config.PICOTOOL_WIN_VERSION}'


def arm_toolchain_env():
    """Return environment with the pinned Arm GNU Toolchain (14.3.rel1 / GCC 14.3.1)."""
    env = dict(os.environ)
    if not config.WINDOWS:
        need('cmake', 'ninja')
    arm_bin = workspace.require('arm.bin', env)
    gcc = arm_bin / ('arm-none-eabi-gcc.exe' if config.WINDOWS else 'arm-none-eabi-gcc')
    if not gcc.is_file():
        raise config.Unavailable(f'Arm compiler missing at {gcc}; check DRIVELINK_ARM_TOOLCHAIN_BIN')
    if config.WINDOWS:
        qt_dirs = workspace.qt_dirs(env)
        cmake = qt_dirs[1] / 'cmake.exe'
        ninja = qt_dirs[2] / 'ninja.exe'
        missing = [str(tool) for tool in (cmake, ninja) if not tool.is_file()]
        if missing:
            raise config.Unavailable('the Arm builds (fw-h723, aux-f411) need Qt CMake and Ninja; missing: ' + ', '.join(missing))
        prepend = [str(arm_bin), str(qt_dirs[1]), str(qt_dirs[2])]
        env['PATH'] = ';'.join([*prepend, env.get('PATH', '')])
        fix = 'run: python tools/setup_windows.py arm --force'
    else:
        workspace.prepend_path(env, arm_bin)
        fix = 'run: sudo sh tools/setup_linux.sh arm'
    try:
        version = subprocess.run([str(gcc), '-dumpfullversion'], env=env,
                                 capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError) as error:
        raise config.Unavailable(f'cannot query Arm GCC {gcc}: {error}') from error
    if version != config.ARM_GCC_VERSION:
        raise config.Unavailable(
            f'the Arm builds (fw-h723, aux-f411) require Arm GCC {config.ARM_GCC_VERSION} ({config.ARM_TOOLCHAIN_VERSION}), '
            f'found {version!r} at {gcc}; {fix}'
        )
    env['DRIVELINK_ARM_TOOLCHAIN_BIN'] = str(arm_bin)
    return ccache_env(env)


def pico_sdk_version_matches(text):
    """Whether `text`, an SDK's pico_sdk_version.cmake, names the pinned config.PICO_SDK_VERSION."""
    major, minor, patch = config.PICO_SDK_VERSION.split('.')
    return (f'PICO_SDK_VERSION_MAJOR {major}' in text
            and f'PICO_SDK_VERSION_MINOR {minor}' in text
            and f'PICO_SDK_VERSION_REVISION {patch}' in text)


def pico_sdk_env():
    """Return environment with pinned Arm GNU Toolchain and Pico SDK."""
    env = arm_toolchain_env()
    sdk_dir = workspace.require('pico.sdk', env)
    if config.WINDOWS:
        fix = 'run: python tools/setup_windows.py pico'
        ucrt = workspace.ucrt_bin_or_none(env)
        if ucrt is not None:
            # Place UCRT64 ahead of Strawberry Perl so pioasm's host build uses UCRT GCC.
            _, cmake, ninja = workspace.qt_dirs(env)
            workspace.prepend_path(env, env['DRIVELINK_ARM_TOOLCHAIN_BIN'], cmake, ninja, ucrt)
    else:
        fix = 'run: sudo sh tools/setup_linux.sh arm'
    version_cmake = sdk_dir / 'pico_sdk_version.cmake' if sdk_dir is not None else None
    if version_cmake is None or not version_cmake.is_file():
        raise config.Unavailable(f'Pico SDK {config.PICO_SDK_VERSION} not found at {sdk_dir}; {fix}')
    if not pico_sdk_version_matches(version_cmake.read_text(encoding='utf-8', errors='replace')):
        raise config.Unavailable(
            f'fixture requires Pico SDK {config.PICO_SDK_VERSION} at {sdk_dir}; {fix}'
        )
    env['PICO_SDK_PATH'] = sdk_dir.as_posix()
    return env


def find_ccache(env=None, *, windows=None):
    """Find ccache for the host OS (Windows uses only the pinned tools dir)."""
    is_win = config.WINDOWS if windows is None else windows
    src = os.environ if env is None else env
    if src.get('CCACHE_DISABLE') == '1':
        return None
    found = workspace.resolve('cache.ccache', src, windows=is_win)
    if found.problem:
        raise workspace.SettingError(workspace.fix(found))
    return found.path.as_posix() if found.ok else None


def default_ccache_dir(env=None, *, windows=None):
    is_win = config.WINDOWS if windows is None else windows
    src = os.environ if env is None else env
    if is_win and src.get('LOCALAPPDATA'):
        return str(Path(src['LOCALAPPDATA']) / 'drivelink' / 'ccache')
    home = src.get('HOME') or (src.get('USERPROFILE') if is_win else None)
    if home:
        return (str(Path(home) / '.cache' / 'drivelink' / 'ccache')
                if is_win else f'{home.rstrip("/")}/.cache/drivelink/ccache')
    try:
        return str(Path.home() / '.cache' / 'drivelink' / 'ccache')
    except RuntimeError:
        return None


def shared_deps_dir(env=None, *, windows=None):
    """The FetchContent folder the host builds share, as a POSIX path, or None.

    `cache.deps` when set; otherwise, outside CI, one folder per pinned
    dependency set beside the shared ccache, so a new worktree configures
    without downloading. host/cmake/SharedDeps.cmake locks it while a
    configure runs."""
    is_win = config.WINDOWS if windows is None else windows
    src = os.environ if env is None else env
    deps = workspace.resolve('cache.deps', src)
    if deps.problem:
        raise workspace.SettingError(workspace.fix(deps))
    if deps.ok:
        return deps.path.as_posix()
    if config.CI:
        return None
    cache = default_ccache_dir(src, windows=is_win)
    return (Path(cache).parent / f'deps-{deps_cache_key()}').as_posix() if cache else None


def ccache_env(env=None, *, basedir=None, cache_dir=None, windows=None):
    """Return a copy of env with ccache launcher and settings enabled when available."""
    is_win = config.WINDOWS if windows is None else windows
    merged = dict(os.environ if env is None else env)
    deps = shared_deps_dir(merged, windows=is_win)
    if deps:
        merged.setdefault('DRIVELINK_DEPS_CACHE', deps)
    launcher = find_ccache(merged, windows=is_win)
    if not launcher:
        if is_win:
            # Prevent CMake's find_program fallback from picking up Strawberry's ccache on PATH.
            merged['CCACHE_DISABLE'] = '1'
        return merged
    merged['DRIVELINK_CCACHE_BIN'] = launcher
    merged.setdefault('CMAKE_C_COMPILER_LAUNCHER', launcher)
    merged.setdefault('CMAKE_CXX_COMPILER_LAUNCHER', launcher)
    resolved_dir = cache_dir or default_ccache_dir(merged, windows=is_win)
    if resolved_dir:
        merged.setdefault('CCACHE_DIR', resolved_dir)
    merged.setdefault('CCACHE_BASEDIR', str(basedir if basedir is not None else config.ROOT))
    merged.setdefault('CCACHE_NOHASHDIR', '1')
    merged.setdefault('CCACHE_COMPILERCHECK', 'content')
    merged.setdefault('CCACHE_MAXSIZE', config.CCACHE_LOCAL_MAXSIZE)
    return merged


def debuggable(env):
    """env for a Debug build of the host. An object that ccache takes from another worktree
    names that one's folder, so no breakpoint would bind. Without CCACHE_NOHASHDIR ccache
    shares only the objects without debug information. CI debugs nothing and keeps it."""
    env = dict(env)
    if not config.CI:
        env.pop('CCACHE_NOHASHDIR', None)
    return env


def host_env(*, windows=None):
    """The compiler, CMake and runtime for the Windows Qt host or native Linux."""
    windows = config.WINDOWS if windows is None else windows
    env = dict(os.environ)
    preset = 'windows-mingw' if windows else 'linux'
    build = config.ROOT / 'host/superbuild/build' / preset
    workspace.prepend_path(env, *(build / name for name in ('cli', 'gui', 'vdev', 'test')), windows=windows)
    if not windows:
        return debuggable(ccache_env(env, windows=windows))
    root = workspace.qt_root(env)
    mingw, cmake, ninja = workspace.qt_dirs(env)
    workspace.prepend_path(env, mingw, cmake, ninja, root / 'bin', windows=windows)
    version = workspace.gcc_version(mingw / 'g++.exe', env)
    if version != workspace.QT_MINGW_GCC:
        raise config.Unavailable(f'host needs Qt MinGW GCC {workspace.QT_MINGW_GCC}; '
                                 f'{mingw / "g++.exe"} reports {version!r}')
    env.update(DRIVELINK_QT_ROOT=root.as_posix(), DRIVELINK_QT_CXX=(mingw / 'g++.exe').as_posix(),
               DRIVELINK_QT_TOOLS=workspace.qt_tools(env).as_posix(),
               DRIVELINK_QT_NINJA=(ninja / 'ninja.exe').as_posix())
    lld = workspace.resolve('qt.lld', env)
    if lld.problem:
        raise workspace.SettingError(workspace.fix(lld))
    if lld.ok:
        # GCC's -fuse-ld=lld finds ld.lld on PATH. Last on PATH, so the tests
        # still load Qt's MinGW runtime, never the UCRT64 one beside lld.
        env['PATH'] = ';'.join(path for path in (env.get('PATH', ''), str(lld.path.parent)) if path)
    # The windows-mingw preset's CMAKE_LINKER_TYPE. Always set, so a build
    # directory configured with lld returns to GNU ld when lld goes away.
    env['DRIVELINK_QT_LINKER'] = 'LLD' if lld.ok else 'BFD'
    return debuggable(ccache_env(env, windows=windows))


def native_env():
    """The native-test compiler and runtime, isolated from Qt MinGW."""
    if not config.WINDOWS:
        need('cmake', 'ctest', 'ninja', 'gcc', 'g++')
        return ccache_env()
    env = dict(os.environ)
    ucrt = workspace.ucrt_bin(env)
    _, cmake, ninja = workspace.qt_dirs(env)
    workspace.prepend_path(env, ucrt, cmake, ninja)
    cc, cxx = (ucrt / name for name in ('gcc.exe', 'g++.exe'))
    missing = [str(path) for path in (cmake / 'cmake.exe', cmake / 'ctest.exe', ninja / 'ninja.exe', cc, cxx)
               if not path.is_file()]
    if missing:
        raise config.Unavailable('native tests need MSYS2 UCRT64 and Qt CMake/Ninja; missing: ' + ', '.join(missing))
    version = workspace.gcc_version(cc, env)
    if workspace.major(version) != workspace.UCRT_GCC_MAJOR:
        raise config.Unavailable(f'native tests need MSYS2 UCRT64 GCC {workspace.UCRT_GCC_MAJOR}; '
                                 f'{cc} reports {version!r}; update MSYS2 with pacman -Syu')
    env.update(CC=cc.as_posix(), CXX=cxx.as_posix())
    return ccache_env(env)


def bench_env():
    """The host environment plus configured bench executables."""
    env = host_env()
    for key in ('stm32.programmer', 'pico.picotool', 'wsl.usbipd'):
        found = workspace.resolve(key, env)
        if found.problem:
            raise workspace.SettingError(workspace.fix(found))
        if found.ok:
            workspace.prepend_path(env, found.path.parent)
            env[found.item.variable] = str(found.path)
    return env


def debug_env():
    """The Arm debugger environment. Probe configuration is local and optional."""
    env = arm_toolchain_env()
    for key in ('debug.arm_gdb', 'debug.openocd', 'debug.openocd_config', 'debug.probe_serial'):
        found = workspace.resolve(key, env)
        if found.problem or (key == 'debug.arm_gdb' and not found.ok):
            raise workspace.failure(found)
        if found.ok:
            env[found.item.variable] = str(found.path or found.value)
            if key in ('debug.arm_gdb', 'debug.openocd'):
                workspace.prepend_path(env, found.path.parent)
    return env


PROFILES = {
    'host': host_env, 'native': native_env, 'h723': arm_toolchain_env,
    's3': idf_env, 'fixture': pico_sdk_env, 'bench': bench_env, 'debug': debug_env,
}


def command_path(command, env):
    """Resolve an executable using the selected tool environment."""
    if command.casefold() in ('ccache', 'ccache.exe') and env.get('DRIVELINK_CCACHE_BIN'):
        return env['DRIVELINK_CCACHE_BIN']
    return shutil.which(command, path=env.get('PATH', ''))


def wsl_path(path):
    """Convert a Windows Path (or string) to its /mnt/<drive>/... WSL path."""
    posix = Path(path).as_posix()
    if len(posix) >= 2 and posix[1] == ':' and posix[0].isalpha():
        return f'/mnt/{posix[0].lower()}{posix[2:]}'
    return posix


def ctest_jobs(jobs, cap=4):
    """Cap CTest parallelism so offscreen Qt and vdev processes don't oversubscribe."""
    return str(max(1, min(cap, int(jobs))))


def deps_cache_key():
    """Short hash of pinned FetchContent specs so shared caches rotate on updates.

    Line endings don't count: a CRLF checkout and an LF one name the same
    folder (and the same include paths, so their objects share ccache)."""
    digest = hashlib.sha256()
    for rel in ('host/cmake/Dependencies.cmake', 'host/cmake/Json.cmake', 'host/cmake/Yaml.cmake'):
        file = config.ROOT / rel
        digest.update(file.read_bytes().replace(b'\r\n', b'\n') if file.is_file() else b'missing')
    return digest.hexdigest()[:12]


def wsl_cache_env(env, home, basedir=None, ccache='ccache'):
    """Pass shared Linux ccache and FetchContent cache paths into WSL."""
    cache_root = f'{home}/.cache/drivelink'
    merged = dict(env or os.environ)

    def set_linux_var(name, value):
        existing = merged.get(name, '')
        if not existing.startswith('/'):
            merged[name] = value

    set_linux_var('DRIVELINK_DEPS_CACHE', f'{cache_root}/deps-{deps_cache_key()}')
    exports = ['DRIVELINK_DEPS_CACHE']
    if merged.get('CCACHE_DISABLE') != '1' and ccache:
        for var in ('CMAKE_C_COMPILER_LAUNCHER', 'CMAKE_CXX_COMPILER_LAUNCHER'):
            existing = merged.get(var, '')
            if not existing or (':' in existing or '\\' in existing):
                merged[var] = ccache
        set_linux_var('CCACHE_DIR', f'{cache_root}/ccache')
        set_linux_var('CCACHE_BASEDIR', basedir or wsl_path(config.ROOT))
        merged.setdefault('CCACHE_NOHASHDIR', '1')
        merged.setdefault('CCACHE_COMPILERCHECK', 'content')
        merged.setdefault('CCACHE_MAXSIZE', config.CCACHE_LOCAL_MAXSIZE)
        exports.extend((
            'CMAKE_C_COMPILER_LAUNCHER',
            'CMAKE_CXX_COMPILER_LAUNCHER',
            'CCACHE_DIR',
            'CCACHE_BASEDIR',
            'CCACHE_NOHASHDIR',
            'CCACHE_COMPILERCHECK',
            'CCACHE_MAXSIZE',
        ))
    else:
        merged['CCACHE_DISABLE'] = '1'
        exports.append('CCACHE_DISABLE')
    names = [item for item in merged.get('WSLENV', '').split(':') if item]
    for name in exports:
        if name not in names:
            names.append(name)
    merged['WSLENV'] = ':'.join(names)
    return merged


def linux_packages_hint(profile):
    what = {'agent': 'compilers, CMake, Ninja, ccache, Python 3',
            'base': 'compilers, CMake, Ninja, ccache, Python 3',
            'ros': 'ROS 2 Lyrical or Jazzy with ros2_control, colcon'}.get(
        profile, 'compilers, CMake, Ninja, ccache, Qt 6.10')
    return f'Linux {profile} packages missing ({what}); run: sudo sh tools/setup_linux.sh {profile}'


def wsl_command():
    """The start of a command inside WSL, and its environment."""
    need('wsl.exe')
    distro = workspace.configured_value('wsl.distro')
    return ['wsl.exe', *(['-d', distro] if distro else [])], dict(os.environ, WSL_UTF8='1')


def linux_probe(profile='host'):
    """Native Linux: None. Windows: (wsl, env, $HOME, wt_cache, ccache) for WSL.

    Creates ~/.cache/drivelink/<worktree_key>/src -> <wsl checkout> so CMake
    and ccache see identical relative paths across different worktrees.
    `profile` is the tools/setup_linux.sh profile the check needs.
    """
    hint = linux_packages_hint(profile)
    if not config.WINDOWS:
        need('cmake', 'ninja', 'g++')
        probe = subprocess.run(['sh', str(config.ROOT / 'tools/setup_linux.sh'), '--check', profile],
                               capture_output=True, text=True, errors='replace')
        if probe.returncode != 0:
            raise config.Unavailable(hint)
        return None
    wsl, env = wsl_command()
    wk = config.worktree_key()
    probe = subprocess.run(
        [*wsl, '--cd', str(config.ROOT), '--exec', 'sh', '-c',
         f'sh tools/setup_linux.sh --check {profile} >/dev/null && '
         f'wt="$HOME/.cache/drivelink/{wk}" && '
         'mkdir -p "$wt" && ln -sfn "$PWD" "$wt/src" && '
         'printf "%s\\n%s\\n%s\\n" "$HOME" "$wt" "$(command -v ccache || true)"'],
        env=env, capture_output=True, text=True, errors='replace')
    lines = probe.stdout.splitlines()
    home = lines[0].strip() if lines else ''
    wt_cache = lines[1].strip() if len(lines) > 1 else ''
    wsl_ccache = lines[2].strip() if len(lines) > 2 else ''
    if probe.returncode != 0 or not home.startswith('/') or not wt_cache.startswith('/'):
        raise config.Unavailable(f'WSL: {hint}')
    return wsl, env, home, wt_cache, wsl_ccache


def ros_env():
    """The environment of the installed ROS 2, as its setup.sh makes it, for CMake without colcon."""
    distro = os.environ.get('ROS_DISTRO') or next((path.parent.name for path in sorted(Path('/opt/ros').glob('*/setup.sh'))), '')
    setup = Path('/opt/ros') / distro / 'setup.sh'
    if config.WINDOWS or not distro or not setup.is_file():
        raise config.Unavailable('ROS 2 is not installed here: sudo sh tools/setup_linux.sh ros, on Linux or in WSL')
    done = subprocess.run(['sh', '-c', '. "$1" && env -0', 'sh', str(setup)], env=ccache_env(), capture_output=True,
                          text=True, errors='replace')
    if done.returncode:
        raise config.Unavailable(f'{setup} failed: {done.stderr.strip()[-500:]}')
    return dict(item.split('=', 1) for item in done.stdout.split('\0') if '=' in item)


def version_env(env):
    """env plus DRIVELINK_VERSION_FULL and DRIVELINK_COMMIT (passed through WSLENV): a Linux build of a
    Windows worktree cannot ask git for them."""
    sys.path.insert(0, str(config.ROOT / 'tools'))
    import version
    env = dict(env or os.environ, DRIVELINK_VERSION_FULL=version.full(), DRIVELINK_COMMIT=version.commit())
    env['WSLENV'] = ':'.join(filter(None, [env.get('WSLENV'), 'DRIVELINK_VERSION_FULL', 'DRIVELINK_COMMIT', 'DRIVELINK_JOBS']))
    return env


def ros_deb_docker():
    need_docker()
    out = config.ROOT / 'build/ros-debs'
    out.mkdir(parents=True, exist_ok=True)
    return ['docker', 'run', '--rm', '-v', f'{config.ROOT}:/src:ro', '-w', '/src', '-v', f'{out}:/out']
