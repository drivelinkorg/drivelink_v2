"""The groups of the hardware tests: what a case is for, and the name it is selected by (hw_tests/D-19).

Every case names one of them in its marker, `@pytest.mark.hil(group=...)`.
"""

GROUPS = {
    'core': 'Protocol, layout, storage, identity, conformance, capture, test generator, stacks and placement',
    'safety': 'Arm, disarm, timeouts, stall, watchdog, crash record and safe mode',
    'outputs': 'Motor, encoder and servo paths, timers and pin drive',
    'buses': 'Absent IMU, and an aux bus without a peer',
    'clock': 'Clock model, command sources and link timing',
    'link': 'Rate trial and the UART transport app',
    'update': 'OTA with confirm and rollback',
    'recovery': 'Interrupted installs, holds, rollback and startup images, through the fixture',
    'measured': 'Outputs measured by the fixture',
    'aux': 'Main and aux controller together',
}
# In a selection: every group above.
EVERYTHING = 'everything'
