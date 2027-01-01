"""The `aux boot` line of the F411's console: which image runs, and how the boot that started it went."""
import re

LINE = re.compile(r'aux boot board=(?P<board>\S+) transport=(?P<transport>\w+) node_id=0x(?P<node_id>[0-9a-f]+) '
                  r'straps=0x(?P<straps>[0-9a-f]+)(?: i2c_hz=(?P<i2c_hz>\d+))? session=0x(?P<session>[0-9a-f]+) '
                  r'version=(?P<version>\S+) build_id=(?P<build_id>[0-9a-f]+) link=(?P<link>\w+)')
# The bootloader's handoff at its end (aux_controller/D-29): the raw RCC_CSR of the boot that checked the app, how it came
# (the reset window, a hold, an install), the SHA-256 check's time and size, and the bootloader's version.
HANDOFF = re.compile(r' boot_csr=0x([0-9a-f]{8}) window=([01]) requested=([01]) installed=([01]) sha_us=(\d+) '
                     r'image_bytes=(\d+) bootloader=(\d+\.\d+\.\d+)')


class NoBootLine(RuntimeError):
    """The console sent no whole boot line."""


def _last_line(raw):
    found = [match for row in raw.splitlines() if (match := LINE.match(row))]
    if not found:
        raise NoBootLine('the aux console capture lacks the aux boot line')
    return found[-1]


def parse_boot_line(raw):
    """The fields of the last boot line but the handoff. `i2c_hz` is None on SPI."""
    found = _last_line(raw).groupdict()
    return {**found, 'i2c_hz': int(found['i2c_hz']) if found['i2c_hz'] else None,
            **{name: int(found[name], 16) for name in ('node_id', 'straps', 'session')}}


def parse_handoff(raw):
    """The bootloader's handoff on the last boot line, or None when it reports bootloader=none."""
    row = _last_line(raw).string
    match = HANDOFF.search(row)
    if match is None:
        if ' bootloader=none' in row:
            return None
        raise NoBootLine('the aux boot line lacks the bootloader handoff')
    csr, window, requested, installed, sha_us, size, version = match.groups()
    return dict(rcc_csr=int(csr, 16), window=window == '1', requested=requested == '1', installed=installed == '1',
                sha_us=int(sha_us), image_bytes=int(size), bootloader=version)
