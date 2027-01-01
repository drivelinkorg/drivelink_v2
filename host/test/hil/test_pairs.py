"""Cases with an aux controller beside the main (`auxes`). Only `tools/hil.py run <main>+<aux>:<bus>` runs them: it puts
the aux's image on before them (hw_tests/D-99)."""
import pytest


@pytest.mark.hil(group='aux', auxes=('f411',), checklist=('HIL-AUX-BOOT',), targets=('bench',))
def test_aux_boots_its_image(aux, evidence):
    """After a reset the bootloader checks the app against its record and starts it, and the app says that it is the
    image of this run. It needs no line between the boards."""
    before = aux.boot()
    aux.reset()
    boot = aux.boot()
    evidence.metric('aux_boot', boot)
    assert boot['session'] != before['session'], 'the boot line is still that of the boot before the reset'
    handoff = boot['handoff']
    assert not handoff['requested'] and not handoff['installed'], handoff
    assert handoff['sha_us'] > 0, handoff
