"""One adapter for each aux controller that the runner takes into a run with a main: its images, its writer and how it
says what it runs (hw_tests/D-99). `bench.boards.PAIRS` names the pairs.

An aux keeps nothing that a run must give back: it has no saved layout, and it drives nothing until its main configures it.
So a run leaves the last image on it that it tested, and a recovery writes that image again.

The build members import the modules in `tools/` when they are called, as in `bench.boards`. Only the runner calls them.
"""
from __future__ import annotations

from contextlib import contextmanager
from dataclasses import asdict, dataclass
import hashlib
from pathlib import Path
import shutil
import time

from . import swd
from .aux_boot import NoBootLine, parse_boot_line, parse_handoff
from .console import capture
from .inventory import PortUnavailable


@dataclass(frozen=True)
class AuxImage:
    """An aux image in a run folder, and what the board says of itself when it runs it."""
    name: str  # as `bench_fw.py f411 --image` takes it
    transport: str
    i2c_hz: int | None
    version: str
    build_id: str  # the first 4 bytes of the GNU build ID
    elf_sha: str
    app_bytes: int
    files: tuple[tuple[str, str, str], ...]  # (file, address, SHA-256) in the order of the write

    def to_record(self):
        return asdict(self)

    @classmethod
    def from_record(cls, record):
        return cls(**dict(record, files=tuple(tuple(row) for row in record['files'])))

    def check_files(self, directory):
        """Refuse files that differ from those of the run."""
        for name, _, digest in self.files:
            path = Path(directory) / name
            if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
                raise ValueError(f'{path} is missing or differs from the file of the run')


class F411Aux:
    """The Black Pill with its own bootloader, app and image record, written over ST-Link."""
    kind = 'f411'
    title = 'F411'
    lock_env = 'DRIVELINK_F411_BENCH_LOCK'
    images = {'spi': 'spi', 'i2c': 'i2c'}  # bus -> image
    i2c_hz = {'i2c': 400_000, 'i2c_100khz': 100_000}
    boot_wait_s = 15  # a reset, the bootloader's check and the USB console that comes back
    listen_s = 2
    image_overhead_s = 30  # a build, a flash and the two checks of the boot line, as `Board.image_overhead_s`

    def locate(self, inventory_path, logfile):
        """Find the probe whose chip is the board of the bench file. Writes nothing. A declared motor supply refuses."""
        with self._probe(inventory_path, logfile):
            pass

    @contextmanager
    def _probe(self, inventory_path, logfile):
        with Path(logfile).open('a', encoding='utf-8') as log, \
                swd.open_probe(self.kind, inventory=inventory_path, command='hil.py', log=log) as probe:
            yield probe

    def build(self, directory, bus, logfile):
        """Build the image of this bus and copy what a flash writes into `directory`, a new folder of the run."""
        import bench_fw

        name = self.images[bus]
        mmap, source = bench_fw.f411_memory_map(), bench_fw.f411_build_dir(bench_fw.F411_FIRMWARE, image=name)
        with Path(logfile).open('w', encoding='utf-8') as log:
            for step in bench_fw.f411_build_steps(image=name):
                bench_fw.runner.run_step('hil', step, log, verbose=False)
        bench_fw.f411_check_app(mmap, source, 'off', name)
        directory.mkdir()
        files = []
        for path, address in bench_fw.f411_flash_files(mmap, source, name):
            copy = directory / path.name
            shutil.copyfile(path, copy)
            files.append((copy.name, address, hashlib.sha256(copy.read_bytes()).hexdigest()))
        app, build_id = bench_fw.f411_app_image(directory / bench_fw.F411_APP_BIN, name)
        return AuxImage(name=name, transport=bus, i2c_hz=self.i2c_hz.get(name), version=app.version.partition('+')[0],
                        build_id=build_id, elf_sha=app.elf_sha, app_bytes=app.path.stat().st_size, files=tuple(files))

    def write(self, inventory_path, directory, image, logfile):
        """Write the bootloader, the app and its record, each verified, and start them."""
        image.check_files(directory)
        with self._probe(inventory_path, logfile) as probe:
            probe.program([(Path(directory) / name, address) for name, address, _ in image.files])

    def reset(self, inventory_path, logfile):
        """A reset by software. It is no pin reset and no power-up (hw_tests/D-10)."""
        with self._probe(inventory_path, logfile) as probe:
            probe.reset()

    def read_boot(self, console, *, sleep=time.sleep):
        """What the board says of its last boot. It repeats the line each time its console opens."""
        deadline = time.monotonic() + self.boot_wait_s
        while True:
            try:
                raw = capture(console.resolve(), seconds=self.listen_s, dtr=True)
                return dict(parse_boot_line(raw), handoff=parse_handoff(raw))
            except (NoBootLine, PortUnavailable, OSError) as exc:  # the console drops with a reset and comes back
                if time.monotonic() >= deadline:
                    raise RuntimeError(f'the {self.title} says nothing of its boot: {exc}') from exc
            sleep(.2)

    def check_boot(self, image, boot):
        """Refuse a boot of anything but `image`, whole and passed on by the bootloader that came with it."""
        handoff = boot['handoff'] or {}
        wanted = dict(transport=image.transport, i2c_hz=image.i2c_hz, version=image.version, build_id=image.build_id,
                      link='started')
        found = {name: boot[name] for name in wanted}
        wanted.update(image_bytes=image.app_bytes, bootloader=image.version)
        found.update(image_bytes=handoff.get('image_bytes'), bootloader=handoff.get('bootloader'))
        wrong = [f'{name} {found[name]}, not {wanted[name]}' for name in wanted if found[name] != wanted[name]]
        if wrong:
            raise RuntimeError(f'the {self.title} does not run the {image.name} image of this run: {"; ".join(wrong)}')


AUXES = {aux.kind: aux for aux in (F411Aux(),)}


def aux_adapter(kind):
    try:
        return AUXES[kind]
    except KeyError:
        raise ValueError(f'the runner cannot flash an aux of the kind {kind!r} yet; it can: {", ".join(AUXES)}') from None
