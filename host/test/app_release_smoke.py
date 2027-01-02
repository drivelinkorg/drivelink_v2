"""The installer of a build updates itself: real programs, per user and for all users.

    python host/test/app_release_smoke.py --installer build/installer/DriveLink-<v>-setup.exe
    python host/test/app_release_smoke.py --installer <setup.exe> --newer <setup.exe> --probe <update_probe.exe> --title <title>

Builds the same source again as a newer version of the Main channel, unless --newer names one, and offers it to the
installed app in an index that the published test key signs. Then: the app starts again with its settings, refuses to
change while it is open, and goes back through its CLI; a killed installation is repaired from the Start menu.

It is for a PC without DriveLink, as in CI, and refuses any other: it starts the app and writes the user's settings.
With --title it takes setups that were built with an AppId and a title of their own (/DAppGuid, /DAppTitle); then it
starts nothing and leaves the settings alone. An installation for all users needs an administrator.
"""
import argparse
import configparser
import ctypes
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from app_installation import QUIET, Installation, link, wait_for
from validation import toolchains
import package_win
import version as versions

PRODUCT = 'DriveLink'
NEWER = ROOT / 'build/installer-newer'
LATER = 10  # builds that the newer version is ahead
SETTINGS = Path(os.environ.get('LOCALAPPDATA', '')) / 'DriveLink/drivelink-gui.ini'
IN_USE = 5  # exit code of the CLI


def version_of(setup):
    return re.fullmatch(r'DriveLink-(.+)-setup\.exe', setup.name)[1]


def newer_than(version):
    main = versions.MAIN.fullmatch(version)
    number = int(re.search(r'-main\.(\d+)', version)[1]) if main else 0
    commit = subprocess.run(['git', 'rev-parse', '--short=7', 'HEAD'], cwd=ROOT, check=True, capture_output=True, text=True).stdout
    return f'{versions.next_patch(versions.base())}-main.{number + LATER}+g{commit.strip()}'


def commit_of(version):
    """A whole commit for the index, which only has to begin as the version says."""
    return versions.MAIN.fullmatch(version)[3].ljust(40, '0')


def build_newer(version):
    """(setup, update_probe) from the release build folder, which then holds the newer version."""
    subprocess.run([sys.executable, ROOT / 'tools/package_win.py', '--no-smoke', '--out', NEWER], check=True,
                   env={**os.environ, 'DRIVELINK_VERSION_FULL': version})
    subprocess.run(['cmake', '--build', '--preset', package_win.PRESET, '--target', 'update_probe'], check=True,
                   cwd=package_win.SUPERBUILD, env={**toolchains.host_env(windows=True), 'DRIVELINK_VERSION_FULL': version})
    return NEWER / package_win.output_name(version), next(package_win.BUILD.rglob('update_probe.exe'))


class Release(Installation):
    """An installation of the real programs. `live` is false when the user has a DriveLink of their own."""

    def __init__(self, folder, args, scope):
        super().__init__(folder, args.probe, args.title)
        self.scope, self.live = scope, args.title == PRODUCT
        self.old, self.new = args.installer, args.newer
        self.env['QT_QPA_PLATFORM'] = 'offscreen'  # a fatal error would be a message box that nobody closes
        self.env['QT_QUICK_BACKEND'] = 'software'

    def check(self, setup, previous, left):
        """Every file of this version and no other, the same version in each place, and programs that run."""
        version = version_of(setup)
        copy = self.copy()
        assert copy == {'version': version, 'previous': previous and version_of(previous), 'left': left and version_of(left),
                        'all_users': self.scope == '/ALLUSERS'}, copy
        listed = {line.replace('\\', '/') for line in (self.app / package_win.FILE_LIST).read_text(encoding='utf-8-sig').splitlines() if line}
        files = self.files() - {package_win.FILE_LIST}
        assert files == listed - {package_win.FILE_LIST}, files ^ listed
        for name in ('drivelink-gui.exe', 'drivelink-cli.exe'):
            program = (self.app / name).read_bytes()
            assert version.encode() in program or version.encode('utf-16-le') in program, f'{name} is of another version'
        assert self.cli('--help').returncode == 0
        print(f'PASS {version} is complete', flush=True)

    def wait_until_installed(self, setup):
        """For a setup that goes on after the program that started it."""
        wait_for(f'{setup.name} is done', lambda: self.copy().get('version') == version_of(setup) and not self.changing(), 180)

    def changing(self):
        return 'changing=1' in (self.app / 'setup/kept.ini').read_text()

    def cli(self, *arguments):
        return subprocess.run([self.app / 'drivelink-cli.exe', *arguments], capture_output=True, text=True, encoding='utf-8',
                              timeout=60, env=self.env)

    def windows(self):
        """The process ids of the app in this folder."""
        script = 'Get-Process drivelink-gui -ErrorAction SilentlyContinue | ForEach-Object { "$($_.Id)|$($_.Path)" }'
        done = subprocess.run(['powershell', '-NoProfile', '-Command', script], capture_output=True, text=True, timeout=60)
        found = (line.split('|', 1) for line in done.stdout.splitlines())
        # Windows names it by the path that started it, which may hold short names (RUNNER~1).
        return [int(pid) for pid, path in found if path and Path(path).resolve() == (self.app / 'drivelink-gui.exe').resolve()]

    def close_windows(self):
        for pid in self.windows():
            subprocess.run(['taskkill', '/F', '/PID', str(pid)], check=True, capture_output=True)
        wait_for('the app is closed', lambda: not self.windows())


def settings():
    found = configparser.ConfigParser()
    found.optionxform = str
    found.read(SETTINGS, encoding='utf-8')
    return found


def update(at):
    at.run(at.old)
    at.check(at.old, '', '')
    if at.live:
        SETTINGS.parent.mkdir(parents=True, exist_ok=True)
        SETTINGS.write_text('[appearance]\ntheme=light\n[update]\ncheckDaily=false\n')  # no request to the network
    answer = at.update(at.new, version_of(at.new), commit_of(version_of(at.new)), start=int(at.live))
    assert answer == {'offer': version_of(at.new), 'older': False}, answer
    at.wait_until_installed(at.new)
    if at.live:
        wait_for('the new version starts', at.windows, 120)
        wait_for('it has opened the settings', lambda: settings().get('file', 'version', fallback='') == version_of(at.new))
        kept = settings()
        assert (kept['appearance']['theme'], kept['update']['checkDaily']) == ('light', 'false')
        refused = at.cli('--json', 'app', 'rollback', '--yes')
        assert refused.returncode == IN_USE and json.loads(refused.stdout)['code'] == 'in_use', (refused.returncode, refused.stdout)
        at.close_windows()
    at.check(at.new, at.old, '')
    print('PASS updated', flush=True)


def go_back(at):
    if at.live:
        done = at.cli('--json', 'app', 'rollback', '--yes')
        assert done.returncode == 0, (done.returncode, done.stdout, done.stderr)
    else:
        at.probe('app-back', at.app, at.state)
    at.wait_until_installed(at.old)
    at.check(at.old, '', at.new)
    print('PASS went back', flush=True)


def interrupt(at):
    """Kill the installation while it replaces programs, then repair it from the Start menu."""
    program = at.app / 'drivelink-cli.exe'
    before = program.stat().st_mtime_ns
    process = subprocess.Popen([at.new, *QUIET, at.scope, f'/DIR={at.app}'], env=at.env)
    wait_for('the first program is replaced', lambda: not program.exists() or program.stat().st_mtime_ns != before, 120)
    subprocess.run(['taskkill', '/F', '/T', '/PID', str(process.pid)], check=True, capture_output=True)
    process.wait(30)
    assert at.changing(), 'it was killed too late to test anything'
    target, arguments = link(at.go_back_link())
    at.run(Path(target), *(switch for switch in arguments.split() if switch != '/STARTAPP=1'), '/SUPPRESSMSGBOXES', quiet=[])
    at.check(at.old, '', at.new)
    print('PASS repaired a killed installation', flush=True)


def run(at):
    try:
        update(at)
        go_back(at)
        interrupt(at)
    finally:
        if at.live:
            at.close_windows()
        at.uninstall()
    left = [str(path.relative_to(at.app)) for path in at.app.rglob('*')]
    assert not at.app.exists(), f'uninstalling left {left or "an empty folder"}'
    assert not at.group().exists(), 'the Start menu entries stayed'
    if at.live:
        assert settings()['appearance']['theme'] == 'light', 'uninstalling removed the settings'
        SETTINGS.unlink()
    print('PASS uninstalled', flush=True)


def product_of(setup):
    script = '(Get-Item -LiteralPath $env:SETUP).VersionInfo.ProductName.Trim()'
    done = subprocess.run(['powershell', '-NoProfile', '-Command', script], check=True, capture_output=True, text=True, timeout=60,
                          env={**os.environ, 'SETUP': str(setup.resolve())})
    return done.stdout.strip()


def installed_already():
    import winreg
    key = r'Software\Microsoft\Windows\CurrentVersion\Uninstall\{205D84A2-43DA-4D1C-A6C1-849C055E0090}_is1'
    for root in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
        try:
            winreg.CloseKey(winreg.OpenKey(root, key))
            return True
        except FileNotFoundError:
            pass
    return SETTINGS.exists()


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--installer', required=True, type=Path)
    parser.add_argument('--newer', type=Path, help='a setup of a newer Main version (default: build one)')
    parser.add_argument('--probe', type=Path, help='update_probe.exe, with --newer')
    parser.add_argument('--title', default=PRODUCT, help='the title of test setups')
    args = parser.parse_args()
    if bool(args.newer) != bool(args.probe):
        parser.error('--newer and --probe go together')
    if args.title == PRODUCT and installed_already():
        sys.exit('This PC has a DriveLink of its own, or its settings. Use setups with another AppId (--title).')
    started = time.monotonic()
    for setup in (args.installer, args.newer):
        # drivelink.iss takes another title only together with another AppId.
        if setup and (product := product_of(setup)) != args.title:
            sys.exit(f'{setup.name} installs {product!r}, not {args.title!r}.')
    if not args.newer:
        args.newer, args.probe = build_newer(newer_than(version_of(args.installer)))
        print(f'built {args.newer.name} ({time.monotonic() - started:.0f} s)', flush=True)
    args.installer, args.newer = args.installer.resolve(), args.newer.resolve()
    scopes = ['/CURRENTUSER']
    if os.environ.get('CI') or ctypes.windll.shell32.IsUserAnAdmin():  # CI may skip nothing
        scopes.append('/ALLUSERS')
    else:
        print('SKIP all users: it needs an administrator', flush=True)
    for scope in scopes:
        print(f'{scope} ({time.monotonic() - started:.0f} s)', flush=True)
        with tempfile.TemporaryDirectory(prefix='drivelink-release-', ignore_cleanup_errors=True) as folder:
            run(Release(folder, args, scope))
    print(f'PASS the release updates itself ({time.monotonic() - started:.0f} s)', flush=True)


if __name__ == '__main__':
    main()
