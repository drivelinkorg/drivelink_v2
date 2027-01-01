"""What the tests of the firmware packagers share."""
import hashlib
import json
from pathlib import Path
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import package_record

COMMIT = 'abc1234' + 33 * '0'
COMMON = {'package.json', 'README.txt', 'LICENSE.txt', 'NOTICE.txt', 'THIRD_PARTY_NOTICES.txt', 'SHA256SUMS'}


def check_package(test, folder, files, symbols):
    """A package folder holds `files` and the common ones, its SHA256SUMS, record and zip agree with them, and
    the ELF files ({name: bytes}) are in the symbols zip only. Returns the record."""
    expected = set(files) | COMMON
    test.assertEqual({path.name for path in folder.iterdir()}, expected)
    sums = dict(reversed(line.split('  ')) for line in (folder / 'SHA256SUMS').read_text(encoding='utf-8').splitlines())
    test.assertEqual(sums, {name: hashlib.sha256((folder / name).read_bytes()).hexdigest()
                            for name in expected - {'SHA256SUMS'}})
    with zipfile.ZipFile(folder.with_name(folder.name + '.zip')) as archive:
        test.assertEqual({name: archive.read(name) for name in archive.namelist()},
                         {name: (folder / name).read_bytes() for name in expected})
    name = folder.name.replace('drivelink-firmware-', 'drivelink-symbols-') + '.zip'
    with zipfile.ZipFile(folder.with_name(name)) as archive:
        test.assertEqual({name: archive.read(name) for name in archive.namelist()}, symbols)
    record = json.loads((folder / 'package.json').read_text(encoding='utf-8'))
    test.assertEqual(package_record.problems(record, folder), [])
    return record
