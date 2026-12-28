"""Update a running WeAct MiniSTM32H723 app over OTA, with ROM DFU as the fallback (multi_controller/D-146).

`ota_update` uploads a checked app image through `drivelink-cli ota-upload`,
which reboots the board and confirms the new image, then verifies that the
board runs it, confirmed, and returns the new logical slot (the loader flips
the generation bit on every finished install, multi_controller/D-140).

It refuses to start when the board cannot take an update:

- `OtaUnavailable`: nothing was written and DFU can do the job instead (the
  app reports capacity 0, as an app from before M9a does and an M9a app does
  when its NOR does not answer, or a latched fault the reboot clears). The
  callers fall back to reboot-to-loader plus DFU.
- `OtaRefused`: nothing was written and DFU would not be safer (armed, or an
  unconfirmed or committed image that the loader would act on at the next
  boot). The caller stops. `OtaAlreadyRunning` is the refusal for an image the
  board already runs confirmed.
- `OtaFailed`: the upload started and did not finish as expected. The OTA
  state is reported and nothing else is tried, because the board may be
  mid-install; the loader finishes or rolls back an install on its next boot.

`H723OtaFlash` is the runner's flash object: OTA first, `bench_fw.H723Flash`
when OTA is unavailable or the CDC port does not answer.
"""
import hashlib

# Generous: up to 896 KiB over CDC in 512-byte chunks, the install in the loader
# (backup and program of up to seven 128 KB sectors) and the host's reconnect.
UPLOAD_TIMEOUT_S = 600
RECONNECT_TIMEOUT_S = 60


# An OTA cannot read the loader, so the new app checks it at boot (README "Loader and app pairing").
LOADER_TOO_OLD_HINT = ('If the LED shows 15 blinks, the loader is older than the app needs (LoaderTooOld): NRST '
                       'rolls back to the previous app, then flash the loader with the app over ROM DFU '
                       '(bench_fw.py h723 --erase).')


class OtaUnavailable(RuntimeError):
    """The app cannot take an OTA update; nothing was written."""


class OtaRefused(RuntimeError):
    """OTA would be unsafe now; nothing was written."""


class OtaAlreadyRunning(OtaRefused):
    """The board already runs the image, confirmed; `slot` is its logical slot."""

    def __init__(self, slot):
        super().__init__('the board already runs this image; an update would not change it')
        self.slot = slot


class OtaFailed(RuntimeError):
    """The upload started and did not end on the confirmed new image."""


def describe(ota):
    keys = ('state', 'running_slot', 'boot_slot', 'pending_confirm', 'error', 'elf_sha256')
    return ', '.join(f'{key}={ota.get(key)}' for key in keys if key in ota)


def ota_ready(device, size, log=None):
    """Check that the board can take a `size`-byte image now; return its OTA status.

    An upload left behind by an interrupted run (receiving, ready or error,
    never committed) is aborted first, which writes no boot metadata. The OTA
    state is read before the fault latch decides on DFU: a DFU write under an
    unconfirmed or committed image would race the loader's next-boot action.
    """
    status = device('status')
    ota = device('ota-status')
    if ota['capacity'] == 0:
        raise OtaUnavailable('the running app has no OTA backend (an app from before M9a, or its NOR '
                             'does not answer)')
    if ota['pending_confirm'] or ota['running_slot'] != ota['boot_slot']:
        raise OtaRefused('an unconfirmed or committed image is pending; confirm it or reset the board so '
                         f'the loader finishes or rolls back first ({describe(ota)})')
    if status['arm_state'] == 2:
        if ota['state'] != 0:
            raise OtaRefused(f'the board has a latched fault and an upload in progress ({describe(ota)}); '
                             'run `drivelink-cli ota-abort` or reset the board first')
        raise OtaUnavailable('the board has a latched fault; DFU and the reboot after it clear the latch')
    if status['arm_state'] != 0:
        raise OtaRefused('the board must be disarmed before an update')
    if ota['capacity'] < size:
        raise OtaRefused(f'the image is {size} bytes; the board takes at most {ota["capacity"]}')
    if ota['state'] != 0:
        if log:
            log.write(f'aborting a leftover upload ({describe(ota)})\n')
        try:
            device('ota-abort')
        except AssertionError as error:
            raise OtaRefused(f'a leftover upload could not be aborted ({describe(ota)}): {error}') from error
        ota = device('ota-status')
        if ota['state'] != 0:
            raise OtaRefused(f'OTA stayed busy after ABORT ({describe(ota)})')
    return ota


def ota_update(device, image_path, elf_sha, *, log=None, check=None):
    """Upload `image_path` (whose descriptor names `elf_sha`) and return the new running slot.

    `check(info)` verifies the board's identity after every connect; it raises
    to refuse another board.
    """
    data = image_path.read_bytes()
    before = ota_ready(device, len(data), log)
    if before['elf_sha256'].lower() == elf_sha.lower():
        raise OtaAlreadyRunning(before['running_slot'])
    if log:
        log.write(f'OTA upload {image_path.name} ({len(data)} bytes) from slot {before["running_slot"]}\n')
    try:
        result = device('ota-upload', str(image_path), timeout=UPLOAD_TIMEOUT_S)
    except AssertionError as error:
        state = 'unreadable'
        try:
            state = describe(device('ota-status'))
        except AssertionError:
            pass
        raise OtaFailed(f'OTA upload did not finish: {str(error)[:300]}. OTA status: {state}. The loader '
                        'finishes or rolls back an interrupted install at the next boot; check '
                        '`drivelink-cli ota-status` before flashing again') from error
    if log:
        log.write(f'ota-upload: {result}\n')
    slot = verify_installed(device, elf_sha, 1 - before['running_slot'], 'the upload finished',
                            'It may run the new image in the other slot. ' + LOADER_TOO_OLD_HINT, check)
    if log:
        log.write(f'OTA done: slot {slot}, ELF {elf_sha}\n')
    return slot


def verify_installed(device, elf_sha, expected_slot, done, hint, check=None):
    """Reconnect after `done` and return `expected_slot` if the board runs `elf_sha` confirmed in it.

    `hint` says what an unreachable board may be doing.
    """
    try:
        info = device.connect(timeout=RECONNECT_TIMEOUT_S)
        if check:
            check(info)
        after = device('ota-status')
    except (AssertionError, RuntimeError, ValueError) as error:
        raise OtaFailed(f'{done} but the board could not be verified afterwards: '
                        f'{str(error)[:300]}. Check `drivelink-cli ota-status` before flashing again. '
                        + hint) from error
    if (after['elf_sha256'].lower() != elf_sha.lower() or after['pending_confirm'] or after['state'] != 0
            or after['running_slot'] != after['boot_slot'] or after['running_slot'] != expected_slot):
        raise OtaFailed(f'{done} but the board does not run the uploaded image confirmed in slot '
                        f'{expected_slot} ({describe(after)})')
    return expected_slot


class H723OtaFlash:
    """The runner's H723 writer: OTA when the app can take it, otherwise `dfu` (an H723Flash).

    `write` returns the logical slot the board runs afterwards: flipped by an
    OTA install, unchanged by DFU (the loader adopts a DFU-flashed image).
    After an OTA install it reboots once more, so that every test starts in an
    ordinary boot: confirming the update takes about 450 bytes more of
    core_cfg's stack for the rest of that boot (hw_tests/D-60).
    """

    def __init__(self, dfu, board, device, logfile, lock, mmap, image_sha):
        self.dfu, self.board, self.device, self.logfile = dfu, board, device, logfile
        self.lock, self.mmap, self.image_sha = lock, mmap, image_sha
        self.used = None  # 'ota' or 'dfu' after a write, for the report

    @property
    def allow_existing_dfu(self):
        return self.dfu.allow_existing_dfu

    @allow_existing_dfu.setter
    def allow_existing_dfu(self, value):
        self.dfu.allow_existing_dfu = value

    def write(self, slot, image):
        import bench_fw

        if slot not in (0, 1) or not self.lock.info or bench_fw.bench_lock_module().require_board_access(
                'h723', self.lock.path) != self.lock.info:
            raise bench_fw.FlashNotStarted('H723 requires a logical slot (0 or 1) and the live H723 bench lock')
        data = image.path.read_bytes()
        if (hashlib.sha256(data).hexdigest() != self.image_sha
                or len(data) > self.mmap['flash']['app']['size_bytes']):
            raise bench_fw.FlashNotStarted('H723 app differs from the validated app image')
        with self.logfile.open('a', encoding='utf-8') as log:
            new_slot = self.try_ota(slot, image, data, log)
        if new_slot is None:
            self.dfu.write(slot, image)
            self.used = 'dfu'
            return slot
        self.used = 'ota'
        return new_slot

    def try_ota(self, slot, image, data, log):
        """The new slot after an OTA install, or None when DFU has to do it."""
        import bench_fw
        from bench.inventory import PortUnavailable
        from bench.safety import check_identity

        try:
            self.board.protocol.resolve()
            info = self.device.connect(timeout=6)
        except (PortUnavailable, AssertionError) as error:
            log.write(f'OTA not possible ({str(error)[:200]}); using DFU\n')
            return None
        try:
            check_identity(info, self.board.device_id, 'h723')
            running = self.device('ota-status')['running_slot']
        except (AssertionError, RuntimeError) as error:
            raise bench_fw.FlashNotStarted(f'H723 OTA preflight failed: {str(error)[:300]}') from error
        if running != slot:
            raise bench_fw.FlashNotStarted('H723 runs another slot than the recorded one; inspect it first')
        # Upload the bytes that passed the check, so a later change to the file cannot be written.
        upload = image.path.with_name(image.path.stem + '.ota.bin')
        upload.write_bytes(data)
        def check(found):
            check_identity(found, self.board.device_id, 'h723')

        try:
            new_slot = ota_update(self.device, upload, image.elf_sha, log=log, check=check)
            self.reboot(new_slot, image.elf_sha, check, log)
            return new_slot
        except OtaFailed:
            raise
        except OtaUnavailable as error:
            log.write(f'OTA unavailable: {error}; using DFU\n')
            return None
        except OtaRefused as error:
            raise bench_fw.FlashNotStarted(f'H723 OTA refused: {error}') from error
        except (AssertionError, RuntimeError) as error:  # the preflight reads, before any write
            raise bench_fw.FlashNotStarted(f'H723 OTA preflight failed: {str(error)[:300]}') from error

    def reboot(self, slot, elf_sha, check, log):
        """Leave the boot that confirmed the update; the board must run the same image in the same slot."""
        try:
            self.device('reboot')
        except AssertionError as error:
            raise OtaFailed(f'the update is confirmed in slot {slot}, but the reboot after it failed: '
                            f'{str(error)[:300]}') from error
        verify_installed(self.device, elf_sha, slot, 'the board rebooted after the confirmed update',
                         f'The update was confirmed in slot {slot} before the reboot.', check)
        log.write('Rebooted after the confirmation\n')
