"""The aux of a pair in a run of `tools/hil.py`: its lock, its image, its recovery record and its check (hw_tests/D-99).

The record is written just before the first write to the aux and goes when the aux says on its console that it runs the
image the record names. So a killed run leaves one for each board that it may have changed, and `recover` takes the
main first: an aux does nothing that its main doesn't tell it.
"""
from __future__ import annotations

from contextlib import contextmanager
from pathlib import Path
import subprocess
import sys

from validation import config

from bench import read_json, write_json
from bench.auxes import AuxImage, aux_adapter
from bench.boards import PAIRS
from bench.inventory import read_bench
from bench.lock import BenchLock, board_lock_path, recovery_path, require_recovered
from bench.runner import wait_for_child

HIL_PY = config.ROOT / 'tools' / 'hil.py'


class AuxSide:
    """The aux in one run of a pair. `run` is the Run of its main."""

    def __init__(self, run):
        self.run, self.pair = run, PAIRS[run.target]
        self.adapter = aux_adapter(self.pair.aux)
        self.folder = run.directory / f'aux-{self.pair.aux}'  # what a flash writes
        self.log = run.directory / 'aux-flash.log'
        self.lock = self.main_lock = self.board = self.inventory = self.image = self.guard = None

    @contextmanager
    def taken(self, main_lock, inventory, port):
        """Hold the aux's lock, after the main's and before the fixture's, and find the aux on a probe."""
        self.inventory, self.board = inventory, inventory.aux_of(self.pair.aux)
        # The main's token: the cases reach both boards with it.
        lock = BenchLock(board_lock_path(self.pair.aux), command=main_lock.info.command, token=main_lock.info.token)
        with lock:
            require_recovered(lock.path, self.pair.aux)
            self.lock, self.main_lock = lock, main_lock
            self.adapter.locate(inventory.path, self.log)
            self.run.report['boards']['aux'] = dict(kind=self.board.kind, name=self.board.name,
                                                    device_id=self.board.device_id, port=port, images=[])
            yield self

    def build(self, begin):
        name = self.adapter.images[self.pair.bus]
        begin(f'aux-{name}', f'Building the {name} image of the {self.adapter.title}')
        self.image = self.adapter.build(self.folder, self.pair.bus, self.run.directory / f'build-aux-{name}.log')

    def flash(self):
        """Write the image that was built, in full and always: then the record says what is on the aux."""
        self.run.phase('flash', f'Writing the {self.image.name} image to the {self.adapter.title}', f'aux-{self.image.name}')
        command = [sys.executable, str(HIL_PY), 'recover', self.pair.aux, '--lock-path', str(self.lock.path)]
        self.guard = recovery_path(self.lock.path, self.pair.aux)
        write_json(self.guard, dict(
            run=str(self.run.directory.resolve()), inventory=str(self.inventory.path), kind=self.board.kind,
            board=self.board.name, device_id=self.board.device_id, folder=self.folder.name, image=self.image.to_record(),
            main=dict(kind=self.pair.main, lock=str(self.main_lock.path)),
            command=subprocess.list2cmdline(command)))
        self.adapter.write(self.inventory.path, self.folder, self.image, self.log)
        boot = self.verify()
        self.run.report['boards']['aux']['images'].append(dict(
            mode=self.image.name, elf_sha=self.image.elf_sha, version=self.image.version, flashed=True, via='swd', boot=boot))

    def verify(self):
        boot = self.adapter.read_boot(self.board.console)
        self.adapter.check_boot(self.image, boot)
        return boot

    def check(self):
        """After the restore of the main: the aux keeps its image, and the record goes when it runs that one."""
        if not self.touched:
            return
        try:
            self.verify()
        except Exception as exc:
            self.run.error(exc)
            self.retain()
        except BaseException:
            self.run.error(f'check of the {self.adapter.title} interrupted')
            self.retain()
            raise
        else:
            self.run.report['restore']['aux_verified'] = True
            self.guard.unlink()

    @property
    def touched(self):
        """Whether the run may have written the aux: from its record on."""
        return self.guard is not None and self.guard.exists()

    def retain(self):
        """Say that the aux keeps its record, and how to recover it."""
        if self.touched:
            command = read_json(self.guard)['command']
            self.run.report['restore'].update(aux_verified=False, aux_recovery=command)
            self.run.note(f'Recovery record retained at {self.guard}. Run {command}')


def recover(kind, lock_path=None):
    """Write the image that the record names again, and say what was verified. The main comes first."""
    adapter = aux_adapter(kind)
    main = read_json(recovery_path(board_lock_path(kind, lock_path), kind))['main']
    with BenchLock(Path(main['lock'])) as main_lock, BenchLock(board_lock_path(kind, lock_path)) as lock:
        guard = recovery_path(lock.path, kind)
        record = read_json(guard)  # as it is now that nothing else can change it
        pending = recovery_path(main_lock.path, main['kind'])
        if pending.exists():
            raise RuntimeError(f"the {main['kind']} of this run is not recovered yet and comes first, so the {kind} was not "
                               f"written. Run {read_json(pending)['command']}")
        directory = Path(record['run'])
        if not directory.is_dir():
            raise ValueError(f'the run folder {directory} is gone, and the recovery record at {guard} needs its firmware; '
                             'put the folder back')
        wait_for_child(directory)
        board = read_bench(record['inventory']).auxes.get(record['board'])
        if board is None or (board.kind, board.device_id) != (kind, record['device_id']):
            raise ValueError(f"the bench file {record['inventory']} no longer has the {kind} {record['device_id']} as "
                             f"{record['board']!r}")
        image = AuxImage.from_record(record['image'])
        adapter.write(record['inventory'], directory / record['folder'], image, directory / 'recovery-aux-flash.log')
        boot = adapter.read_boot(board.console)
        adapter.check_boot(image, boot)
        write_json(directory / 'recovery-aux-result.json', dict(image=record['image'], boot=boot))
        guard.unlink()
    return f'Wrote the {image.name} image of the run again and verified that it runs.'
