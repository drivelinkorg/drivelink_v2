"""DU1 trials in the pinned QEMU: qemu_trials.py flash-stub|flash-rom|cut|ota-confirm|ota-rollback|cut-... ..."""
import glob, json, os, re, signal, socket, subprocess, sys, tempfile, threading, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
W = Path.home() / 'du1'
QEMU = glob.glob(str(Path.home() / '.cache/drivelink/qemu-xtensa/*/qemu/bin/qemu-system-xtensa'))[0]
NEW, OLD, FLASHER = W / 'new/usr/bin/drivelink-cli', W / 'old/usr/bin/drivelink-cli', W / 'build/s3flash'

def parts(folder):
    d = json.loads((folder / 'flash_args.json').read_text())
    return sorted((int(a, 0), folder / f) for a, f in d['flash_files'].items()), int(d['flash_settings']['flash_size'][:-2]) << 20
def image(folder):
    found, size = parts(folder); flash = bytearray(b'\xff' * size)
    for a, f in found: b = f.read_bytes(); flash[a:a + len(b)] = b
    return bytes(flash)
def free_port():
    with socket.socket() as s: s.bind(('127.0.0.1', 0)); return s.getsockname()[1]

class Qemu:
    def __init__(self, flash, download, log):
        Path(log).write_bytes(b''); self.log = open(log, 'ab+')
        self.port = free_port()
        serial = f'tcp:127.0.0.1:{self.port},server,nowait'
        # Without this the ROM crashes in most starts: it also waits on USB, which QEMU doesn't have. Bits 132 and 159 of
        # the emulated eFuses switch USB download off. Only a file for QEMU: never on a board.
        fuses = bytearray(1024); fuses[16], fuses[19] = 0x10, 0x80; fuse_file = str(flash) + '.efuse'; Path(fuse_file).write_bytes(fuses)
        self.p = subprocess.Popen([QEMU, '-display', 'none', '-monitor', 'none', '-machine', 'esp32s3', '-m', '8M',
            '-global', 'driver=ssi_psram,property=is_octal,value=true', '-global',
            f'driver=esp32s3.gpio,property=strap_mode,value={"0x00" if download else "0x04"}',
            '-drive', f'file={flash},if=mtd,format=raw', '-serial', serial, *(['-drive', f'file={fuse_file},if=none,format=raw,id=efuse', '-global', 'driver=nvram.esp32s3.efuse,property=drive,value=efuse'] if download else [])], stdout=self.log, stderr=subprocess.STDOUT,
            stdin=subprocess.DEVNULL, start_new_session=True)
        self.end = f'tcp://127.0.0.1:{self.port}'
        if download: self.end = f'tcp:{self.port}'; time.sleep(1)
    def __enter__(self): return self
    def __exit__(self, *a):
        self.p.send_signal(signal.SIGTERM)
        try: self.p.wait(5)
        except subprocess.TimeoutExpired: self.p.kill(); self.p.wait()

def run(say, argv, limit=120, show=True):
    t = time.time()
    try: d = subprocess.run([str(a) for a in argv], capture_output=True, text=True, timeout=limit, errors='replace')
    except subprocess.TimeoutExpired: say(f'$ {Path(argv[0]).parts[4]} {" ".join(map(str, argv[3:]))[:90]} -> TIME LIMIT'); return None
    if show:
        say(f'$ {"/".join(Path(argv[0]).parts[4:5])} {" ".join(Path(str(a)).name if "/home" in str(a) else str(a) for a in argv[1:])[:150]} -> exit {d.returncode}, {time.time() - t:.1f} s')
        for line in (d.stdout + d.stderr).strip().splitlines()[-14:]: say('   ' + line[:420])
    return d
def up(say, cli, end, limit=40):
    """Wait for an answer, then print info once."""
    stop = time.time() + limit
    while time.time() < stop:
        d = run(say, [cli, '--endpoint', end, '--json', 'info'], 15, show=False)
        if d and d.returncode == 0:
            r = json.loads(d.stdout.splitlines()[0]); r = r.get('result', r.get('data', r))
            say('   info: ' + json.dumps({k: r[k] for k in r if k in ('protocol_version', 'firmware_version', 'version', 'build_id', 'flags', 'reset_reason', 'image', 'name', 'device_name')} if isinstance(r, dict) else r)[:400]); return r
        time.sleep(.3)
    say('   no answer: ' + ((d.stdout + d.stderr).strip()[-300:] if d else 'time limit')); return None

def same(flash, folder, say):
    data = Path(flash).read_bytes()
    for a, f in parts(folder)[0]: say(f'   flash at {a:#x}: {"equal to" if data[a:a + f.stat().st_size] == f.read_bytes() else "DIFFERS from"} {f.name}')

def flash_args(folder): return [x for a, f in parts(folder)[0] for x in (hex(a), f)]
def trial_flash(say, tmp, rom):
    flash, log = tmp / 'flash.bin', tmp / 'qemu.txt'; flash.write_bytes(b'\xff' * (4 << 20)); how = ['--baud', '921600'] + (['--rom'] if rom else [])
    with Qemu(flash, True, log) as q: run(say, [FLASHER, q.end, *how, *flash_args(W / 'fw/new')], 300)
    same(flash, W / 'fw/new', say)
    with Qemu(flash, False, log) as q:
        up(say, NEW, q.end); run(say, [NEW, '--endpoint', q.end, 'name', 'KeepMe']); run(say, [NEW, '--endpoint', q.end, 'save'])
    say('-- the same parts again: are the settings kept?')
    with Qemu(flash, True, log) as q: run(say, [FLASHER, q.end, *how, *flash_args(W / 'fw/new')], 300, show=False)
    with Qemu(flash, False, log) as q: run(say, [NEW, '--endpoint', q.end, 'name']) if up(say, NEW, q.end) is not None else None
    say('-- full erase, then the parts')
    with Qemu(flash, True, log) as q: run(say, [FLASHER, q.end, *how, '--erase', *flash_args(W / 'fw/new')], 300)
    with Qemu(flash, False, log) as q: run(say, [NEW, '--endpoint', q.end, 'name']) if up(say, NEW, q.end) is not None else None
def trial_cut(say, tmp, where, after):
    """Cut a part after some bytes (ROM loader, 1 KB blocks), look whether it boots, and write everything again."""
    flash, log = tmp / 'flash.bin', tmp / 'qemu.txt'; flash.write_bytes(image(W / 'fw/new')); how = ['--rom', '--baud', '921600']
    with Qemu(flash, True, log) as q: d = run(say, [FLASHER, q.end, *how, '--cut', where, hex(after), *flash_args(W / 'fw/new')], 300, show=False); say('   ' + d.stdout.strip().splitlines()[-1])
    with Qemu(flash, False, log) as q: up(say, NEW, q.end, 8)
    with Qemu(flash, True, log) as q: d = run(say, [FLASHER, q.end, *how, *flash_args(W / 'fw/new')], 300, show=False); say(f'   again: exit {d.returncode}')
    with Qemu(flash, False, log) as q: up(say, NEW, q.end)
CUTS = {'cut-bootloader': ('0x0', 0x1000), 'cut-table': ('0x8000', 0x0), 'cut-table-half': ('0x8000', 0x400), 'cut-otadata': ('0xf000', 0x1000), 'cut-app': ('0x20000', 0x40000)}
def trial_ota(say, tmp, confirm):
    flash, log = tmp / 'flash.bin', tmp / 'qemu.txt'; flash.write_bytes(image(W / 'fw/old'))
    with Qemu(flash, False, log) as q:
        up(say, OLD, q.end); run(say, [NEW, '--endpoint', q.end, 'info'])
        run(say, [OLD, '--endpoint', q.end, 'name', 'KeepMe']); run(say, [OLD, '--endpoint', q.end, 'save'])
        run(say, [OLD, '--endpoint', q.end, 'ota-upload', W / 'fw/new/drivelink-app.bin'], 600)
        up(say, NEW, q.end); run(say, [NEW, '--endpoint', q.end, '--json', 'ota-status']); run(say, [NEW, '--endpoint', q.end, 'name'])
        if confirm: run(say, [NEW, '--endpoint', q.end, 'ota-confirm'])
        run(say, [NEW, '--endpoint', q.end, 'reboot'])
        cli = NEW if confirm else OLD
        up(say, cli, q.end); run(say, [cli, '--endpoint', q.end, '--json', 'ota-status']); run(say, [cli, '--endpoint', q.end, 'name'])
TRIALS = {'flash-stub': lambda s, t: trial_flash(s, t, False), 'flash-rom': lambda s, t: trial_flash(s, t, True), **{n: (lambda s, t, c=c: trial_cut(s, t, *c)) for n, c in CUTS.items()},
          'ota-confirm': lambda s, t: trial_ota(s, t, True), 'ota-rollback': lambda s, t: trial_ota(s, t, False)}
def one(name):
    out = []; t = time.time()
    with tempfile.TemporaryDirectory(prefix='du1-') as tmp:
        try: TRIALS[name](out.append, Path(tmp))
        except Exception as e: out.append(f'TRIAL BROKE: {type(e).__name__}: {e}')
        (W / f'{name}.qemu.txt').write_bytes((Path(tmp) / 'qemu.txt').read_bytes() if (Path(tmp) / 'qemu.txt').exists() else b'')
    return f'===== {name} ({time.time() - t:.0f} s)\n' + '\n'.join(out)
with ThreadPoolExecutor(5) as pool:
    for text in pool.map(one, sys.argv[1:]): print(text, flush=True)
