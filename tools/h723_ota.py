"""Update a running WeAct MiniSTM32H723 app over OTA, with ROM DFU as the fallback (D-146).

`ota_update` uploads a checked app image through `drivelink-cli ota-upload`,
which reboots the board and confirms the new image, then verifies that the
board runs it, confirmed, and returns the new logical slot (the loader flips
the generation bit on every finished install, D-140).

It refuses to start when the board cannot take an update:

- `OtaUnavailable`: nothing was written and DFU can do the job instead (an app
  from before M9a reports capacity 0, or a latched fault the reboot clears).
  The callers fall back to reboot-to-loader plus DFU.
- `OtaRefused`: nothing was written and DFU would not be safer (armed, or an
  unconfirmed image running). The caller stops.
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


class OtaUnavailable(RuntimeError):
    """The app cannot take an OTA update; nothing was written."""


class OtaRefused(RuntimeError):
    """OTA would be unsafe now; nothing was written."""


class OtaFailed(RuntimeError):
    """The upload started and did not end on the confirmed new image."""


def describe(ota):
    keys = ('state', 'running_slot', 'boot_slot', 'pending_confirm', 'error', 'elf_sha256')
    return ', '.join(f'{key}={ota.get(key)}' for key in keys if key in ota)


def ota_ready(device, size, log=None):
    """Check that the board can take a `size`-byte image now; return its OTA status.

    An upload left behind by an interrupted run (receiving, ready or error,
    never committed) is aborted first, which writes no boot metadata.
    """
    status = device('status')
    if status['arm_state'] == 2:
        raise OtaUnavailable('the board has a latched fault; DFU and the reboot after it clear the latch')
    if status['arm_state'] != 0:
        raise OtaRefused('the board must be disarmed before an update')
    ota = device('ota-status')
    if ota['capacity'] == 0:
        raise OtaUnavailable('the running app has no OTA backend (an app from before M9a)')
    if ota['capacity'] < size:
        raise OtaRefused(f'the image is {size} bytes; the board takes at most {ota["capacity"]}')
    if ota['pending_confirm'] or ota['running_slot'] != ota['boot_slot']:
        raise OtaRefused('an unconfirmed image is running; confirm it or reset the board to roll back first '
                         f'({describe(ota)})')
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
        raise OtaRefused('the board already runs this image; an update would not change it')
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
    info = device.connect(timeout=RECONNECT_TIMEOUT_S)
    if check:
        check(info)
    after = device('ota-status')
    expected_slot = 1 - before['running_slot']
    if (after['elf_sha256'].lower() != elf_sha.lower() or after['pending_confirm'] or after['state'] != 0
            or after['running_slot'] != after['boot_slot'] or after['running_slot'] != expected_slot):
        raise OtaFailed(f'the board does not run the uploaded image confirmed in slot {expected_slot} '
                        f'({describe(after)})')
    if log:
        log.write(f'OTA done: slot {after["running_slot"]}, ELF {elf_sha}\n')
    return after['running_slot']


class H723OtaFlash:
    """The runner's H723 writer: OTA when the app can take it, otherwise `dfu` (an H723Flash).

    `write` returns the logical slot the board runs afterwards: flipped by an
    OTA install, unchanged by DFU (the loader adopts a DFU-flashed image).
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
        check_identity(info, self.board.device_id, 'h723')
        if self.device('ota-status')['running_slot'] != slot:
            raise bench_fw.FlashNotStarted('H723 runs another slot than the recorded one; inspect it first')
        # Upload the bytes that passed the check, so a later change to the file cannot be written.
        upload = image.path.with_name(image.path.stem + '.ota.bin')
        upload.write_bytes(data)
        try:
            return ota_update(self.device, upload, image.elf_sha, log=log,
                              check=lambda found: check_identity(found, self.board.device_id, 'h723'))
        except OtaUnavailable as error:
            log.write(f'OTA unavailable: {error}; using DFU\n')
            return None
        except OtaRefused as error:
            raise bench_fw.FlashNotStarted(f'H723 OTA refused: {error}') from error
