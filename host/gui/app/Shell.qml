import QtQuick
import QtQuick.Controls.Basic as Basic
import DriveLink.Style

Basic.ApplicationWindow {
    id: shell
    width: 1920; height: 1080
    minimumWidth: 1280; minimumHeight: 720
    visible: true
    // The status bar is the title bar (WindowFrame).
    flags: frame.native ? Qt.Window : Qt.Window | Qt.FramelessWindowHint
    title: qsTr("DriveLink")
    color: Theme.bgApp
    property int page: 0
    property bool drawerOpen: false
    property bool armPopoverOpen: false
    property string armRefusal
    property int layoutLoop: -1
    property bool quitWhenDisconnected: false
    property bool returnToConnect: false
    readonly property var backend: connection
    readonly property bool showConnectedPage: connection.ready || (connection.closing && connection.linked && !connection.loading)
    // The page under the status bar is blocked by a dialog, an overlay or the
    // file picker (modalOpen); DISARM in the status bar stays live above every one.
    readonly property bool updateDialogOpen: otaDialog.visible || auxUpdateDialog.visible || firmwareDialog.visible
    // An image review stays open under the picker while another image is chosen.
    readonly property bool imageReviewOpen: otaDialog.choosing || auxUpdateDialog.choosing
    // Every dialog and overlay that ends the picker.
    readonly property bool otherDialogOpen: dialog.visible || renameDialog.visible || resetDialog.visible || linkRebootDialog.visible || disconnectDialog.visible || layoutDialogs.anyOpen || layoutPage.panelDialogOpen || leaseDialogs.anyOpen
                                            || linkLostOverlay.visible || reconnectOverlay.visible || noticeOverlay.visible || appUpdateStarting || (updateDialogOpen && !imageReviewOpen)
    readonly property bool modalOpen: otherDialogOpen || imageReviewOpen || filePicker.active
    readonly property bool pickerInterrupted: connection.linkLost || connection.reconnecting || connection.closing
                                              || (connection.linked && !connection.ready)
                                              || connection.rebootNotice.visible === true
    onPickerInterruptedChanged: {
        if (!pickerInterrupted) return
        filePicker.cancel()
        // The image being read was chosen for the device that is gone.
        if (otaDialog.reading) otaDialog.cancel()
        if (auxUpdateDialog.reading) auxUpdateDialog.cancel()
    }
    onOtherDialogOpenChanged: if (otherDialogOpen) filePicker.cancel()
    readonly property FilePicker fileSelection: filePicker

    function openFilePicker(options: filePickerOptions, owner: QtObject, launcher: Item): int {
        if (otherDialogOpen || pickerInterrupted) return 0
        // Under a review only another image for it can be chosen.
        if (otaDialog.choosing && owner !== firmwareRequest) return 0
        if (auxUpdateDialog.choosing && owner !== auxImageRequest) return 0
        return filePicker.begin(options, owner, launcher)
    }
    // Updates of DriveLink itself: null in tests without them.
    readonly property var updater: typeof appUpdater === "undefined" ? null : appUpdater
    readonly property bool appUpdateStarting: updater !== null && updater.phase === "starting"
    // For apt's channel the device stays connected, but the prompt covers DISARM: nothing may be armed under it.
    readonly property bool passwordPrompt: updater !== null && updater.phase === "source"
    readonly property string appUpdateBlocked: underControl ? qsTr("Disarm the device first.")
        : connection.ota.active === true ? qsTr("Wait for the firmware update.")
        : connection.auxUpdate.active === true ? qsTr("Wait for the aux controller update.")
        : connection.tune.identifying ? qsTr("Wait for Tune to restore the previous mode.")
        : firmwareInstalling ? qsTr("Wait for the installation of the device's firmware.")
        : connection.closing || connection.loading ? qsTr("Wait for the connection.") : ""
    // The Firmware page: null in tests without it.
    readonly property var firmware: typeof firmwareUpdater === "undefined" ? null : firmwareUpdater
    readonly property bool firmwareInstalling: firmware !== null && firmware.installing
    // "install" or "back" while the device is disconnected for it.
    property string appUpdateWanted
    property bool leavingForUpdate: false
    // The device is disconnected before the setup starts, because the system can ask for an administrator for any time.
    function installAppUpdate(back) {
        if (appUpdateBlocked !== "") return
        const reason = updater.installBlocked(back)
        if (reason !== "") { notify(reason, DLToast.Fault); return }
        if (!connection.linked) { updater.install(back); return }
        appUpdateWanted = back ? "back" : "install"
        requestDisconnect(false, false)
    }
    // A toast covers nothing of an armed device's page: news waits.
    readonly property bool underControl: connection.arming || connection.armState === 1
    onUnderControlChanged: tellNews()
    function tellNews() {
        while (updater !== null && updater.news && !underControl) {
            const news = updater.tell()
            notify(news.text, news.tone)
        }
    }
    Connections {
        target: shell.updater
        function onNewsChanged() { Qt.callLater(shell.tellNews) }
        function onQuitRequested() { shell.leavingForUpdate = true; Qt.quit() }
    }
    // Remote mode (H3b-1): the lease as the status bar and banners show it.
    readonly property var lease: connection.lease || ({})
    readonly property bool remote: connection.remote
    // Shows the Clients and lease card (the lease chip, the revoked banner).
    function showClients() {
        if (!connection.ready || shell.modalOpen) return
        shell.page = 0
        devicePage.showClients()
    }
    property bool reviewOpen: false
    property alias layoutDialogs: layoutDialogs
    readonly property var pendingChanges: connection.layout.pendingChanges || []
    readonly property var deviceSettings: connection.deviceSettings || ({})
    property alias endpointField: connectPage.tcpField
    property alias statusBar: status
    property alias dialog: dialog
    property alias scrim: scrim
    // The connection sets up the live group only while Layout or the Aux page is shown.
    // The last pages are Firmware and Settings (the nav rail's footer items), also before connecting.
    readonly property var pageNames: ["device", "layout", "tune", "monitor", "auxControllers", "firmware", "settings"]
    readonly property int auxPage: 4
    readonly property int firmwarePage: 5
    readonly property int settingsPage: 6
    readonly property bool footerPage: page >= firmwarePage
    // Shown while the running or the pending layout has an aux controller.
    readonly property bool hasAux: ((connection.auxControllers || {}).rows || []).length > 0
    // Known only once the device is ready: a reboot into a layout without one leaves the page.
    readonly property bool auxGone: connection.ready && !hasAux
    onAuxGoneChanged: {
        if (!auxGone) return
        if (page === auxPage) page = 0
        if (previousPage === auxPage) previousPage = 0
    }
    function openInLayout(node) { connection.selectNode(node); page = 1 }
    property int previousPage: 0
    // Firmware and Settings open over the current page; their item, their close
    // button or another page item leads back.
    function openFooterPage(target) {
        if (!footerPage) previousPage = page
        page = target
    }
    function toggleFooterPage(target) {
        if (page === target) page = previousPage
        else openFooterPage(target)
    }
    function completeLayout() { page = 1; layoutDialogs.openAssignAll() }
    onPageChanged: {
        filePicker.cancel()
        connection.setPage(pageNames[page])
        if (firmware !== null) firmware.setShown(page === firmwarePage)
    }
    Component.onCompleted: {
        safetyKeys.setPickerScope(pickerSurface)
        connection.setPage(pageNames[page])
    }
    property alias toastCount: toasts.count
    property alias otaDialog: otaDialog
    property alias auxUpdateDialog: auxUpdateDialog
    // Nothing arms while an image is chosen, from the request until the picker
    // has closed: `requestingImage` covers the moment before the request is active.
    property bool requestingImage: false
    readonly property bool imagePickerOpen: requestingImage || firmwareRequest.active || auxImageRequest.active
    onImagePickerOpenChanged: connection.setImagePickerOpen(imagePickerOpen)
    function requestImage(request, title, applicationLabel, settingsKey, launcher) {
        requestingImage = true
        request.open({
            mode: FilePicker.OpenFile, title: title, actionLabel: qsTr("Choose"), settingsKey: settingsKey,
            filters: [{label: applicationLabel, patterns: ["*.bin"]}, {label: qsTr("All files"), patterns: ["*"]}]
        }, launcher)
        requestingImage = false
    }
    // Both choosers are offered only while disarmed, also from an open review.
    // Opens the firmware image picker (G3 "Choose image…").
    function chooseFirmware(launcher) {
        if (otaDialog.chooseBlocked !== "") return
        requestImage(firmwareRequest, qsTr("Choose a firmware image"), qsTr("DriveLink application"), "firmware-image", launcher)
    }
    // The same for the aux controller with this row key: a new update, or the unfinished one.
    function chooseAuxImage(node, launcher) {
        if (auxImageRequest.active) return
        auxUpdateDialog.node = node
        if (auxUpdateDialog.chooseBlocked !== "") return
        requestImage(auxImageRequest, qsTr("Choose an aux controller image"), qsTr("Aux controller application"), "aux-image", launcher)
    }
    // Choosing an image installs nothing: it is read in the background and
    // reviewed, and only the review's Install starts the update.
    FileRequest {
        id: firmwareRequest
        readonly property string device: connection.deviceId
        host: shell
        context: device
        onChosen: function(file) { otaDialog.choice = connection.inspectImage(file.toString()) }
    }
    FileRequest {
        id: auxImageRequest
        readonly property string target: connection.deviceId + " " + auxUpdateDialog.node
        host: shell
        context: target
        onChosen: function(file) { auxUpdateDialog.choice = connection.inspectAuxImage(auxUpdateDialog.node, file.toString()) }
    }

    function requestReboot(saveFirst) {
        if ((connection.linkTrial || {}).staged === true) {
            linkRebootDialog.saveFirst = saveFirst
            linkRebootDialog.open()
            return
        }
        if (saveFirst) connection.saveAndReboot()
        else connection.reboot()
    }
    function cancelOverlay() {
        filePicker.cancel()
        drawerOpen = false; armPopoverOpen = false; reviewOpen = false
        dialog.reject(); renameDialog.reject(); resetDialog.reject(); linkRebootDialog.reject(); disconnectDialog.reject(); layoutDialogs.cancel(); leaseDialogs.closeAll()
        // Esc closes the image choice; a running update is never aborted by Esc.
        if (otaDialog.choosing) otaDialog.cancel()
        if (auxUpdateDialog.choosing) auxUpdateDialog.cancel()
        if (firmwareDialog.choosing) firmwareDialog.cancel()
    }
    function notify(message, tone) {
        if (toasts.count >= 4) toasts.remove(0)
        toasts.append({"message": message, "modelTone": tone})
    }
    function requestDisconnect(quitting, confirmed) {
        filePicker.cancel()
        if (connection.tune.identifying) {
            if (quitting) shell.notify(qsTr("Wait for Tune to restore the previous mode, then close DriveLink again."), DLToast.Info)
            return
        }
        if (connection.closing) {
            if (quitting) shell.quitWhenDisconnected = true
            return
        }
        if (!confirmed && connection.linked && (connection.controllingMotion || connection.unsaved || connection.auxUpdate.active === true)) {
            disconnectDialog.quitting = quitting
            disconnectDialog.open()
            return
        }
        shell.quitWhenDisconnected = quitting
        // For an update Settings stays open: it shows why one failed.
        shell.returnToConnect = !quitting && appUpdateWanted === ""
        connection.disconnectDevice()
    }
    onClosing: function(event) {
        if (shell.firmwareInstalling) {
            event.accepted = false
            shell.notify(qsTr("Wait until the firmware is installed, or abort it, then close DriveLink again."), DLToast.Info)
            return
        }
        if (shell.appUpdateStarting && !shell.leavingForUpdate) {
            event.accepted = false
            return
        }
        if (connection.linked || connection.loading || connection.closing) {
            event.accepted = false
            shell.requestDisconnect(true, false)
        }
    }
    Connections {
        target: connection
        function onNotification(text, tone) { shell.notify(text, tone) }
        function onDisconnected() {
            filePicker.cancel()
            if (disconnectDialog.visible) disconnectDialog.reject()
            if (shell.quitWhenDisconnected) Qt.quit()
            else if (shell.appUpdateWanted !== "") {
                const back = shell.appUpdateWanted === "back"
                shell.appUpdateWanted = ""
                shell.updater.install(back)
            }
            else if (shell.returnToConnect) {
                shell.returnToConnect = false
                shell.cancelOverlay()
                shell.previousPage = 0
                shell.page = 0
            }
        }
        function onArmRefused(reason) { shell.armRefusal = reason; shell.armPopoverOpen = true }
        function onImageInspected(image) { if (otaDialog.reading) otaDialog.choice = image }
        function onAuxImageInspected(image) { if (auxUpdateDialog.reading) auxUpdateDialog.choice = image }
    }
    Connections {
        target: safetyKeys
        function onEscapeRequested() { shell.cancelOverlay() }
        function onPickerEscapeRequested() { pickerSurface.requestEscape() }
        function onPageRequested(page) { if (connection.ready && !shell.modalOpen && page < shell.firmwarePage) shell.page = page }
    }
    readonly property bool maximized: visibility === Window.Maximized
    function toggleMaximized() { if (maximized) showNormal(); else showMaximized() }
    WindowFrame {
        id: frame
        window: shell
        maximizeButton: status.maximizeButton
        onMaximizeRequested: shell.toggleMaximized()
        onEscapePressed: safetyKeys.windowDragEscape(shell)
    }
    WindowEdges {
        objectName: "windowEdges"
        anchors.fill: parent
        z: 100
        window: shell
        visible: !frame.native && shell.visibility === Window.Windowed
    }
    DLStatusBar {
        id: status
        windowControls: true
        windowMaximized: shell.maximized
        maximizeHovered: frame.maximizeHovered
        maximizePressed: frame.maximizePressed
        onMoveRequested: shell.startSystemMove()
        onMinimizeRequested: shell.showMinimized()
        onMaximizeRequested: shell.toggleMaximized()
        onCloseRequested: shell.close()
        objectName: "statusBar"
        disarmEscapeHint: !pickerSurface.activeFocus
        anchors.top: parent.top; width: parent.width
        z: 20
        mode: !shell.backend.linked ? (shell.backend.linkLost ? DLStatusBar.LinkLost
                                      : shell.backend.reconnecting ? DLStatusBar.Loading : DLStatusBar.NoDevice)
            : shell.backend.loading ? DLStatusBar.Loading
            : shell.backend.safeMode ? DLStatusBar.SafeMode
            : shell.backend.arming ? DLStatusBar.Arming
            : shell.backend.armState === 1 ? DLStatusBar.Armed
            : shell.backend.armState === 2 ? DLStatusBar.Fault : DLStatusBar.Disarmed
        deviceName: shell.backend.deviceName
        deviceId: shell.backend.deviceId
        link: shell.remote ? DLDeviceChip.Agent : DLDeviceChip.Serial
        connection: shell.remote ? qsTr("%1 · %2").arg((shell.backend.agent || {}).address || "").arg((shell.backend.agent || {}).device || "")
                                 : (shell.backend.endpoint.startsWith("serial://") && shell.backend.baud > 0
                                    ? shell.backend.endpoint.slice(9) + " · " + shell.backend.baud
                                    : shell.backend.endpoint)
        // G6: the lease chip beside the device identity; it leads to Device > Clients and lease.
        leaseVisible: shell.remote
        leaseVariant: shell.lease.chip !== undefined ? shell.lease.chip : DLLeaseChip.Available
        // G6: "Lease: ROS" for ROS; another GUI by its name.
        leaseHolderName: shell.lease.chip === DLLeaseChip.Other ? (shell.lease.holderName || "") : ""
        onLeaseClicked: shell.showClients()
        // While an update runs the centre names its step (G3 frames); remote
        // observers see who drives, or that ARM needs the lease (G6).
        reason: shell.firmwareInstalling ? qsTr("Installing firmware")
              : shell.backend.closing ? qsTr("Disconnecting…")
              : shell.backend.ota.active === true ? qsTr("Firmware update · %1").arg(shell.backend.ota.phase)
              : shell.backend.auxUpdate.active === true ? qsTr("Aux controller update · %1").arg(shell.backend.auxUpdate.stage)
              : shell.remote && !shell.lease.mine && shell.lease.holderId && shell.backend.armState === 1
                ? qsTr("driven by %1").arg(shell.lease.holderName)
              : shell.remote && !shell.lease.mine && shell.backend.armState === 0 && shell.backend.ready
                ? qsTr("ARM needs lease")
              : shell.backend.reason
        armEnabled: shell.backend.armEnabled && !shell.passwordPrompt
        armBlockedReason: shell.passwordPrompt ? qsTr("Close Ubuntu's password prompt first.") : shell.backend.armBlockedReason
        ackEnabled: shell.backend.ackEnabled
        ackBlockedReason: shell.backend.ackBlockedReason
        pendingReboot: shell.backend.pendingReboot
        unsaved: shell.backend.unsaved
        configActionsVisible: true
        saveEnabled: !shell.backend.actionBlocked.save
        saveBlockedReason: shell.backend.actionBlocked.save || ""
        revertEnabled: !shell.backend.actionBlocked.revert
        revertBlockedReason: shell.backend.actionBlocked.revert || ""
        // Badge rule (H2b): active faults only; history stays in the drawer.
        faultsVisible: shell.backend.activeFaults > 0
        faultsActive: true
        faultsText: shell.backend.activeFaults === 1 ? qsTr("1 active fault")
                  : qsTr("%1 active faults").arg(shell.backend.activeFaults)
        onDisarmRequested: { shell.backend.disarm(); safetyKeys.cancelEdit() }
        onArmRequested: if (!shell.passwordPrompt) shell.backend.arm()
        onAckFaultRequested: shell.backend.acknowledge()
        onSaveRequested: shell.backend.save()
        onRevertRequested: shell.backend.revert()
        onFaultsRequested: shell.drawerOpen = !shell.drawerOpen
        onDeviceRequested: if (shell.backend.ready) shell.page = 0
    }
    Item {
        id: body
        anchors.top: status.bottom; anchors.bottom: parent.bottom; width: parent.width
        // A destroyed/disabled launcher must not restore a stale page editor.
        Item { id: pickerFallbackFocus; objectName: "pickerFallbackFocus" }
        DLNavRail {
            id: nav
            height: parent.height
            enabled: !filePicker.active
            pagesEnabled: connection.ready && !connection.closing && !shell.modalOpen
            footerEnabled: !connection.closing && !shell.modalOpen
            currentIndex: shell.page
            model: [{text: qsTr("Device"), icon: "cpu", objectName: "navDevice"}, {text: qsTr("Layout"), icon: "workflow", objectName: "navLayout"},
                    {text: qsTr("Tune"), icon: "sliders-horizontal", objectName: "navTune"}, {text: qsTr("Monitor"), icon: "chart-line", objectName: "navMonitor"},
                    {text: qsTr("Aux"), icon: "network", objectName: "navAuxControllers", visible: shell.hasAux}]
            footerModel: [{text: qsTr("Firmware"), icon: "download", objectName: "navFirmware"},
                          {text: qsTr("Settings"), icon: "settings", objectName: "navSettings", marked: shell.updater !== null && shell.updater.marked}]
            footerActions: DLReasonHover {
                id: disconnectHover
                visible: connection.linked && !connection.loading
                tooltipOnRight: true
                reason: connection.tune.identifying ? qsTr("Wait for Tune to restore the previous mode.") : ""
                DLNavItem {
                    objectName: "navDisconnect"
                    text: qsTr("Disconnect")
                    iconName: "unplug"
                    enabled: !connection.tune.identifying
                    Accessible.role: Accessible.Button
                    Accessible.description: disconnectHover.reason
                    onClicked: shell.requestDisconnect(false, false)
                }
            }
            onActivated: function(index) { if (index >= shell.firmwarePage) shell.toggleFooterPage(index); else shell.page = index }
        }
        Item {
            id: content
            anchors.left: nav.right; anchors.right: parent.right; height: parent.height
            enabled: !shell.modalOpen && !connection.closing
            // Both banners stack above the page.
            readonly property real bannersHeight: (banner.visible ? banner.height : 0) + (remoteBanner.visible ? remoteBanner.height : 0)
            DLBanner {
                id: banner
                objectName: "shellBanner"
                width: parent.width
                visible: connection.ready && (connection.safeMode || connection.pendingReboot)
                tone: connection.safeMode ? DLBanner.Fault : DLBanner.Pending
                title: connection.safeMode ? qsTr("Device is in safe mode") : qsTr("Changes require a reboot")
                message: connection.safeMode
                    ? qsTr("It booted after repeated crashes: no loop runs and ARM is unavailable. Params and the layout can still be edited.")
                    : (shell.deviceSettings.savedThenDiscarded ? qsTr("Saved settings are waiting for a reboot. ") : "")
                      + (shell.pendingChanges.length > 0 ? (shell.pendingChanges.length === 1 ? qsTr("1 staged change. ")
                                                         : qsTr("%1 staged changes. ").arg(shell.pendingChanges.length)) : "")
                      + (connection.unsaved ? qsTr("Save first, or the changes are lost at the reboot.") : "")
                action1Text: !connection.safeMode && shell.pendingChanges.length > 0 ? qsTr("Review") : ""
                action2Text: connection.safeMode ? qsTr("Exit safe mode")
                           : connection.unsaved ? qsTr("Save and reboot") : qsTr("Reboot")
                action3Text: !connection.safeMode && shell.pendingChanges.length > 0 ? qsTr("Discard all") : ""
                onActionTriggered: function(index) {
                    if (index === 0) { shell.reviewOpen = !shell.reviewOpen; return }
                    if (index === 2) { shell.reviewOpen = false; layoutDialogs.openDiscard(); return }
                    if (connection.safeMode) connection.exitSafeMode()
                    else if (connection.unsaved) shell.requestReboot(true)
                    else shell.requestReboot(false)
                }
            }
            // G6: lease revoked (until acknowledged), else ROS driving.
            DLBanner {
                id: remoteBanner
                objectName: "remoteBanner"
                width: parent.width
                y: banner.visible ? banner.height : 0
                visible: connection.ready && shell.remote && (shell.lease.revoked === true || shell.lease.ros === true)
                tone: shell.lease.revoked ? DLBanner.Info : DLBanner.Armed
                iconName: shell.lease.revoked ? "info" : "radio"
                title: shell.lease.revoked ? qsTr("Lease revoked") : qsTr("ROS is driving")
                message: shell.lease.revoked
                    ? (shell.lease.revokedBy ? qsTr("%1 now holds the lease. This GUI can still observe.").arg(shell.lease.revokedBy)
                                             : qsTr("Another client took the lease. This GUI can still observe."))
                    : qsTr("Param edits apply live while %1 controls the robot.").arg(shell.lease.holderName || qsTr("ROS"))
                action1Text: shell.lease.revoked ? qsTr("Clients and lease") : qsTr("Take lease…")
                onActionTriggered: function(index) {
                    if (shell.lease.revoked) { connection.acknowledgeRevoked(); shell.showClients() }
                    else leaseDialogs.requestTake()
                }
            }
            ConnectPage {
                id: connectPage
                anchors.fill: parent
                backend: shell.backend
                visible: (connection.loading || !connection.linked) && !connection.linkLost && !connection.reconnecting && !shell.footerPage
                onFirmwareRequested: shell.openFooterPage(shell.firmwarePage)
            }
            // A Boot in place reloads the model on the same link.
            DLCheckItem {
                objectName: "reloading"
                anchors.centerIn: parent
                width: 420
                visible: connection.linked && !connection.loading && !connection.ready && !connection.closing && !shell.footerPage
                status: DLCheckItem.Active
                label: qsTr("Reloading the device model")
                detail: qsTr("The device rebooted; DISARM stays available.")
            }
            // Built only while shown: it holds the long notices text.
            Loader {
                id: settingsLoader
                anchors.fill: parent
                anchors.topMargin: content.bannersHeight
                active: shell.page === shell.settingsPage
                sourceComponent: SettingsPage {
                    updater: shell.updater
                    updateBlocked: shell.appUpdateBlocked
                    onInstallRequested: function(back) { shell.installAppUpdate(back) }
                    onCloseRequested: shell.toggleFooterPage(shell.settingsPage)
                    onCopied: function(what) { shell.notify(qsTr("%1 copied").arg(what), 1) }
                }
            }
            Loader {
                anchors.fill: parent
                anchors.topMargin: content.bannersHeight
                active: shell.page === shell.firmwarePage && shell.firmware !== null
                sourceComponent: FirmwarePage {
                    firmware: shell.firmware
                    backend: shell.backend
                    onInstallRequested: firmwareDialog.ask()
                    onSettingsRequested: shell.openFooterPage(shell.settingsPage)
                    onAssignAllRequested: shell.completeLayout()
                    onCloseRequested: shell.toggleFooterPage(shell.firmwarePage)
                }
            }
            Item {
                anchors.fill: parent
                anchors.topMargin: content.bannersHeight
                visible: shell.showConnectedPage && !shell.footerPage
                DevicePage {
                    id: devicePage
                    anchors.fill: parent
                    visible: shell.page === 0
                    backend: shell.backend
                    onRenameRequested: renameDialog.open()
                    onFactoryResetRequested: resetDialog.open()
                    onRebootRequested: function(saveFirst) { shell.requestReboot(saveFirst) }
                    onFaultsRequested: shell.drawerOpen = true
                    // A loop is an instance of the built-in loop type (0x05).
                    onLoopRequested: function(loopId) { shell.layoutLoop = loopId; shell.openInLayout("5:" + loopId) }
                    onUpdateRequested: function(launcher) { shell.chooseFirmware(launcher) }
                    onFirmwareRequested: shell.openFooterPage(shell.firmwarePage)
                    onTakeLeaseRequested: leaseDialogs.requestTake()
                    onReleaseLeaseRequested: leaseDialogs.requestRelease()
                }
                LayoutPage {
                    id: layoutPage
                    anchors.fill: parent
                    dialogParent: body
                    visible: shell.page === 1
                    backend: shell.backend
                    pickerHost: shell
                    onAddInstanceRequested: layoutDialogs.openAddInstance()
                    onAddLoopRequested: layoutDialogs.openAddLoop()
                    onHardwareAllocationRequested: layoutDialogs.openHardwareAllocation()
                    onAssignAllRequested: layoutDialogs.openAssignAll()
                    onLabelRequested: function(key, label) { layoutDialogs.openLabel(key, label) }
                    onPlotRequested: function(key) { connection.monitor.plotNode(key); shell.page = 3 }
                    onAuxRequested: function(key) { connection.selectAux(key); shell.page = shell.auxPage }
                }
                MonitorPage {
                    anchors.fill: parent
                    visible: shell.page === 3
                    backend: shell.backend
                    blocked: shell.modalOpen || shell.drawerOpen || shell.armPopoverOpen || shell.reviewOpen
                }
                AuxControllersPage {
                    anchors.fill: parent
                    visible: shell.page === shell.auxPage
                    backend: shell.backend
                    onUpdateRequested: function(node, launcher) { shell.chooseAuxImage(node, launcher) }
                    onLayoutRequested: function(node) { shell.openInLayout(node) }
                    onFirmwareRequested: shell.openFooterPage(shell.firmwarePage)
                }
                TunePage {
                    anchors.fill: parent
                    visible: shell.page === 2
                    backend: shell.backend
                    pickerHost: shell
                    blocked: shell.modalOpen || shell.drawerOpen || shell.armPopoverOpen || shell.reviewOpen
                }
            }
        }
        FaultsDrawer {
            id: drawer
            anchors.right: parent.right; height: parent.height; width: 480
            visible: shell.drawerOpen && (connection.ready || connection.linkLost)
            enabled: !shell.modalOpen
            backend: shell.backend
            onCloseRequested: shell.drawerOpen = false
        }
        // G3 "ARM refused": under the status bar's Arm button, with a fix
        // link per failed check.
        Popover {
            id: armPopover
            objectName: "armPopover"
            anchors.right: parent.right; anchors.rightMargin: Theme.space24
            y: Theme.space8; z: 5
            width: 440
            visible: shell.armPopoverOpen && connection.ready && !shell.modalOpen
            border.color: Theme.stateFault
            title: qsTr("ARM refused")
            titleColor: Theme.stateFault
            spacing: Theme.space12
            onCloseRequested: shell.armPopoverOpen = false
            Text {
                width: parent.width; wrapMode: Text.Wrap
                text: shell.armRefusal
                font: Theme.fontBodyDefault; color: Theme.textPrimary
            }
            Repeater {
                model: connection.armChecks.filter(c => c.state === "fail")
                DLCheckItem {
                    required property var modelData
                    width: parent.width
                    status: DLCheckItem.Fail
                    label: modelData.label
                    detail: modelData.detail
                }
            }
            Row {
                spacing: Theme.space8
                DLButton {
                    text: qsTr("Open faults")
                    onClicked: { shell.armPopoverOpen = false; shell.drawerOpen = true }
                }
                DLButton {
                    text: qsTr("Device page")
                    onClicked: { shell.armPopoverOpen = false; shell.page = 0 }
                }
            }
        }
        // G4 "Review pending changes": every staged change, old -> new.
        Popover {
            id: reviewPopover
            objectName: "reviewPopover"
            anchors.right: parent.right; anchors.rightMargin: Theme.space24
            y: banner.height + Theme.space8; z: 5
            width: 560
            visible: shell.reviewOpen && connection.ready && banner.visible && shell.pendingChanges.length > 0 && !shell.modalOpen
            border.color: Theme.statePending
            title: qsTr("Pending changes")
            spacing: Theme.space8
            onCloseRequested: shell.reviewOpen = false
            Text {
                width: parent.width; wrapMode: Text.Wrap
                text: qsTr("Applied by Save and a reboot. Discard all drops every one; there is no per-change undo.")
                font: Theme.fontCaption; color: Theme.textSecondary
            }
            Repeater {
                model: shell.pendingChanges
                delegate: PendingChangeText { width: reviewPopover.contentWidth }
            }
        }
        Rectangle {
            id: scrim
            objectName: "pageScrim"
            anchors.fill: parent
            color: Theme.bgScrim
            visible: shell.modalOpen
            MouseArea {anchors.fill: parent; acceptedButtons: Qt.AllButtons; onWheel: function(wheel) {wheel.accepted = true}}
        }
        // Before the picker, which opens above a review to choose another image.
        OtaDialog {
            id: otaDialog
            anchors.centerIn: parent
            enabled: !filePicker.active
            backend: shell.backend
            onChooseAnother: function(launcher) { shell.chooseFirmware(launcher) }
            onDismissed: connection.cancelInspection()
        }
        AuxUpdateDialog {
            id: auxUpdateDialog
            anchors.centerIn: parent
            enabled: !filePicker.active
            backend: shell.backend
            onChooseAnother: function(launcher) { shell.chooseAuxImage(node, launcher) }
            onDismissed: connection.cancelInspection()
        }
        FirmwareDialog {
            id: firmwareDialog
            anchors.centerIn: parent
            firmware: shell.firmware ?? ({plan: {}, job: {}, blocked: "", backup: true})
            backend: shell.backend
            onAssignAllRequested: shell.completeLayout()
        }
        FilePicker {
            id: filePicker
            settings: typeof appSettings === "undefined" ? null : appSettings
            onFinished: function(requestId, url, launcher) {
                if (shell.otherDialogOpen || shell.pickerInterrupted) return
                if (launcher && launcher.enabled && launcher.visible && launcher !== pickerSurface)
                    launcher.forceActiveFocus(Qt.OtherFocusReason)
                else
                    pickerFallbackFocus.forceActiveFocus(Qt.OtherFocusReason)
            }
        }
        FilePickerSurface {
            id: pickerSurface
            anchors.centerIn: parent
            picker: filePicker
        }
        // Flow 11: link lost over the last known state, with Retry/Disconnect
        // (or the Not reachable recovery overlay after a link-change trial).
        Card {
            id: linkLostOverlay
            objectName: "linkLostOverlay"
            anchors.centerIn: parent
            width: 560
            readonly property var trial: connection.linkTrial || ({})
            readonly property bool linkFailed: trial.notReachable === true
            visible: connection.linkLost && !connection.linked && !connection.loading && !connection.reconnecting && !shell.updateDialogOpen
            title: linkFailed ? qsTr("Device not reachable after link change") : qsTr("Link lost")
            Text {
                width: parent.width; wrapMode: Text.Wrap
                text: linkLostOverlay.linkFailed
                    ? qsTr("No device answered on %1 or %2 before the trial window ended.").arg(linkLostOverlay.trial.notReachableNew || "").arg(linkLostOverlay.trial.notReachableOld || "")
                    : qsTr("%1 stopped answering on %2. The device disarms itself when its command watchdog expires; nothing is sent until you reconnect.")
                        .arg(connection.deviceName || connection.deviceId || qsTr("The device")).arg(connection.endpoint)
                font: Theme.fontBodyDefault; color: Theme.textSecondary
            }
            InfoRow {
                visible: linkLostOverlay.linkFailed
                label: qsTr("Previous link")
                value: linkLostOverlay.trial.notReachableOld || ""
            }
            InfoRow {
                visible: linkLostOverlay.linkFailed
                label: qsTr("Attempted link")
                value: linkLostOverlay.trial.notReachableNew || ""
            }
            Text {
                objectName: "linkRecoveryHint"
                width: parent.width; wrapMode: Text.Wrap
                visible: linkLostOverlay.linkFailed
                text: linkLostOverlay.trial.notReachableTransport
                    ? qsTr("The board changed its host link to %1. Open that port and confirm the link within 120 s of the reboot, or the board returns to %2.")
                        .arg(linkLostOverlay.trial.notReachableNew || "").arg(linkLostOverlay.trial.notReachableOld || "")
                    : (linkLostOverlay.trial.notReachablePins
                       ? qsTr("Check the UART wiring or move the wires back to the previous pins. ") : "")
                    + qsTr("Press Reset or power-cycle the board so an unconfirmed trial reverts. If the confirmed link is unreachable, erase the NVS partition over USB with esptool (clears all saved settings) so the board returns to 921600 on TX 43 / RX 44.")
                font: Theme.fontCaption; color: Theme.textSecondary
            }
            Text {
                width: parent.width; wrapMode: Text.Wrap
                visible: text.length > 0 && !linkLostOverlay.linkFailed
                text: connection.lastError.text || ""
                font: Theme.fontCaption; color: Theme.stateFault
            }
            Row {
                spacing: Theme.space8
                DLButton {
                    objectName: "retryButton"
                    kind: DLButton.Primary
                    text: linkLostOverlay.linkFailed ? qsTr("Retry (Auto baud)") : qsTr("Retry")
                    iconName: "refresh-cw"
                    onClicked: connection.retry()
                }
                DLButton { objectName: "lostDisconnect"; text: qsTr("Disconnect"); onClicked: connection.disconnectDevice() }
            }
        }
        Card {
            id: reconnectOverlay
            objectName: "reconnectOverlay"
            anchors.centerIn: parent
            width: 560
            readonly property var trial: connection.linkTrial || ({})
            readonly property bool linkWait: trial.waiting === true
            visible: connection.reconnecting && !shell.updateDialogOpen
            title: linkWait
                ? (trial.throughAgent ? qsTr("Reconnecting through agent (link trial)") : qsTr("Reconnecting (link trial)"))
                : qsTr("Device is rebooting")
            actions: DLBadge {
                objectName: "reconnectTrialCountdown"
                visible: reconnectOverlay.linkWait
                text: qsTr("%1 s left").arg(Math.ceil(Math.max(0, reconnectOverlay.trial.remainingMs || 0) / 1000))
                tone: DLBadge.Armed
            }
            DLProgressBar {
                visible: reconnectOverlay.linkWait
                width: parent.width
                value: reconnectOverlay.trial.progress || 0
            }
            InfoRow {
                visible: reconnectOverlay.linkWait
                label: qsTr("Previous link")
                value: reconnectOverlay.trial.oldText || ""
            }
            InfoRow {
                visible: reconnectOverlay.linkWait
                label: qsTr("Trial link")
                value: reconnectOverlay.trial.newText || ""
            }
            Callout {
                objectName: "moveWiresCallout"
                visible: reconnectOverlay.linkWait && reconnectOverlay.trial.pinsChanged === true
                color: Theme.stateArmedSubtle
                tone: Theme.stateArmed
                iconName: "triangle-alert"
                Text {
                    width: parent.width
                    wrapMode: Text.Wrap
                    text: qsTr("Move the UART wires to TX %1 / RX %2 now so DriveLink can confirm the trial before it reverts.")
                        .arg(reconnectOverlay.trial.nextTx || 0).arg(reconnectOverlay.trial.nextRx || 0)
                    font: Theme.fontBodyDefault; color: Theme.textPrimary
                }
            }
            DLCheckItem {
                width: parent.width
                status: DLCheckItem.Active
                label: reconnectOverlay.linkWait
                    ? (reconnectOverlay.trial.throughAgent
                       ? qsTr("Waiting for %1 to reconnect").arg(reconnectOverlay.trial.agentAddress || qsTr("the agent"))
                       : qsTr("Auto-detecting serial link on %1").arg(connection.endpoint))
                    : qsTr("Reconnecting to %1").arg(connection.endpoint)
                detail: reconnectOverlay.linkWait
                    ? (reconnectOverlay.trial.throughAgent
                       ? qsTr("The agent reconnects with auto-baud and confirms the trial once the same device answers.")
                       : qsTr("Trying the new rate first; the board reverts automatically if the trial expires."))
                    : qsTr("The reboot request is not repeated; only the link is reopened.")
            }
            DLButton { objectName: "stopReconnectButton"; text: qsTr("Stop and disconnect"); onClicked: connection.disconnectDevice() }
        }
        // Until the setup runs, or the packages are installed: the system can ask for an administrator meanwhile. Then the app
        // closes.
        Card {
            id: appUpdateOverlay
            objectName: "appUpdateOverlay"
            anchors.centerIn: parent
            width: 560
            visible: shell.appUpdateStarting
            readonly property bool ubuntu: shell.updater !== null && shell.updater.ubuntu
            title: ubuntu ? qsTr("Installing") : qsTr("Starting the setup")
            Text {
                width: parent.width; wrapMode: Text.Wrap
                text: appUpdateOverlay.ubuntu
                    ? qsTr("Ubuntu asks for the password of an administrator, and then installs the packages. DriveLink starts again when they are installed. Other DriveLink windows go on with the version they have.")
                    : qsTr("DriveLink closes as soon as the setup runs, and starts again when it is done. Windows may ask for your permission first.")
                font: Theme.fontBodyDefault; color: Theme.textSecondary
            }
            DLProgressBar { width: parent.width; indeterminate: true }
        }
        // Flow 11: device rebooted and model reloaded, with what was lost.
        Card {
            id: noticeOverlay
            objectName: "rebootNotice"
            anchors.centerIn: parent
            width: 560
            // After an update the dialog reports first; the notice follows it.
            visible: connection.ready && connection.rebootNotice.visible === true && !shell.updateDialogOpen
            title: connection.rebootNotice.expected ? qsTr("Device rebooted") : qsTr("Device rebooted unexpectedly")
            InfoRow { label: qsTr("Requested"); value: connection.rebootNotice.cause || qsTr("No") }
            InfoRow { label: qsTr("Reset reason"); value: connection.rebootNotice.reason || "" }
            Text {
                width: parent.width; wrapMode: Text.Wrap
                text: (connection.rebootNotice.lost || []).length > 0
                    ? qsTr("These unsaved changes were lost:") : qsTr("No unsaved changes were lost. The device model was reloaded.")
                font: Theme.fontBodyDefault; color: Theme.textSecondary
            }
            Repeater {
                model: connection.rebootNotice.lost || []
                Text {
                    required property string modelData
                    width: parent.width; elide: Text.ElideRight
                    text: "•  " + modelData
                    font: Theme.fontBodyDefault; color: Theme.textPrimary
                }
            }
            DLButton { objectName: "noticeOk"; kind: DLButton.Primary; text: qsTr("OK"); onClicked: connection.dismissRebootNotice() }
        }
        LayoutDialogs {
            id: layoutDialogs
            backend: shell.backend
            dialogParent: body
        }
        // G6 take, release, live-edit and revoked dialogs (not Qt modal: DISARM stays live).
        LeaseDialogs {
            id: leaseDialogs
            anchors.fill: parent
            backend: shell.backend
            onViewClientsRequested: shell.showClients()
        }
        DLDialog {
            id: dialog
            objectName: "shellDialog"
            parent: body
            title: qsTr("DriveLink")
        }
        DLDialog {
            id: renameDialog
            objectName: "renameDialog"
            parent: body
            title: qsTr("Rename device")
            text: qsTr("Up to 16 bytes of UTF-8, without control characters. Names need not be unique; an empty name shows the device id. The name applies now; Save keeps it after a reboot.")
            acceptText: qsTr("Rename")
            readonly property string problem: connection.nameProblem(nameField.text)
            acceptEnabled: problem.length === 0 && nameField.text !== connection.deviceName
            onAboutToShow: { nameField.text = connection.deviceName; nameField.selectAll(); nameField.forceActiveFocus() }
            onAccepted: connection.rename(nameField.text)
            extra: [
                DLTextField {
                    id: nameField
                    objectName: "nameField"
                    width: parent ? parent.width : 400
                    placeholderText: connection.deviceId
                    error: renameDialog.problem.length > 0
                    onAccepted: if (renameDialog.acceptEnabled) renameDialog.accept()
                },
                Text {
                    width: parent ? parent.width : 400
                    text: renameDialog.problem.length > 0 ? renameDialog.problem
                        : qsTr("%1 of 16 bytes").arg(encodeURIComponent(nameField.text).replace(/%[0-9A-F]{2}/g, "x").length)
                    font: Theme.fontCaption
                    color: renameDialog.problem.length > 0 ? Theme.stateFault : Theme.textSecondary
                }
            ]
        }
        DLDialog {
            id: resetDialog
            objectName: "resetDialog"
            parent: body
            destructive: true
            title: qsTr("Factory reset")
            text: qsTr("Erase the saved layout, params and name of %1, then reboot it with the factory layout. This cannot be undone.")
                .arg(connection.deviceName || connection.deviceId)
            acceptText: qsTr("Erase and reboot")
            confirmationText: qsTr("I understand the saved configuration is erased")
            acceptEnabled: confirmed
            onAboutToShow: confirmed = false
            onAccepted: connection.factoryReset()
        }
        DLDialog {
            id: linkRebootDialog
            objectName: "linkRebootDialog"
            parent: body
            property bool saveFirst: true
            readonly property var trial: connection.linkTrial || ({})
            title: saveFirst ? qsTr("Save and reboot into new serial link?") : qsTr("Reboot into new serial link?")
            text: {
                const from = trial.runningText || ""
                const to = trial.nextText || ""
                const secs = trial.trialSeconds || 30
                let msg = qsTr("The serial link will change from %1 to %2 on a %3 s trial. If DriveLink cannot confirm the new link in time, the board automatically reverts to %1.")
                    .arg(from).arg(to).arg(secs)
                if (trial.transportChanged === true) {
                    msg += "\n\n" + qsTr("This changes the host link: after the reboot, connect to the board on its new port and confirm the link there.")
                } else if (trial.pinsChanged === true) {
                    msg += "\n\n" + qsTr("Pins changed: move the UART wires from TX %1 / RX %2 to TX %3 / RX %4 right after the reboot.")
                        .arg(trial.runningTx || 0).arg(trial.runningRx || 0).arg(trial.nextTx || 0).arg(trial.nextRx || 0)
                }
                if (!saveFirst && connection.unsaved) {
                    msg += "\n\n" + qsTr("Note: unsaved staged changes are dropped by a plain Reboot unless saved first.")
                }
                return msg
            }
            acceptText: saveFirst ? qsTr("Save and reboot") : qsTr("Reboot")
            onAccepted: {
                if (saveFirst) connection.saveAndReboot()
                else connection.reboot()
            }
        }
        DLDialog {
            id: disconnectDialog
            objectName: "disconnectDialog"
            parent: body
            property bool quitting: false
            readonly property string targetName: connection.deviceName || connection.deviceId || qsTr("the device")
            readonly property string unsavedWarning: qsTr("Unsaved changes stay on the device until it reboots. You can save them after reconnecting.")
            readonly property string controlWarning: shell.remote
                ? (quitting ? qsTr("Quitting disconnects %1 and releases this GUI’s control lease. The agent disarms the device when the lease ends.").arg(targetName)
                            : qsTr("Disconnecting releases this GUI’s control lease. The agent disarms the device when the lease ends."))
                : (quitting ? qsTr("Quitting disconnects %1, stops this GUI’s control and sends DISARM to the device.").arg(targetName)
                            : qsTr("Disconnecting stops this GUI’s control and sends DISARM to the device."))
            title: quitting ? qsTr("Quit DriveLink?") : qsTr("Disconnect from %1?").arg(targetName)
            acceptText: quitting ? qsTr("Quit") : qsTr("Disconnect")
            destructive: connection.controllingMotion
            readonly property string auxWarning: qsTr("The running aux controller update is aborted first. An aux whose firmware is already erased waits in its bootloader; the same image goes on from there later.")
            text: [destructive ? controlWarning : quitting ? qsTr("Quitting disconnects %1.").arg(targetName) : "",
                   connection.auxUpdate.active === true ? auxWarning : "",
                   connection.unsaved ? unsavedWarning : ""].filter(t => t.length > 0).join("\n\n")
            onAccepted: {
                // The status bar stays usable behind this dialog, so the device can be armed by now.
                if (!quitting && shell.appUpdateWanted !== "" && shell.appUpdateBlocked !== "") {
                    shell.notify(shell.appUpdateBlocked, DLToast.Fault)
                    shell.appUpdateWanted = ""
                    return
                }
                shell.requestDisconnect(quitting, true)
            }
            onRejected: shell.appUpdateWanted = ""
        }
    }
    ListModel {id: toasts}
    Column {
        anchors.right: parent.right; anchors.bottom: parent.bottom
        anchors.margins: Theme.space24; spacing: Theme.space8; z: 30
        Repeater {
            model: toasts
            DLToast {
                objectName: "shellToast"
                required property int index
                required property string message
                required property int modelTone
                text: message
                tone: modelTone
                onDismissed: toasts.remove(index)
            }
        }
    }
}
