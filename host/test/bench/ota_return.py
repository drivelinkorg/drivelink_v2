"""The way back from an OTA campaign that stopped partway (hw_tests/D-67).

The campaign (`ota_smoke.py`) starts and ends with the confirmed baseline in one slot, and installs one
other image into the other slot. `bring_back` undoes whatever it left: for the case itself after a
failure, and for the runner after a run that was cut off.
"""
from __future__ import annotations

UPLOAD_TIMEOUT_S = 360
# The H723's loader copies flash through its NOR before the board answers again.
REBOOT_TIMEOUT_S = 45


def reboot(device):
    """REBOOT once and return OTA_STATUS of the next boot. A second one would roll back an unconfirmed image."""
    return device.reboot(save=False, probe='ota-status', timeout=REBOOT_TIMEOUT_S)


def is_home(ota, baseline_sha, slot):
    """Whether the board runs the confirmed baseline in `slot`, with no update open."""
    return (ota['elf_sha256'] == baseline_sha and ota['running_slot'] == ota['boot_slot'] == slot
            and ota['state'] == 0 and not ota['pending_confirm'])


def require_campaign_state(ota, baseline_sha, other_sha, slot):
    """Refuse a board that the campaign can't have left like this, before anything changes it."""
    known = {baseline_sha: slot, other_sha: 1 - slot}
    if ota['running_slot'] != ota['boot_slot'] or known.get(ota['elf_sha256']) != ota['running_slot']:
        raise RuntimeError(f'the OTA campaign did not leave this image or slot; inspect it before recovery: {ota}')


def bring_back(device, baseline, baseline_sha, other_sha, slot):
    """Return the board to the image file `baseline`, confirmed in `slot`.

    An unconfirmed other image is rolled back by a reboot, an unconfirmed baseline is confirmed and an
    open upload is aborted. A confirmed other image gets the baseline over OTA, which lands in `slot`.
    """
    ota = device('ota-status')
    require_campaign_state(ota, baseline_sha, other_sha, slot)
    device('disarm')  # an armed board refuses every update command but the status
    if ota['pending_confirm']:
        if ota['elf_sha256'] == baseline_sha:
            device('ota-confirm')
        else:
            reboot(device)
    elif ota['state'] != 0:
        device('ota-abort')
    ota = device('ota-status')
    require_campaign_state(ota, baseline_sha, other_sha, slot)
    if ota['elf_sha256'] == other_sha and not ota['pending_confirm']:
        device('ota-upload', str(baseline), timeout=UPLOAD_TIMEOUT_S)
        ota = device('ota-status')
    if not is_home(ota, baseline_sha, slot):
        raise RuntimeError(f'the board did not return to its baseline in slot {slot}: {ota}')
