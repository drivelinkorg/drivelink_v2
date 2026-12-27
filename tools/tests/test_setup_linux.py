"""Regression tests for Ubuntu setup without installing system packages."""

from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from threading import Thread
import unittest


SETUP = Path(__file__).resolve().parents[1] / 'setup_linux.sh'


@unittest.skipUnless(sys.platform == 'linux' and shutil.which('curl'), 'needs Linux and curl')
class SetupLinuxTest(unittest.TestCase):
    def test_ros_key_download_retries_http_503(self):
        requests = []
        payload = b'test key payload'

        class KeyServer(BaseHTTPRequestHandler):
            def do_GET(self):
                requests.append(self.path)
                self.send_response(503 if len(requests) == 1 else 200)
                self.end_headers()
                if len(requests) > 1:
                    self.wfile.write(payload)

            def log_message(self, *args):
                pass

        with tempfile.TemporaryDirectory() as folder, HTTPServer(('127.0.0.1', 0), KeyServer) as server:
            root = Path(folder)
            (root / 'etc').mkdir()
            (root / 'etc/os-release').write_text('VERSION_CODENAME=noble\n', encoding='utf-8')
            setup = SETUP.read_text(encoding='utf-8').replace('/etc/', './etc/')
            setup = setup.replace('/usr/share/keyrings/', './')
            setup = setup.replace('https://raw.githubusercontent.com/ros/rosdistro/master/ros.key',
                                  f'http://127.0.0.1:{server.server_port}/ros.key')
            (root / 'setup_linux.sh').write_text(setup, encoding='utf-8')
            for name, status in (('dpkg-query', 1), ('apt-get', 0)):
                stub = root / name
                stub.write_text(f'#!/bin/sh\nexit {status}\n', encoding='utf-8')
                stub.chmod(0o755)

            thread = Thread(target=server.serve_forever)
            thread.start()
            try:
                result = subprocess.run(['sh', '-c', '''
                    export TMPDIR="$PWD"
                    export PATH="$PWD:$PATH"
                    id() { echo 0; }
                    curl() { command curl -q --noproxy '*' "$@"; }
                    gpg() {
                        [ "$1" = --show-keys ] && cat "$3" > downloaded-key
                    }
                    set -- ros-deb
                    . ./setup_linux.sh
                '''], cwd=root, capture_output=True, text=True, timeout=20)
            finally:
                server.shutdown()
                thread.join()

            self.assertEqual(requests, ['/ros.key', '/ros.key'], result.stderr)
            self.assertEqual((root / 'downloaded-key').read_bytes(), payload)
            self.assertEqual(result.returncode, 1)
            self.assertIn('the downloaded ROS key is not', result.stderr)
