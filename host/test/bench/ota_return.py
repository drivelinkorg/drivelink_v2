"""The way back from an OTA campaign that stopped partway (hw_tests/D-67, hw_tests/D-82).

The campaign (`ota_smoke.py`) starts and ends with the confirmed baseline in one slot, and installs one
other image into the other slot. `bring_back` undoes whatever it left: for the case itself after a
failure, and for the runner after a run that was cut off.

`slot` is where the baseline belongs. On the H723 it is only a bit that each finished install and each
rollback flips (multi_controller/D-140), and the loader can finish either alone. There the runner passes
None, and the images alone say what the campaign left.
"""
from __future__ import annotations

from .cli import CliError

UPLOAD_TIMEOUT_S = 360
# The H723's loader copies flash through its NOR before the board answers again.
REBOOT_TIMEOUT_S = 45


def reboot(device):
    """REBOOT once and return OTA_STATUS of the next boot. A second one would roll back an unconfirmed image."""
    return device.reboot(save=False, probe='ota-status', timeout=REBOOT_TIMEOUT_S)


def is_home(ota, baseline_sha, slot):
    """Whether the board runs the confirmed baseline in `slot` (None: any), with no update open."""
    return (ota['elf_sha256'] == baseline_sha and ota['running_slot'] == ota['boot_slot']
            and slot in (None, ota['running_slot']) and ota['state'] == 0 and not ota['pending_confirm'])


def require_campaign_state(ota, baseline_sha, other_sha, slot):
    """Refuse a board that the campaign can't have left like this, before anything changes it."""
    running = ota['running_slot']
    known = {baseline_sha: slot, other_sha: 1 - slot} if slot is not None else {baseline_sha: running, other_sha: running}
    if running != ota['boot_slot'] or known.get(ota['elf_sha256']) != running:
        raise RuntimeError(f'the OTA campaign did not leave this image or slot; inspect it before recovery: {ota}')


def end_trial(device, baseline_sha):
    """Leave the boot of an unconfirmed image: confirm the baseline, roll the other image back."""
    # Twice: when the H723's loader could not record a trial, the app refuses to confirm it, and only the
    # next boot starts the trial.
    for _ in range(2):
        ota = device('ota-status')
        if not ota['pending_confirm']:
            return
        if ota['elf_sha256'] == baseline_sha:
            try:
                device('ota-confirm')
                return
            except CliError as refused:
                if refused.exit_code != 5:
                    raise
        reboot(device)


def bring_back(device, baseline, baseline_sha, other_sha, slot):
    """Return the board to the image file `baseline`, confirmed in `slot`.

    An unconfirmed other image is rolled back by a reboot, an unconfirmed baseline is confirmed and an
    open upload is aborted. A confirmed other image gets the baseline over OTA, which lands in `slot`.
    """
    ota = device('ota-status')
    require_campaign_state(ota, baseline_sha, other_sha, slot)
    device('disarm')  # an armed board refuses every update command but the status
    if ota['pending_confirm']:
        end_trial(device, baseline_sha)
    elif ota['state'] != 0:
        device('ota-abort')
    ota = device('ota-status')
    require_campaign_state(ota, baseline_sha, other_sha, slot)
    if ota['elf_sha256'] == other_sha and not ota['pending_confirm']:
        device('ota-upload', str(baseline), timeout=UPLOAD_TIMEOUT_S)
        ota = device('ota-status')
    if not is_home(ota, baseline_sha, slot):
        raise RuntimeError(f'the board did not return to its baseline{"" if slot is None else f" in slot {slot}"}: {ota}')
