#!/usr/bin/env python3
"""Run the real STM32H723 loader and app in Renode, driven by the real CLI over the UART link: the check `renode-h723`.

    python3 tools/renode_h723.py --cli PATH --seed PATH                       # every scenario
    python3 tools/renode_h723.py --cli PATH --seed PATH --only install rollback
    python3 tools/renode_h723.py --models                                     # each rule of the models, without firmware
    python3 tools/renode_h723.py --check                                      # only whether this system can run them

    install        image B is uploaded, installed, confirmed, and stays over a reset
    rollback       B isn't confirmed: one pin reset brings A back
    install-cut    a pin reset at three points of B's installation: the next boot resumes it
    rollback-cut   the same at two points of the rollback
    crash-update   the update to an image that faults ends with A back
    hang-update    the update to an image that hangs ends with A back, through the watchdog
    crash-hold     an image that faults, written as the app: the loader holds on 7 blinks after three starts
    hang-hold      an image that hangs: 8 blinks

A is the normal image, B the variant (DRIVELINK_H723_BENCH_STARTUP), all as `fw-h723` left them in the target's build
folder. `--seed` is the program h723_kv_seed of firmware/test/native: it writes the settings that make the UART the
confirmed link. The program's version and hash are in tools/renode_h723.json: the first run downloads it to
~/.cache/drivelink/renode, and no other Renode is ever started. Our own models are in tools/renode_h723/.

Each scenario gets its own Renode, with its own flash and NOR. No scenario is repeated. Of a failed one, Renode's output,
the trace of the models and the CLI's calls stay in build/renode-h723/<scenario>/. How to read them, and what a pass
doesn't show, is in docs/renode.md. Linux on x86-64 only; on Windows, `validate.py --only renode-h723` runs it in WSL.

Exit 0 when every scenario passed, 1 when one failed, 2 when something is missing.
"""
import contextlib
import dataclasses
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time

import bench_fw
import emulator_run
from emulator_run import POLL_S, Failed, Missing, last_line, reserved_port, started
from pinned_download import install
import renode_h723_rules

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'host/test'))
from bench import h723_led

PINS = Path(__file__).resolve().with_name('renode_h723.json')
MODELS = Path(__file__).resolve().with_name('renode_h723')
OUT = ROOT / 'build/renode-h723'
MODEL_LINES = 1200          # the most that our own models may have (simulation/D-106)
JOBS = max(1, min(4, (os.cpu_count() or 2) // 2))   # each scenario keeps up to two CPUs busy: Renode, and the CLI

FLASH_BASE, SECTOR, FLASH_WORD = 0x08000000, 128 * 1024, 32
START_LIMIT_S = 120         # until Renode has compiled the models; about 5 s
COMMAND_LIMIT_S = 60        # for a command to Renode that doesn't run the board
RUN_LIMIT_S = 600           # for one that does
APP_LIMIT_S = 300           # until the app answers, also after an installation; that takes about 20 s
CLI_LIMIT_S = 600           # for one call of the CLI; an upload with its installation takes about 45 s
CORE_SOURCE, OTA_LOADER_RESUMED = 4, 265    # the diagnostic of an update that the loader resumed
SLOT_A, SLOT_B = 0, 1
LOST_CONNECTION = 3         # the CLI's exit code
BAUD = 921600
# The board's values (plans/simulation/phase-sim14.md), in seconds: the loader's holds after one pin reset, counted from
# the end of the DFU pattern, and the period of each blink code. Only the watchdog and SysTick make these times.
RETRY_S = {'fault': 4.1, 'hang': 12.7}
PERIOD_S = {7: 3.2, 8: 3.5}
HANG_OFF_S = 12.9
TOLERANCE = 0.10


class NoVerdict(Failed):
    """The run says nothing about the firmware: Renode, a model or this runner is at fault."""

    def __init__(self, text):
        super().__init__(f'no verdict: {text}')


# --- What a run needs ----------------------------------------------------------

def check_system():
    """Raise Missing with what this system lacks, without the pinned Renode."""
    if (platform.system(), platform.machine()) != ('Linux', 'x86_64'):
        raise Missing(f'the pinned Renode is for Linux on x86-64, not {platform.system()} on {platform.machine()}; on '
                      'Windows run python tools/validate.py --only renode-h723, which uses WSL')


def program(home=None):
    """The pinned Renode, downloaded when it isn't there."""
    pin = json.loads(PINS.read_text(encoding='utf-8'))
    folder = (home or Path.home()) / '.cache/drivelink/renode' / pin['version']

    def unpack(archive, out):
        with tarfile.open(archive) as tar:
            tar.extractall(out, filter='data')
    return install(folder / f'renode_{pin["version"]}-portable/renode', folder, unpack, pin['url'], pin['sha256'],
                   'tools/renode_h723.json')


def model_lines(folder=MODELS):
    """{file: its lines without blank ones and comments}."""
    counts = {}
    for path in sorted(folder.iterdir()):
        lines = [line.strip() for line in path.read_text(encoding='utf-8').splitlines()]
        counts[path.name] = sum(bool(line) and not line.startswith(('//', '#')) for line in lines)
    return counts


@dataclasses.dataclass(frozen=True)
class Images:
    loader: bytes
    apps: dict          # {name: bench_fw.AppImage} of A ('off'), B ('variant'), 'fault' and 'hang'
    seed: bytes         # the NOR's `kv` region
    kv_offset: int

    def slot(self, name):
        """What the whole app slot holds with this image in it: erased flash follows it."""
        data = self.apps[name].path.read_bytes()
        return data.ljust(self.slot_bytes, b'\xff')

    slot_bytes: int = 7 * SECTOR


def read_images(seed_program, firmware=None):
    """The loader and the four apps as the build left them, and the seed that `seed_program` writes."""
    firmware = firmware or bench_fw.H723_FIRMWARE
    memory = bench_fw.h723_memory_map(firmware)
    apps = {}
    try:
        for name in ('off', 'variant', 'fault', 'hang'):
            build = bench_fw.h723_build_dir(firmware, name)
            args = bench_fw.SimpleNamespace(app_only=name != 'off', loader_only=False, startup_test=name)
            bench_fw.check_h723_binaries(args, memory, build)
            apps[name] = bench_fw.h723_app_image(build / 'drivelink_h723_app.bin')
        loader = (bench_fw.h723_build_dir(firmware, 'off') / 'drivelink_h723_loader.bin').read_bytes()
    except (OSError, ValueError) as error:
        raise Missing(f'{error}: run python tools/validate.py --only fw-h723 --force') from None
    kv = memory['nor']['regions']['kv']
    with tempfile.TemporaryDirectory(prefix='drivelink-renode-seed-') as scratch:
        file = Path(scratch) / 'kv.bin'
        try:
            done = subprocess.run([seed_program, file], capture_output=True, text=True, errors='replace', timeout=60)
        except (OSError, subprocess.TimeoutExpired) as error:
            raise Missing(f'the seed program: {error}') from None
        if done.returncode:
            raise Missing(f'{seed_program}: {done.stderr.strip() or f"it ended with {done.returncode}"}')
        seed = file.read_bytes()
    if len(seed) != kv['size_bytes']:
        raise Missing(f'{seed_program} wrote {len(seed)} bytes, not the {kv["size_bytes"]} of the kv region')
    return Images(loader, apps, seed, int(kv['offset'], 0), memory['flash']['app']['size_bytes'])


# --- One Renode ----------------------------------------------------------------

@dataclasses.dataclass(frozen=True)
class Event:
    """A line of the models' trace, in emulated time."""
    us: int
    kind: str
    text: str


def monitor_path(path):
    """A path as Renode's monitor takes it."""
    return '@' + str(path).replace(' ', '\\ ')


class Renode:
    """The emulated board. Commands go to Renode's monitor, one at a time."""

    # What Renode says of a command that failed.
    REFUSED = re.compile(r'There was an error executing command.*|No such command or device.*|Errors during compilation.*'
                         r'|Could not compile.*|.*[Uu]nhandled exception.*|Parameters did not match.*', re.MULTILINE)
    # What the log says of an access that no model answers, of an error inside Renode, and of a broken rule.
    TROUBLE = re.compile(r'\[ERROR\] (.*)|\[WARNING\] (sysbus: .*non existing peripheral.*)')

    def __init__(self, run, process, output, scratch):
        self.run, self.process, self.output, self.scratch = run, process, output, scratch
        self.trace_file, self.log_file = output.with_name('trace.txt'), output.with_name('log.txt')
        self.sent = 0

    def text(self):
        return self.output.read_text(encoding='utf-8', errors='replace')

    def command(self, line, limit_s=COMMAND_LIMIT_S):
        """Run one command and return what Renode printed for it."""
        self.sent += 1
        begin, end = f'begin {self.sent}', f'end {self.sent}'
        if self.process.poll() is None:
            with contextlib.suppress(OSError):      # it ended meanwhile: the loop below says so
                self.process.stdin.write(f'echo "{begin}"\n{line}\necho "{end}"\n'.encode())
                self.process.stdin.flush()
        deadline = time.monotonic() + limit_s
        while True:
            ended = self.process.poll() is not None
            text = self.text()
            found = re.search(rf'^{begin}\s*$(.*?)^{end}\s*$', text, re.MULTILINE | re.DOTALL)
            if found:
                refused = self.REFUSED.search(found[1])
                if refused:
                    raise NoVerdict(f'Renode: `{line}`: {refused[0].strip()}')
                return found[1]
            if ended:
                raise NoVerdict(f'Renode ended with {self.process.returncode}: {last_line(self.output)}')
            if time.monotonic() >= deadline:
                raise NoVerdict(f'Renode did not finish `{line}` within {limit_s} s')
            if self.run.stopping.wait(.02):
                raise emulator_run.Stopped

    def run_for(self, seconds):
        """Let the board run for this emulated time."""
        self.command(f'emulation RunFor "{seconds}"', RUN_LIMIT_S)

    def word(self, address):
        """A word of the board's memory, read past the CPU."""
        return int(re.search(r'^0x([0-9A-F]+)$', self.command(f'sysbus ReadDoubleWord {address:#x}'), re.MULTILINE)[1], 16)

    def events(self, *kinds, after_us=0):
        lines = (line.split(' ', 2) for line in self.trace_file.read_text(encoding='utf-8').splitlines(True) if line.endswith('\n'))
        return [Event(int(us), kind, text.rstrip()) for us, kind, text in lines if kind in kinds and int(us) >= after_us]

    def led(self, after_us=0, until_us=None):
        """The patterns that the LED showed, as the bench decodes them from its samples."""
        edges, samples, level = self.events('led'), [], 0
        until_us = until_us or (edges[-1].us if edges else 0)
        edge = iter([*edges, None])
        following = next(edge)
        for us in range(0, until_us + 1, 5000):
            while following and following.us <= us:
                level, following = int(following.text), next(edge)
            if us >= after_us:
                samples.append((us, level))
        return h723_led.decode(samples)

    def file(self, name):
        return self.scratch / name

    def save(self, name):
        """Keep the flash and the NOR as they are now, for `load`."""
        for chip in ('flash', 'nor'):
            self.command(f'{chip} Save "{self.file(f"{name}.{chip}")}"')

    def load(self, name):
        for chip in ('flash', 'nor'):
            self.command(f'{chip} Load "{self.file(f"{name}.{chip}")}" 0')

    @contextlib.contextmanager
    def saving_at_reset(self, name):
        """Keep the flash and the NOR as the next reset finds them, before the loader runs."""
        def after_reset(commands):
            # Renode runs this macro after each reset; h723.resc has the one without our commands.
            script = self.file('reset.resc')
            script.write_text('\n'.join(('macro reset', '"""', 'cpu VectorTableOffset 0x08000000', *commands, '"""', '')),
                              encoding='utf-8')
            self.command(f'include {monitor_path(script)}')
        saved = f'saved {name}'
        after_reset([*(f'{chip} Save "{self.file(f"{name}.{chip}")}"' for chip in ('flash', 'nor')), f'log "{saved}"'])
        yield
        self.command('pause')
        self.catch_up()
        require(saved in self.log_file.read_text(encoding='utf-8', errors='replace'), f'{saved}: Renode did not say so', NoVerdict)
        after_reset([])

    def trouble(self):
        """The errors of the log and the accesses without a model, with a broken rule as `bench: breach`, in their order."""
        log = self.log_file.read_text(encoding='utf-8', errors='replace') if self.log_file.exists() else ''
        return [error or lost for error, lost in self.TROUBLE.findall(log)]

    def catch_up(self):
        """Wait until the log has everything up to now: Renode writes it from a thread of its own."""
        mark = f'mark {self.sent}'
        self.command(f'log "{mark}"')
        deadline = time.monotonic() + COMMAND_LIMIT_S
        while mark not in self.log_file.read_text(encoding='utf-8', errors='replace') and time.monotonic() < deadline:
            time.sleep(.02)

    def judge(self):
        """Raise Failed for a broken rule. Raise NoVerdict when Renode ended, or when something else went wrong before
        that rule: an access that the models lack, or an error inside Renode."""
        ended = self.process.poll() is not None
        if not ended and (self.events('gap', 'breach') or self.trouble()):
            self.catch_up()
        events, trouble = self.events('gap', 'breach'), self.trouble()
        if events and events[0].kind == 'breach' and (not trouble or trouble[0].startswith('bench: ')):
            more = sum(event.kind == 'breach' for event in events) - 1
            raise Failed(f'broken rule at {events[0].us / 1e6:.3f} s, {events[0].text}' + (f' (and {more} more)' if more else ''))
        if events or trouble:
            first = events[0].text if events and events[0].kind == 'gap' else trouble[0]
            raise NoVerdict(f'the emulator lacks something or failed: {first}')
        if ended:
            raise NoVerdict(f'Renode ended with {self.process.returncode}: {last_line(self.output)}')


@contextlib.contextmanager
def renode(run, folder):
    """A Renode of its own with our models and the board, and nothing in its memories yet."""
    with tempfile.TemporaryDirectory(prefix=f'drivelink-renode-{folder.name}-') as scratch:
        live = Path(scratch)
        # Without ICU, which a small system lacks. Live logs stay in scratch: polling files on WSL's
        # /mnt/c while Renode writes them can fail with ENODATA.
        env = {**os.environ, 'DOTNET_SYSTEM_GLOBALIZATION_INVARIANT': '1', 'TMPDIR': scratch, 'XDG_CONFIG_HOME': scratch}
        argv = [run.renode, '--disable-gui', '--console', '--plain', '--hide-log', '--config', live / 'config']
        try:
            with started(argv, live / 'renode.txt', stdin=subprocess.PIPE, env=env) as process:
                board = Renode(run, process, live / 'renode.txt', live)
                # The log has a file of its own: on the console it would come in between the letters of an answer.
                board.command(f'logFile "{board.log_file}" true', START_LIMIT_S)
                board.command(f'include {monitor_path(MODELS / "h723.resc")}', START_LIMIT_S)
                board.command(f'bench TraceTo "{board.trace_file}"')
                yield board
        finally:
            for name in ('renode.txt', 'log.txt', 'trace.txt'):
                if (live / name).exists():
                    shutil.copyfile(live / name, folder / name)


# --- The board with its app ----------------------------------------------------

class Board:
    """The board of one scenario: the loader, an app and the seeded NOR, with the CLI at the UART's other end."""

    def __init__(self, run, emulator, folder, app, port):
        self.run, self.emulator, self.folder = run, emulator, folder
        self.images = run.images
        self.endpoint = f'tcp://127.0.0.1:{port}'
        for name, chip, data, offset in (('loader', 'flash', self.images.loader, 0),
                                         ('app', 'flash', self.images.apps[app].path.read_bytes(), SECTOR),
                                         ('seed', 'nor', self.images.seed, self.images.kv_offset)):
            emulator.file(name).write_bytes(data)
            emulator.command(f'{chip} Load "{emulator.file(name)}" {offset:#x}')
        emulator.command(f'emulation CreateServerSocketTerminal {port} "cable" false')
        emulator.command('connector Connect usart3 cable')

    # -- the CLI ------------------------------------------------------------------------------------

    def cli(self, *command, quiet=False):
        """The CLI's answer, or None when it failed and `quiet` is set. The board has to run."""
        output = self.emulator.file('answer.txt')
        # The board runs slower than the real one, so its answers get more time than the default of 1.5 s.
        limit_ms = 3000 if quiet else 15000
        argv = [self.run.cli, '--endpoint', self.endpoint, '--timeout-ms', limit_ms, '--json', *command]
        with started(argv, output) as asked:
            code = self.run.wait(asked, CLI_LIMIT_S)
        text = output.read_text(encoding='utf-8', errors='replace')
        output.unlink()
        with open(self.folder / 'cli.jsonl', 'a', encoding='utf-8') as log:
            log.write(json.dumps({'command': [str(word) for word in command], 'code': code, 'answer': text[-8192:]}) + '\n')
        if code == 0:
            return json.loads(text.splitlines()[-1]).get('data')
        if code == LOST_CONNECTION:             # Renode may be about to end
            self.run.wait(self.emulator.process, .5)
        self.emulator.judge()
        if quiet:
            return None
        said = f'no answer within {CLI_LIMIT_S} s' if code is None else (text.strip().splitlines() or ['no output'])[-1]
        raise Failed(f'the CLI\'s {command[0]}: {said}')

    def app(self):
        """Wait until an app answers. Its info says that it uses the UART as its confirmed link."""
        deadline = time.monotonic() + APP_LIMIT_S
        while (info := self.cli('info', quiet=True)) is None:
            if time.monotonic() >= deadline:
                raise Failed(f'no app answered within {APP_LIMIT_S} s; LED: {h723_led.summary(self.emulator.led()[-4:])}')
            self.pause_for(POLL_S)
        require(info['link_transport'] == 1 and info['link_trial_ms'] == 0, 'the app doesn\'t run on the confirmed UART link')
        baud = int(self.emulator.events('uart')[-1].text)
        require(abs(baud - BAUD) <= .02 * BAUD, f'the UART runs at {baud} baud, not {BAUD}')

    def pause_for(self, seconds):
        """Wait here, unless the run is interrupted."""
        if self.run.stopping.wait(seconds):
            raise emulator_run.Stopped

    def start(self):
        self.emulator.command('start')
        self.app()

    def pause(self):
        self.emulator.command('pause')

    def pin_reset(self):
        """One pulse of NRST. Returns its emulated time."""
        before = len(self.emulator.events('reset'))
        self.emulator.command('bench PinReset')
        self.emulator.command('start')
        return self.resets(before, 1, COMMAND_LIMIT_S)[0].us

    def resets(self, before, count, limit_s=APP_LIMIT_S):
        """The next `count` resets of the MCU after the first `before`, once they have come."""
        deadline = time.monotonic() + limit_s
        while len(found := self.emulator.events('reset')) < before + count:
            self.emulator.judge()
            require(time.monotonic() < deadline, f'{len(found) - before} of {count} resets came within {limit_s} s')
            self.pause_for(POLL_S)
        return found[before:before + count]

    # -- what it has to show ------------------------------------------------------------------------

    def require_app(self, name, slot, pending, resumed, when):
        """The app `name` runs in `slot`, confirmed or not, after a boot that did or didn't resume an update."""
        ota = self.cli('ota-status')
        found = (ota['elf_sha256'].lower(), ota['running_slot'], ota['pending_confirm'], ota['state'])
        require(found == (self.images.apps[name].elf_sha.lower(), slot, pending, 0),
                f'{when}: expected {name} in slot {slot} with pending_confirm={pending}, got '
                + ', '.join(f'{key}={ota.get(key)}' for key in ('state', 'running_slot', 'boot_slot', 'pending_confirm', 'elf_sha256')))
        count = sum(entry.get('count', 0) for entry in self.cli('diag-entries')
                    if entry.get('source') == CORE_SOURCE and entry.get('code') == OTA_LOADER_RESUMED)
        require(count == resumed, f'{when}: {count} OtaLoaderResumed, not {resumed}')

    def require_flash(self, name, when):
        """The whole app slot holds this image and nothing else, and the loader is untouched."""
        file = self.emulator.file('flash')
        self.emulator.command(f'flash Save "{file}"')
        flash, wanted = file.read_bytes(), self.images.slot(name)
        for what, found, expected, base in (
                ('the loader\'s sector', flash[:SECTOR], self.images.loader.ljust(SECTOR, b'\xff'), FLASH_BASE),
                ('the app slot', flash[SECTOR:], wanted, FLASH_BASE + SECTOR)):
            if found != expected:
                at = next((i for i, (one, other) in enumerate(zip(found, expected, strict=False)) if one != other), 0)
                raise Failed(f'{when}: {what} differs from the image at 0x{base + at:08X}')

    def require_pattern(self, kind, after_us, when):
        shown = self.emulator.led(after_us)
        require(h723_led.find(shown, kind) is not None, f'{when}: no {kind} pattern on the LED, but {h723_led.summary(shown)}')


def require(condition, message, kind=Failed):
    if not condition:
        raise kind(message)


def near(seconds, wanted, what):
    require(abs(seconds - wanted) <= TOLERANCE * wanted, f'{what} took {seconds:.2f} s, not {wanted} s within {TOLERANCE:.0%}')


# --- The scenarios -------------------------------------------------------------

def upload(board, name, *options):
    board.start()
    board.require_app('off', SLOT_A, False, 0, 'at the start')
    board.cli('ota-upload', board.images.apps[name].path, *options)


def install_b(board):
    upload(board, 'variant', '--no-confirm')
    board.app()
    board.require_app('variant', SLOT_B, True, 0, 'after the installation')
    board.require_pattern(h723_led.INSTALL, 0, 'the installation')


def scenario_install(board):
    install_b(board)
    board.cli('ota-confirm')
    board.pin_reset()
    board.app()
    board.require_app('variant', SLOT_B, False, 0, 'after CONFIRM and a pin reset')
    board.pause()
    board.require_flash('variant', 'at the end')


def scenario_rollback(board):
    install_b(board)
    reset_us = board.pin_reset()
    board.app()
    board.require_app('off', SLOT_A, False, 0, 'after the pin reset')
    board.require_pattern(h723_led.ROLLBACK, reset_us, 'the rollback')
    board.pause()
    board.require_flash('off', 'at the end')


def cut_and_resume(board, state, cuts, outcome):
    """From the saved `state`, reset the MCU at each of `cuts`: the next boot takes the update up again and ends it."""
    for what, pattern, (operation, start, end, nth) in cuts:
        board.pause()
        board.emulator.load(state)
        board.emulator.command(f'bench CutAt "{operation}" {start:#x} {end:#x} {nth}')
        began = board.pin_reset()
        board.app()
        cut = board.emulator.events('cut', after_us=began)
        require(len(cut) == 1, f'the reset {what} did not come')
        name, slot, pending = outcome
        board.require_app(name, slot, pending, 1, f'after a reset {what}')
        if pattern:
            board.require_pattern(pattern, cut[0].us, f'after a reset {what}')
        board.pause()
        board.require_flash(name, f'after a reset {what}')


def scenario_install_cut(board):
    upload(board, 'variant', '--upload-only')
    with board.emulator.saving_at_reset('started'):
        before = len(board.emulator.events('reset'))
        board.cli('reboot')
        board.resets(before, 1)
    app, nor = FLASH_BASE + SECTOR, bench_fw.h723_memory_map()['nor']['regions']['previous']
    previous = int(nor['offset'], 0)
    cut_and_resume(board, 'started', (
        ('during an erase of the backup', h723_led.INSTALL, ('nor-erase', previous, previous + nor['size_bytes'], 40)),
        ('between two flash words of the program phase', h723_led.INSTALL,
         ('flash-program', app + SECTOR, app + 2 * SECTOR, 1000)),
        # The loader programs an image's first flash word after all others (fw_update). The next boot only checks the
        # image and writes the record, which is too short for a pattern.
        ('after the last sector, before the trial record', None, ('flash-program', app, app + FLASH_WORD, 1)),
    ), ('variant', SLOT_B, True))


def scenario_rollback_cut(board):
    install_b(board)
    board.pause()
    board.emulator.save('pending')
    app = FLASH_BASE + SECTOR
    last = app + (board.images.apps['off'].path.stat().st_size - 1) // SECTOR * SECTOR
    cut_and_resume(board, 'pending', (
        ('during the first sector\'s erase', h723_led.ROLLBACK, ('flash-erase', app, app + SECTOR, 1)),
        ('in the last sector\'s program phase', h723_led.ROLLBACK, ('flash-program', last, last + SECTOR, 1000)),
    ), ('off', SLOT_A, False))


def bad_update(board, name, cause):
    upload(board, name, '--upload-only')
    before = len(board.emulator.events('reset'))
    board.cli('reboot')
    reboot, failure = board.resets(before, 2)
    require((reboot.text, failure.text) == ('Software', cause),
            f'the update to {name}: the resets {reboot.text}, {failure.text}, not Software, {cause}')
    began = failure.us
    board.app()
    board.require_app('off', SLOT_A, False, 0, f'after the update to {name}')
    board.require_pattern(h723_led.ROLLBACK, began, f'the update to {name}')
    board.pause()
    board.require_flash('off', 'at the end')


def hold(board, name, blinks, cause):
    """Three failed starts, the hold, one pin reset, three more and the hold again."""
    emulator, began = board.emulator, 0
    emulator.run_for(0.001)
    for when in ('after the first start', 'after the pin reset'):
        shown = None
        for _ in range(8):
            emulator.run_for(4)
            shown = emulator.led(began)
            code = h723_led.find(shown, h723_led.BLINKS, blinks=blinks, min_repeats=2)
            if code:
                break
        require(code is not None, f'{when}: no hold on {blinks} blinks, but {h723_led.summary(shown)}')
        failures = [event.text for event in emulator.events('reset', after_us=began + 1) if event.text != 'Pin']
        require(failures == [cause] * 3, f'{when}: the resets {failures}, not three of {cause}')
        near((code.end_us - code.start_us) / 1e6 / code.repeats, PERIOD_S[blinks], f'{when}: one group of blinks')
        if began:
            window = h723_led.find(shown, h723_led.DFU_ARMING)
            require(window is not None, f'{when}: no DFU pattern, but {h723_led.summary(shown)}')
            near((code.start_us - window.end_us) / 1e6, RETRY_S[name], f'{when}: the way to the hold')
        elif name == 'hang':
            near(code.start_us / 1e6, HANG_OFF_S, f'{when}: the way to the hold')
        board.require_flash(name, when)
        if not began:
            emulator.command('bench PinReset')
            emulator.run_for(0.001)
            pins = [event.us for event in emulator.events('reset') if event.text == 'Pin']
            require(pins, 'the pin reset did not come', NoVerdict)
            began = pins[0]


@dataclasses.dataclass(frozen=True)
class Scenario:
    name: str
    play: object        # what happens on the Board
    app: str = 'off'    # the image in the app slot at the start


SCENARIOS = (       # the longest first, so that none runs alone at the end
    Scenario('install-cut', scenario_install_cut),
    Scenario('rollback-cut', scenario_rollback_cut),
    Scenario('rollback', scenario_rollback),
    Scenario('install', scenario_install),
    Scenario('hang-update', lambda board: bad_update(board, 'hang', 'Watchdog')),
    Scenario('crash-update', lambda board: bad_update(board, 'fault', 'Software')),
    Scenario('hang-hold', lambda board: hold(board, 'hang', 8, 'Watchdog'), 'hang'),
    Scenario('crash-hold', lambda board: hold(board, 'fault', 7, 'Software'), 'fault'),
)


# --- The run -------------------------------------------------------------------

class Run(emulator_run.Runs):
    """What the scenarios of one run share."""

    def __init__(self, program_path, cli, images, out):
        super().__init__(out)
        self.renode, self.cli, self.images = program_path, cli, images

    def scenario(self, scenario):
        folder = self.out / scenario.name
        with reserved_port() as port, renode(self, folder) as emulator:
            try:
                scenario.play(Board(self, emulator, folder, scenario.app, port))
            except (LookupError, TypeError, ValueError) as error:       # an answer that isn't what the runner expects
                raise NoVerdict(f'{type(error).__name__}: {error}') from error
            emulator.judge()

    def rules(self, _test):
        with renode(self, self.out / 'models') as emulator:
            problems = renode_h723_rules.check(emulator, MODELS)
        if problems:
            raise Failed('; '.join(problems))


@dataclasses.dataclass(frozen=True)
class Models:
    name: str = 'models'


def main(argv=None):
    names = [scenario.name for scenario in SCENARIOS]
    parser = emulator_run.arguments(__doc__, names, JOBS, OUT)
    parser.add_argument('--seed', type=Path, help='h723_kv_seed')
    parser.add_argument('--models', action='store_true', help='only break and keep each rule of the models')
    args = parser.parse_args(argv)
    if args.jobs < 1:
        parser.error('--jobs must be at least 1')
    if not args.models and not args.check and not (args.cli and args.seed):
        parser.error('--cli and --seed are required')

    def play():
        check_system()
        if args.check:
            return 0
        counts = model_lines()
        print(f'Own models: {sum(counts.values())} of {MODEL_LINES} lines ('
              + ', '.join(f'{name} {count}' for name, count in counts.items()) + ')', flush=True)
        if sum(counts.values()) > MODEL_LINES:
            raise Missing(f'the models have more than {MODEL_LINES} lines (simulation/D-106)')
        tests, images = [Models()], None
        if not args.models:
            for path in (args.cli, args.seed):
                if not path.is_file():
                    raise Missing(f'{path} not found: build it first')
            tests = [scenario for scenario in SCENARIOS if not args.only or scenario.name in args.only]
            images = read_images(args.seed.resolve())
        emulator_run.end_on_signals()
        run = Run(program(), args.cli and args.cli.resolve(), images, args.out.resolve())
        failed = run.run_all(tests, args.jobs, run.rules if args.models else run.scenario, lambda test: f'{test.name:<13}',
                             ('trace.txt', 'log.txt'))
        emulator_run.summary(tests, failed, 'scenarios' if not args.models else 'tests of the models')
        return 1 if failed else 0
    return emulator_run.exit_code('renode_h723', play)


if __name__ == '__main__':
    sys.exit(main())
