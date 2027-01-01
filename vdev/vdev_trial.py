"""DU1 trial 4: an OTA into a slot whose firmware can't read the saved layout (patched vdev)."""
import json, os, re, subprocess, sys, tempfile, threading
from pathlib import Path
here = Path(__file__).parent / 'vdev'; sys.path.insert(0, sys.argv[1])
from ota_fixture import ota_fixture
def cli(end, *a, ok=True):
    d = subprocess.run([here / 'drivelink-cli.exe', '--endpoint', end, '--json', *a], capture_output=True, text=True, timeout=60)
    line = (d.stdout.strip().splitlines() or [d.stderr.strip()])[-1]
    print('$', ' '.join(Path(x).name for x in a), '-> exit', d.returncode); return json.loads(line)
with tempfile.TemporaryDirectory() as tmp:
    p = subprocess.Popen([here / 'drivelink-vdev.exe', '--state', tmp, '--port', '0'], stdout=subprocess.PIPE, text=True,
                         env={**os.environ, 'DU1_STATE': tmp, 'DRIVELINK_VDEV_NO_SYNC': '1'})
    try:
        end = re.search(r'tcp://\S+', p.stdout.readline())[0]; threading.Thread(target=p.stdout.read, daemon=True).start()
        def show(title):
            i = cli(end, 'info')['data']; n = cli(end, 'instances')['data']; s = cli(end, 'ota-status')['data']
            print(f'  {title}: slot {s["running_slot"]}, pending_confirm {s["pending_confirm"]}, name "{i["name"]}", flags {i["flags"]} '
                  f'(loaded {bool(i["flags"] & 4)}, layout_invalid {bool(i["flags"] & 2)}), {len(n)} instances'); return i
        def blobs(): print('   files:', [(str(f.relative_to(tmp)), f.read_bytes()[:1].hex()) for f in sorted(Path(tmp).rglob('*')) if f.is_file() and 'lay' in str(f).lower()], '(layout blobs, first byte = format)')
        show('factory'); cli(end, 'name', 'KeepMe'); print('  ', cli(end, 'add', '5', 'extra')); cli(end, 'save'); cli(end, 'reboot')
        info = show('saved, format 4')
        blobs()
        print('  ', {k: info[k] for k in info if 'board' in k or 'hwcaps' in k or 'platform' in k or 'mcu' in k})
        plat = info.get('platform', info)
        img = Path(tmp) / 'older.bin'
        img.write_bytes(ota_fixture(7, '0.3.1', 4096, board_id=plat['board_id'], hwcaps_hash=plat['hwcaps_hash']))
        r = cli(end, 'ota-upload', str(img)); print('   ota-upload:', json.dumps(r)[:600])
        show('after the downgrade'); print('   diag:', json.dumps(cli(end, 'diag-entries'))[:900])
        print('   rollback possible?', 'no: confirmed' if not cli(end, 'ota-status')['data']['pending_confirm'] else 'yes')
    finally: p.terminate(); p.wait()
