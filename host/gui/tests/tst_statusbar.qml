import QtQuick
import QtTest
import DriveLink.Style

TestCase {
    id: testCase
    name: "StatusBar"
    width: 2560
    height: 200
    visible: true
    when: windowShown

    Component {
        id: barComponent
        DLStatusBar {
            width: 1920
            deviceName: "bench-rig"
            deviceId: "a4cf123e9b01"
            connection: "COM5 · 921600"
        }
    }
    Component { id: spyComponent; SignalSpy {} }

    function spy(target, signalName) {
        return createTemporaryObject(spyComponent, testCase, { target: target, signalName: signalName })
    }

    function centreOffset(bar) {
        const centre = findChild(bar, "centreZone")
        return centre.x + centre.width / 2 - bar.width / 2
    }

    function test_centre_stays_centred() {
        const bar = createTemporaryObject(barComponent, testCase, { mode: DLStatusBar.Disarmed })
        for (const width of [1920, 2560, 1280]) {
            bar.width = width
            for (const reason of ["", "last: watchdog timeout · 18:20:11"]) {
                bar.reason = reason
                bar.unsaved = reason.length > 0
                fuzzyCompare(centreOffset(bar), 0, 1)
            }
        }
        bar.deviceName = "a-very-long-device-name-that-would-push-a-row-layout"
        fuzzyCompare(centreOffset(bar), 0, 1)
        const left = findChild(bar, "leftZone")
        verify(left.x + left.width <= findChild(bar, "centreZone").x, "left zone never overlaps the centre")
    }

    function test_disarm_enabled_whenever_there_is_a_link() {
        const bar = createTemporaryObject(barComponent, testCase)
        const disarm = findChild(bar, "disarmButton")
        const requests = spy(bar, "disarmRequested")
        for (let mode = DLStatusBar.NoDevice; mode <= DLStatusBar.LinkLost; ++mode) {
            bar.mode = mode
            const linked = mode !== DLStatusBar.NoDevice && mode !== DLStatusBar.LinkLost
            compare(disarm.enabled, linked, "mode " + mode)
            compare(disarm.mode, DLArmButton.Disarm)
            const before = requests.count
            mouseClick(disarm)
            compare(requests.count, before + (linked ? 1 : 0), "mode " + mode)
        }
    }

    function test_arm_button_per_mode() {
        const bar = createTemporaryObject(barComponent, testCase)
        const arm = findChild(bar, "armButton")
        const expected = [
            [DLStatusBar.NoDevice, false],
            [DLStatusBar.Loading, false],
            [DLStatusBar.Disarmed, true, DLArmButton.Arm, true],
            [DLStatusBar.Arming, true, DLArmButton.Arming, true],
            [DLStatusBar.Armed, false],
            [DLStatusBar.Fault, true, DLArmButton.AckFault, true],
            [DLStatusBar.SafeMode, true, DLArmButton.Arm, false],
            [DLStatusBar.LinkLost, false]
        ]
        for (const row of expected) {
            bar.mode = row[0]
            compare(arm.parent.visible, row[1], "mode " + row[0])
            if (row[1]) {
                compare(arm.mode, row[2], "mode " + row[0])
                compare(arm.enabled, row[3], "mode " + row[0])
            }
        }
        bar.mode = DLStatusBar.Disarmed
        bar.armEnabled = false
        verify(!arm.enabled)
        compare(arm.iconName, "lock")
    }

    function test_requests_are_forwarded() {
        const bar = createTemporaryObject(barComponent, testCase, { mode: DLStatusBar.Disarmed, unsaved: true })
        const arm = spy(bar, "armRequested")
        const save = spy(bar, "saveRequested")
        const revert = spy(bar, "revertRequested")
        const ack = spy(bar, "ackFaultRequested")
        const faults = spy(bar, "faultsRequested")
        const device = spy(bar, "deviceRequested")
        mouseClick(findChild(bar, "armButton"))
        compare(arm.count, 1)
        mouseClick(findChild(bar, "saveButton"))
        compare(save.count, 1)
        mouseClick(findChild(bar, "revertButton"))
        compare(revert.count, 1)
        mouseClick(findChild(bar, "deviceChip"))
        compare(device.count, 1)
        bar.mode = DLStatusBar.Fault
        bar.faultsVisible = true
        bar.faultsText = "1 active"
        mouseClick(findChild(bar, "armButton"))
        compare(ack.count, 1)
        mouseClick(findChild(bar, "stateChip"))
        mouseClick(findChild(bar, "faultsBadge"))
        compare(faults.count, 2)
        compare(arm.count, 1)
    }

    function test_save_and_revert_need_a_link_and_permission() {
        const bar = createTemporaryObject(barComponent, testCase, { mode: DLStatusBar.Armed, unsaved: true })
        const save = findChild(bar, "saveButton")
        const revert = findChild(bar, "revertButton")
        verify(findChild(bar, "unsavedGroup").visible)
        verify(save.enabled)
        bar.saveEnabled = false
        verify(!save.enabled)
        verify(revert.enabled)
        bar.mode = DLStatusBar.LinkLost
        verify(!revert.enabled)
        bar.unsaved = false
        verify(!findChild(bar, "unsavedGroup").visible)
    }

    function test_flags_and_left_zone() {
        const bar = createTemporaryObject(barComponent, testCase, { mode: DLStatusBar.NoDevice })
        verify(!findChild(bar, "deviceChip").visible)
        bar.pendingReboot = true
        bar.faultsVisible = true
        bar.faultsText = "2 faults"
        verify(!findChild(bar, "pendingBadge").visible, "no flags without a device")
        verify(!findChild(bar, "faultsBadge").visible)
        bar.mode = DLStatusBar.Disarmed
        verify(findChild(bar, "deviceChip").visible)
        verify(findChild(bar, "pendingBadge").visible)
        const faults = findChild(bar, "faultsBadge")
        verify(faults.visible)
        compare(faults.tone, DLBadge.Neutral)
        bar.faultsActive = true
        compare(faults.tone, DLBadge.Fault)
        compare(bar.height, Theme.sizeStatusbar)
    }

    function test_lease_chip_hidden_by_default() {
        const bar = createTemporaryObject(barComponent, testCase, { mode: DLStatusBar.Disarmed })
        const lease = findChild(bar, "leaseChip")
        verify(lease, "the chip exists")
        verify(!bar.leaseVisible)
        verify(!lease.visible)
        compare(bar.leaseVariant, DLLeaseChip.Available)
    }

    function test_lease_chip_beside_device_chip() {
        const bar = createTemporaryObject(barComponent, testCase, { mode: DLStatusBar.Disarmed, leaseVisible: true })
        const lease = findChild(bar, "leaseChip")
        const device = findChild(bar, "deviceChip")
        verify(lease.visible)
        bar.leaseVariant = DLLeaseChip.Other
        bar.leaseHolderName = "bench-laptop"
        compare(lease.variant, DLLeaseChip.Other)
        compare(lease.text, "Lease: bench-laptop")
        const pos = lease.mapToItem(bar, 0, 0)
        const devicePos = device.mapToItem(bar, 0, 0)
        fuzzyCompare(pos.x, devicePos.x + device.width + Theme.space8, 1)
        fuzzyCompare(pos.y + lease.height / 2, bar.height / 2, 1)
        for (let mode = DLStatusBar.Loading; mode <= DLStatusBar.LinkLost; ++mode) {
            bar.mode = mode
            verify(lease.visible, "mode " + mode)
        }
    }

    function test_lease_chip_hidden_without_a_device() {
        const bar = createTemporaryObject(barComponent, testCase, { mode: DLStatusBar.NoDevice, leaseVisible: true })
        verify(!findChild(bar, "leaseChip").visible)
        bar.mode = DLStatusBar.Disarmed
        verify(findChild(bar, "leaseChip").visible)
        bar.mode = DLStatusBar.NoDevice
        verify(!findChild(bar, "leaseChip").visible)
    }

    function test_lease_clicked_is_emitted() {
        const bar = createTemporaryObject(barComponent, testCase, { mode: DLStatusBar.Armed, leaseVisible: true })
        const clicks = spy(bar, "leaseClicked")
        const device = spy(bar, "deviceRequested")
        mouseClick(findChild(bar, "leaseChip"))
        compare(clicks.count, 1)
        compare(device.count, 0)
    }

    function test_centre_stays_centred_with_the_lease_chip() {
        const bar = createTemporaryObject(barComponent, testCase, { mode: DLStatusBar.Disarmed, leaseVisible: true,
                                                                  leaseVariant: DLLeaseChip.Requesting,
                                                                  reason: "last: watchdog timeout · 18:20:11", unsaved: true })
        const arm = findChild(bar, "armButton")
        const left = findChild(bar, "leftZone")
        const centre = findChild(bar, "centreZone")
        for (const width of [1920, 2560, 1280]) {
            bar.width = width
            fuzzyCompare(centreOffset(bar), 0, 1)
            const armPos = arm.mapToItem(bar, arm.width / 2, 0)
            verify(armPos.x > centre.x && armPos.x < centre.x + centre.width, "arm button inside the centre zone")
            verify(left.x + left.width <= centre.x, "left zone never overlaps the centre")
        }
        bar.width = 1920
        const lease = findChild(bar, "leaseChip")
        const pos = lease.mapToItem(left, 0, 0)
        verify(pos.x + lease.width <= left.width, "device and lease chips fit the left zone at 1920")
        fuzzyCompare(centreOffset(bar), 0, 1)
    }

    // As the app shows it: the window's title bar.
    function titleBar(properties) {
        return createTemporaryObject(barComponent, testCase, Object.assign({ windowControls: true, mode: DLStatusBar.Disarmed }, properties))
    }
    function drag(bar, x, y) {
        mousePress(bar, x, y)
        for (let step = 1; step <= 4; ++step) mouseMove(bar, x + 10 * step, y + 5 * step)
        mouseRelease(bar, x + 40, y + 20)
        wait(1)
    }

    function test_empty_area_moves_and_maximizes_the_window() {
        const bar = titleBar()
        const moves = spy(bar, "moveRequested"), toggles = spy(bar, "maximizeRequested")
        const centre = findChild(bar, "centreZone"), disarm = findChild(bar, "disarmButton")
        const free = [20, centre.x - 60, (centre.x + centre.width + disarm.x) / 2]
        for (const x of free) {
            const before = moves.count
            drag(bar, x, bar.height / 2)
            compare(moves.count, before + 1, "drag at " + x)
        }
        compare(toggles.count, 0)
        // Maximizing moves the bar under the still pressed button: no drag.
        const before = moves.count
        bar.maximizeRequested.connect(() => {
            bar.x = -200
            mouseMove(bar, free[2] + 200, bar.height / 2, 0, Qt.LeftButton)
        })
        mouseDoubleClickSequence(bar, free[2], bar.height / 2)
        compare(toggles.count, 1)
        compare(moves.count, before)
    }

    function test_controls_never_move_the_window() {
        // Also disabled ones, badges and the gaps between them.
        for (const armEnabled of [true, false]) {
            const bar = titleBar({ armEnabled: armEnabled, unsaved: true, saveEnabled: armEnabled, revertEnabled: armEnabled,
                                   pendingReboot: true, faultsVisible: true, faultsText: "2 faults", reason: "last: watchdog",
                                   leaseVisible: true })
            const moves = spy(bar, "moveRequested"), toggles = spy(bar, "maximizeRequested")
            const centreZone = findChild(bar, "centreZone")
            for (const linked of [true, false]) {
                bar.mode = linked ? DLStatusBar.Disarmed : DLStatusBar.LinkLost
                waitForPolish(centreZone) // the row moves when the ARM button goes
                for (const name of ["deviceChip", "leaseChip", "stateChip", "reasonText", "armButton", "faultsBadge", "saveButton",
                                    "revertButton", "pendingBadge", "disarmButton", "windowMinimize", "windowClose"]) {
                    const item = findChild(bar, name)
                    verify(item, name)
                    if (!item.visible) continue
                    const at = item.mapToItem(bar, item.width / 2, item.height / 2)
                    drag(bar, at.x, at.y)
                    mouseDoubleClickSequence(bar, at.x, at.y)
                    compare(moves.count, 0, name)
                    compare(toggles.count, 0, name)
                }
            }
            const disarm = findChild(bar, "disarmButton")
            drag(bar, disarm.x - 6, 4)
            compare(moves.count, 0, "beside DISARM")
        }
    }

    function test_controls_still_work_in_the_title_bar() {
        const bar = titleBar({ faultsVisible: true, faultsText: "2 faults" })
        const expected = { deviceChip: "deviceRequested", armButton: "armRequested", faultsBadge: "faultsRequested",
                           disarmButton: "disarmRequested", windowMinimize: "minimizeRequested",
                           windowMaximize: "maximizeRequested", windowClose: "closeRequested" }
        for (const name in expected) {
            const requests = spy(bar, expected[name])
            mouseClick(findChild(bar, name))
            compare(requests.count, 1, name)
        }
    }

    function test_window_buttons_leave_disarm_clear() {
        const bar = titleBar({ reason: "last: watchdog timeout · 18:20:11", unsaved: true, pendingReboot: true,
                               faultsVisible: true, faultsText: "2 active faults" })
        const centre = findChild(bar, "centreZone"), disarm = findChild(bar, "disarmButton")
        const left = findChild(bar, "leftZone"), controls = findChild(bar, "windowControls")
        for (const width of [1280, 1440, 1920, 2560]) {
            bar.width = width
            for (let mode = DLStatusBar.NoDevice; mode <= DLStatusBar.LinkLost; ++mode) {
                bar.mode = mode
                waitForRendering(bar, 50)
                const where = width + " px, mode " + mode
                verify(centre.x + centre.width < disarm.x, where)
                verify(disarm.x + disarm.width < controls.x, where)
                compare(controls.x + controls.width, width, where)
                verify(left.x + left.width <= centre.x, where)
                if (width >= 1920) fuzzyCompare(centreOffset(bar), 0, 1, where)
            }
        }
        // The device's name and the lease stay readable, whatever else goes.
        bar.width = 1280
        bar.leaseVisible = true
        bar.leaseVariant = DLLeaseChip.Ros
        const chip = findChild(bar, "deviceChip"), lease = findChild(bar, "leaseChip")
        chip.leftPadding += 0.4 // text widths are fractions on Linux
        for (let mode = DLStatusBar.Loading; mode <= DLStatusBar.LinkLost; ++mode) {
            bar.mode = mode
            waitForPolish(centre)
            waitForRendering(bar, 50)
            verify(chip.compact, "mode " + mode)
            verify(lease.mapToItem(left, lease.width, 0).x < left.width + 0.01, "mode " + mode)
            verify(centre.x + centre.width < disarm.x, "mode " + mode)
        }
        // With room for it, everything shows in full.
        bar.width = 2560
        waitForPolish(centre)
        waitForRendering(bar, 50)
        verify(!chip.compact && !bar.compactBadges)
        verify(!findChild(bar, "reasonText").truncated)
        bar.leaseVisible = false
        // The corner itself closes the window.
        const closes = spy(bar, "closeRequested")
        mouseClick(bar, bar.width - 1, 0)
        compare(closes.count, 1)
        bar.windowMaximized = true
        compare(findChild(bar, "windowMaximize").text, "Restore")
    }
}
