"""How often does the S3's ROM loader survive its first data in QEMU, without and with USB download switched off in the emulated eFuses?"""
import glob, os, shutil, socket, subprocess, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
QEMU = glob.glob(os.path.expanduser('~/.cache/drivelink/qemu-xtensa/*/qemu/bin/qemu-system-xtensa'))[0]
SYNC = b'\xc0\x00\x08\x24\x00\x00\x00\x00\x00\x07\x07\x12\x20' + b'\x55' * 32 + b'\xc0'
RUNS = 20
def one(usb_off):
    with tempfile.TemporaryDirectory(prefix='du1-') as t:
        flash, fuses = Path(t) / 'flash.bin', Path(t) / 'efuse.bin'; flash.write_bytes(b'\xff' * (4 << 20))
        data = bytearray(1024)
        if usb_off: data[16], data[19] = 0x10, 0x80     # bits 132 and 159
        fuses.write_bytes(data)
        with socket.socket() as s: s.bind(('127.0.0.1', 0)); port = s.getsockname()[1]
        p = subprocess.Popen([QEMU, '-display', 'none', '-monitor', 'none', '-machine', 'esp32s3', '-m', '8M',
            '-global', 'driver=ssi_psram,property=is_octal,value=true', '-global', 'driver=esp32s3.gpio,property=strap_mode,value=0x00',
            '-drive', f'file={fuses},if=none,format=raw,id=efuse', '-global', 'driver=nvram.esp32s3.efuse,property=drive,value=efuse',
            '-drive', f'file={flash},if=mtd,format=raw', '-serial', f'tcp:127.0.0.1:{port},server,nowait'],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            for _ in range(100):
                try: link = socket.create_connection(('127.0.0.1', port)); break
                except OSError: time.sleep(.05)
            link.settimeout(.3); time.sleep(1); out = b''
            for _ in range(8):
                link.sendall(SYNC)
                try:
                    while True: out += link.recv(4096)
                except TimeoutError: pass
            return usb_off, b'\xc0\x01\x08' in out, b'Guru' in out
        finally: p.kill(); p.wait()
with ThreadPoolExecutor(6) as pool: got = list(pool.map(one, [False, True] * RUNS))
for usb_off in (False, True):
    print('USB download off' if usb_off else 'eFuses empty    ', f'answers {sum(g[1] for g in got if g[0] == usb_off)}, crashes {sum(g[2] for g in got if g[0] == usb_off)}, of {RUNS}')
