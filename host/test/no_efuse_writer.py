"""No program of DriveLink contains code that can burn an eFuse of an ESP32.

    python no_efuse_writer.py --nm NM --flasher PROGRAM [PROGRAM ...]

An eFuse can't be written back. esp-serial-flasher can burn them, so vendor/ leaves those sources out. This looks for
their functions in the symbols of the built programs. The first program has to contain the flasher: otherwise the
symbols can't be read, and a pass would mean nothing.
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys

VENDORED = Path(__file__).resolve().parents[2] / 'vendor/esp_serial_flasher'
# The names of the library's eFuse API and of what it is made of, in 2.2.0: efuse_burn_block, esp_loader_efuse_commit,
# esp_loader_efuse_write_key, burn_block_once, efuse_clear_pgm_regs, ... `read_efuse_word` and `efuse_word_addr` only read.
WRITER = re.compile(r'esp_loader_efuse|efuse_?\w*(burn|write|commit|pgm|program)|(burn|write|program)_\w*(efuse|block_once)')
FLASHER = 'esp_loader_flash_start'


def writers(symbols):
    return sorted({name for name in symbols if WRITER.search(name)})


def symbols(nm, program):
    listed = subprocess.run([nm, program], capture_output=True, text=True, errors='replace', check=True).stdout
    return [line.split()[-1] for line in listed.splitlines() if line.strip()]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--nm', required=True)
    parser.add_argument('--flasher', required=True, nargs='+')
    args = parser.parse_args()
    # The check itself finds what it is for.
    known = ['esp_loader_efuse_commit', 'esp_loader_efuse_write_key', 'efuse_burn_block', 'burn_block_once', 'efuse_clear_pgm_regs']
    assert writers(known) == sorted(known), writers(known)
    assert not writers(['read_efuse_word', 'efuse_word_addr', 'esp_loader_write_register', FLASHER])

    assert not [path.name for path in VENDORED.rglob('*efuse*')], 'vendor/esp_serial_flasher has an eFuse source'
    for at, program in enumerate(filter(None, args.flasher)):  # CTest passes an empty one for a program that this build lacks
        found = symbols(args.nm, program)
        assert at or any(name.lstrip('_') == FLASHER for name in found), f'{program}: {FLASHER} is not in its symbols'
        assert not writers(found), f'{program} can burn eFuses: {", ".join(writers(found))}'
        print(f'{Path(program).name}: {len(found)} symbols, none that burns an eFuse')
    return 0


if __name__ == '__main__':
    sys.exit(main())
