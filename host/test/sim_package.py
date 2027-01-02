"""Firmware packages for vdev: its main, and its simulated aux, which no real package fits."""
import io
import json
from pathlib import Path
import sys
import tempfile
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import package_record
from ota_fixture import SIM_SPI_BOARD, aux_image, ota_fixture


def package(version, content, record):
    """(the record, the zip) of `content`, {role: bytes}. `record` makes the record from (version, files)."""
    with tempfile.TemporaryDirectory(prefix='drivelink-package-') as work:
        files = []
        for at, (role, data) in enumerate(content.items()):
            path = Path(work) / f'{role}.bin'
            path.write_bytes(data)
            files.append(package_record.file_entry(path, role, 0x10000 * (at + 1)))
    made = record(version, files)
    archive = io.BytesIO()
    with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as out:
        out.writestr('package.json', json.dumps(made))
        for role, data in content.items():
            out.writestr(f'{role}.bin', data)
    return made, archive.getvalue()


def main_package(version, info, size=200_000):
    image = ota_fixture(77, version, size, board_id=info['board_id'], hwcaps_hash=info['hwcaps_hash'])
    return package(version, {'app': bytes(image)}, lambda full, files: package_record.firmware(
        full, image='esp32s3', role='main', mcu_name='esp32s3', boards=['esp32s3_devkit'], methods=['serial_rom', 'ota'],
        description='A test image', files=files))


def aux_package(version, size=30_000, bus=None):
    def record(full, files):
        made = package_record.firmware(full, image='sim_spi', role='aux', mcu_name='esp32s3', boards=['esp32s3_aux_devkit_spi'],
                                       methods=['dfu', 'aux_update', 'aux_recover'], description='A test aux', files=files,
                                       bus=bus or {'type': 'spi'})
        made['target']['boards'] = [{'id': SIM_SPI_BOARD, 'name': 'sim_spi', 'title': "vdev's aux"}]
        return made
    return package(version, {'bootloader': aux_image(2500, '1.0.0', name='sim_boot_spi'), 'app': aux_image(size, version)}, record)
