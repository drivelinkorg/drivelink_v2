"""Installations of DriveLink on Windows, for app_update_smoke.py and app_release_smoke.py."""
import contextlib
import http.server
import json
import os
from pathlib import Path
import subprocess
import sys
import threading
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import channel_index
import ed25519
import package_record

QUIET = ['/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART']
START_MENU = Path('Microsoft/Windows/Start Menu/Programs')


def wait_for(what, condition, seconds=60):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if found := condition():
            return found
        time.sleep(.05)
    raise AssertionError(f'timed out: {what}')


def serve(files):
    """A server on this PC with these files, by path."""
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            body = files[self.path]
            self.send_response(200)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            with contextlib.suppress(ConnectionError):
                self.wfile.write(body)
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


def signed_index(version, commit, setup, sequence=1):
    """A Main index, signed with the published test key, that offers this setup as `version`."""
    record = {**package_record.app(version, system='windows', release=None, arch='amd64',
                                   files=[package_record.file_entry(setup, 'installer')]), 'commit': commit}
    [file] = record['files']
    text = json.dumps({'schema': '1.0', 'channel': 'main', 'sequence': sequence, 'published': '2027-01-02T00:00:00Z', 'versions': [{
        'version': version, 'commit': commit, 'published': '2027-01-02T00:00:00Z', 'changelog': '- A test',
        'packages': [{'record': record, 'downloads': [{key: file[key] for key in ('name', 'size', 'sha256')}
                                                      | {'url': f'https://example.org/{file["name"]}'}]}]}]})
    secret = channel_index.SECRETS['main']
    return channel_index.envelope(text, ed25519.public_key(secret), ed25519.sign(secret, text.encode()))


def link(path):
    """(target, arguments) of a shortcut."""
    script = ('$l = (New-Object -ComObject WScript.Shell).CreateShortcut($env:LINK); '
              '[Console]::OutputEncoding = [Text.Encoding]::UTF8; $l.TargetPath; $l.Arguments')
    done = subprocess.run(['powershell', '-NoProfile', '-Command', script], capture_output=True, text=True, encoding='utf-8',
                          check=True, timeout=60, env={**os.environ, 'LINK': str(path)})
    return done.stdout.splitlines()


class Installation:
    """An installed DriveLink in a folder of its own, and the state of its updates."""

    def __init__(self, folder, probe, title):
        self.folder, self.probe_program, self.title = Path(folder), probe, title
        self.app = self.folder / 'app'
        self.state, self.cache = self.folder / 'state', self.folder / 'cache'
        self.keys = self.folder / 'keys.json'
        self.keys.write_text(json.dumps(channel_index.vector_keys()))
        self.env = dict(os.environ)
        self.scope = '/CURRENTUSER'

    def run(self, setup, *options, quiet=QUIET, code=0, log='setup.log'):
        done = subprocess.run([setup, *quiet, self.scope, f'/DIR={self.app}', f'/LOG={self.folder / log}', *options],
                              timeout=180, env=self.env)
        text = (self.folder / log).read_text(encoding='utf-8-sig', errors='replace') if (self.folder / log).exists() else ''
        if done.returncode != code:
            raise AssertionError(f'{setup.name}: exit code {done.returncode}, not {code}\n{text[-3000:]}')
        return text

    def probe(self, *arguments, **options):
        command = [self.probe_program, *(text for name, value in options.items() for text in (f'--{name}', str(value))), *map(str, arguments)]
        done = subprocess.run(command, capture_output=True, text=True, encoding='utf-8', timeout=180, env=self.env)
        if done.returncode not in (0, 1):
            raise AssertionError(f'update_probe exited with {done.returncode}: {done.stderr}')
        return json.loads(done.stdout)

    def update(self, setup, version, commit, start=1, sequence=1):
        """What the app does: get the index, download the setup, start it and end."""
        files = {'/setup.exe': setup.read_bytes()}
        server = serve(files)
        try:
            base = f'http://127.0.0.1:{server.server_port}'
            files['/main.json'] = signed_index(version, commit, setup, sequence)
            return self.probe('app-update', 'main', f'{base}/main.json', self.state, self.keys, self.cache, self.app,
                              f'{base}/setup.exe', start=start)
        finally:
            server.shutdown()
            server.server_close()

    def copy(self):
        return self.probe('app-copy', self.app)

    def files(self):
        """Every file but what the setup itself keeps, relative to the program folder."""
        return {path.relative_to(self.app).as_posix() for path in self.app.rglob('*')
                if path.is_file() and path.relative_to(self.app).parts[0] != 'setup' and not path.name.startswith('unins000')}

    def kept(self):
        return sorted(path.name for path in (self.app / 'setup').glob('*.exe*'))

    def group(self):
        base = os.environ['ProgramData' if self.scope == '/ALLUSERS' else 'APPDATA']
        return Path(base) / START_MENU / self.title

    def go_back_link(self):
        return self.group() / f'{self.title} - go back.lnk'

    def uninstall(self, code=0):
        uninstaller = self.app / 'unins000.exe'
        if uninstaller.exists():
            done = subprocess.run([uninstaller, '/VERYSILENT', '/SUPPRESSMSGBOXES'], timeout=180)
            if done.returncode != code:
                raise AssertionError(f'uninstall: exit code {done.returncode}')
            if code == 0:
                wait_for('the uninstaller', lambda: not uninstaller.exists())
