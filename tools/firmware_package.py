"""What the firmware packagers share: the folder, the zip, the symbols and the record of one image's package.

    drivelink-firmware-<version>-<image>/      the files with package.json, the notices and SHA256SUMS
    drivelink-firmware-<version>-<image>.zip   the same files without the folder: the release asset
    drivelink-symbols-<version>-<image>.zip    the ELF files, for decoding a crash (distribution/D-29)

Used by package_fw.py (ESP32-S3), package_h723.py and package_f411.py. Standard library only.
"""
import hashlib
from pathlib import Path
import re
import shutil
import sys
import zipfile

import package_record
from package_common import Failure, Unavailable, say
from stamp_h723_descriptor import FIELDS, FORMAT, IMAGE, MAGIC, SCAN, SIZE, VERSION

ROOT = Path(__file__).resolve().parents[1]
LICENCES = (('LICENSE', 'LICENSE.txt'), ('NOTICE', 'NOTICE.txt'))


def package_name(full, image):
    """drivelink-firmware-<full version>-<the image's name>."""
    return f'drivelink-firmware-{full}-{image}'


def symbols_name(full, image):
    return f'drivelink-symbols-{full}-{image}.zip'


def write_zip(files, path):
    """The files in a zip, without their folders."""
    path.unlink(missing_ok=True)
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as archive:
        for file, name in files:
            archive.write(file, name)


def run_packager(name, work):
    """Run `work` and turn its errors into the packagers' exit codes: 0 ok, 1 failure, 2 missing prerequisite."""
    try:
        work()
    except Unavailable as error:
        print(f'{name}: unavailable: {error}', file=sys.stderr)
        return 2
    except (Failure, OSError, ValueError) as error:
        print(f'{name}: failed: {error}', file=sys.stderr)
        return 1
    return 0


class Package:
    """One image's package. Creating it removes what an earlier run left; `finish` writes the rest."""

    def __init__(self, out_root, full, image):
        self.full, self.image = full, image
        self.folder = Path(out_root) / package_name(full, image)
        self.zip = self.folder.with_name(self.folder.name + '.zip')
        self.symbols = self.folder.with_name(symbols_name(full, image))
        self.entries, self.elfs = [], []
        shutil.rmtree(self.folder, ignore_errors=True)
        self.zip.unlink(missing_ok=True)
        self.symbols.unlink(missing_ok=True)
        self.folder.mkdir(parents=True)

    def add(self, source, name, role, address):
        """A file that is written to the board: a path, or its bytes."""
        target = self.folder / name
        if isinstance(source, bytes):
            target.write_bytes(source)
        elif Path(source) != target:
            shutil.copyfile(source, target)
        self.entries.append(package_record.file_entry(target, role, address))

    def text(self, name, text):
        (self.folder / name).write_text(text.replace('\r\n', '\n'), encoding='utf-8', newline='\n')

    def add_symbols(self, elf, name):
        self.elfs.append((Path(elf), name))

    def finish(self, notices, **record):
        """The notices, the record (`package_record.firmware`'s arguments), SHA256SUMS and both zips."""
        for source, name in LICENCES:
            self.text(name, (ROOT / source).read_text(encoding='utf-8'))
        self.text('THIRD_PARTY_NOTICES.txt', Path(notices).read_text(encoding='utf-8'))
        package_record.write(package_record.firmware(self.full, image=self.image, files=self.entries, **record),
                             self.folder / package_record.NAME, self.folder)
        files = sorted(path for path in self.folder.iterdir() if path.is_file())
        self.text('SHA256SUMS', ''.join(f'{hashlib.sha256(path.read_bytes()).hexdigest()}  {path.name}\n'
                                        for path in files))
        write_zip([(path, path.name) for path in sorted([*files, self.folder / 'SHA256SUMS'])], self.zip)
        write_zip(self.elfs, self.symbols)
        say(f'package: {self.folder} and .zip ({len(files) + 1} files, {self.zip.stat().st_size / 1048576:.2f} MiB), '
            f'symbols: {self.symbols.name} ({self.symbols.stat().st_size / 1048576:.2f} MiB)')
        return self.folder


def stm32_app(image, elf, full, *, mcu, board, name, what='app'):
    """Check a stamped STM32 image: one descriptor that names `mcu`, `board` (their registry IDs) and the
    image `name`, this checkout's version and the SHA-256 of `elf`."""
    prefix = image[:SCAN]
    offset = prefix.find(MAGIC)
    if offset < 0 or prefix.find(MAGIC, offset + 1) >= 0 or len(prefix) < offset + SIZE:
        raise Failure(f'expected one DriveLink app descriptor in the first {SCAN} bytes of the {what}')
    desc = prefix[offset:offset + SIZE]
    if desc[8:12] != bytes((FORMAT, mcu)) + board.to_bytes(2, 'little'):
        raise Failure(f'the {what} descriptor does not name MCU {mcu} and board {board}')
    if desc[IMAGE] != name.encode().ljust(IMAGE.stop - IMAGE.start, b'\0'):
        raise Failure(f'the {what} descriptor does not name the {name} image')
    text = desc[VERSION]
    if not text[0] or text[-1]:
        raise Failure(f'the {what} descriptor has a missing or unterminated version')
    digest = hashlib.sha256(elf).digest()
    if desc[FIELDS] != digest[:8] + digest:
        raise Failure(f'the {what} descriptor and the {what} ELF SHA-256 disagree; rebuild the {what}')
    found = text.split(b'\0', 1)[0].decode('utf-8')
    if found != full:
        raise Failure(f'the {what} reports {found!r} but this checkout is {full!r}; reconfigure and rebuild')


def check_mode(binary, mode):
    """Refuse a bench image or a stale build: the build-mode record beside `binary` must say `mode` for its bytes."""
    record = binary.with_name(binary.name + '.mode')
    expected = [mode, hashlib.sha256(binary.read_bytes()).hexdigest()]
    if not record.is_file() or record.read_text(encoding='utf-8').splitlines() != expected:
        raise Failure(f'{binary.parent} does not hold the normal app (bench startup test or stale build); '
                      'rebuild it with the bench startup option off')


# The IDs that pid.codes reserves for private testing (1209:0001 to 1209:0010). A device that is
# distributed must not use them. cmake/DriveLinkUsbIdentity.cmake has the same rule for a release build.
def usb_reason(header):
    """Why a package with this USB identity must stay out of the public channels, or None."""
    text = Path(header).read_text(encoding='utf-8')
    found = [re.search(rf'^#define DRIVELINK_USB_{name} 0x([0-9a-fA-F]+)$', text, re.MULTILINE)
             for name in ('VID', 'PID')]
    if None in found:
        raise Failure(f'{header}: no USB VID and PID')
    vid, pid = (int(match[1], 16) for match in found)
    if vid == 0x1209 and 0x0001 <= pid <= 0x0010:
        return f'USB ID {vid:04x}:{pid:04x} is reserved for private testing (pid.codes)'
    return None
