import QtQuick
import DriveLink.Style

// The aux controllers of the running and the pending layout: the list on the
// left; the selected one's live status, settings, board and channels on the
// right, with its firmware update. Its settings are Layout's, under the same
// locks. Not in Figma, by decision (design-figma.md).
Item {
    id: page
    objectName: "auxControllersPage"

    required property var backend
    readonly property var card: backend.auxControllers || ({})
    readonly property var rows: card.rows || []
    readonly property var unfinished: card.unfinished || ({})
    readonly property var node: backend.auxNode || ({})
    readonly property var hardware: node.hardware || ({})
    readonly property var boards: hardware.boards || []
    readonly property var channels: node.channels || []
    readonly property var status: backend.auxStatus || ({})
    readonly property real sideWidth: Math.max(360, Math.min(480, detail.width * 0.4))
    // The shell opens the image picker for this aux, or this node in Layout.
    signal updateRequested(node: string, launcher: Item)
    signal layoutRequested(string node)
    signal firmwareRequested()

    function boardIndex() { return Math.max(0, boards.findIndex(function(board) { return board.value === page.hardware.declared })) }

    Rectangle {
        id: list
        x: Theme.space24; y: Theme.space24
        width: Math.max(280, Math.min(400, page.width * 0.22)); height: page.height - 2 * Theme.space24
        color: Theme.bgSurface
        radius: Theme.radiusLg
        border.width: Theme.borderWidth
        border.color: Theme.borderDefault

        Text {
            id: listTitle
            x: Theme.space24; y: Theme.space24
            text: qsTr("Aux controllers")
            font: Theme.fontTitleSection; color: Theme.textPrimary
        }
        ListView {
            id: listView
            objectName: "auxList"
            x: Theme.space16; y: listTitle.y + listTitle.height + Theme.space16
            width: parent.width - 2 * Theme.space16; height: parent.height - y - Theme.space16
            clip: true
            spacing: Theme.space8
            // By count: a row's texts change without rebuilding it.
            model: page.rows.length
            delegate: Column {
                id: row
                required property int index
                readonly property var aux: page.rows[index] || ({})
                width: listView.width
                DLTreeItem {
                    objectName: "auxItem" + row.index
                    width: parent.width
                    label: row.aux.label || ""
                    pending: row.aux.pending || ""
                    selected: row.aux.key === page.node.key
                    onClicked: page.backend.selectAux(row.aux.key)
                }
                Text {
                    objectName: "auxConditions" + row.index
                    x: Theme.space8; width: parent.width - 2 * Theme.space8
                    elide: Text.ElideRight
                    visible: !row.aux.staged
                    text: row.aux.conditions || qsTr("No active condition")
                    font: Theme.fontCaption; color: row.aux.conditions ? Theme.stateFault : Theme.textSecondary
                }
            }
        }
    }

    Flickable {
        id: detail
        objectName: "auxDetail"
        anchors.left: list.right; anchors.leftMargin: Theme.space24
        anchors.right: parent.right; anchors.rightMargin: Theme.space24
        y: Theme.space24; height: page.height - 2 * Theme.space24
        contentHeight: content.height
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: content
            width: detail.width
            spacing: Theme.space24

            // The update another host left unfinished, on whichever aux it is. A
            // recovery starts over, from the CLI: here it is only aborted.
            Callout {
                objectName: "auxUnfinished"
                visible: page.unfinished.key !== undefined
                color: Theme.statePendingSubtle
                tone: Theme.statePending
                iconName: "triangle-alert"
                spacing: Theme.space8
                Text {
                    objectName: "auxUnfinishedText"
                    width: parent.width; wrapMode: Text.Wrap
                    text: page.unfinished.text || ""
                    font: Theme.fontBodyStrong; color: Theme.textPrimary
                }
                Text {
                    width: parent.width; wrapMode: Text.Wrap
                    objectName: "auxUnfinishedNote"
                    text: page.unfinished.recovery
                        ? qsTr("This window isn't running it; another host may be. It blocks ARM, configuration changes and reboots. It can't be continued: abort it, then run aux-recover in the CLI again.")
                        : qsTr("This window isn't running it; another host may be. It blocks ARM, configuration changes and reboots. Continue with the same image, or abort it.")
                    font: Theme.fontCaption; color: Theme.textSecondary
                }
                DLProgressBar { width: parent.width; value: page.unfinished.progress || 0 }
                Row {
                    spacing: Theme.space8
                    DLReasonHover {
                        visible: !page.unfinished.recovery
                        reason: page.card.actionBlocked || ""
                        DLButton {
                            id: continueButton
                            objectName: "auxContinueButton"
                            text: qsTr("Continue…"); iconName: "upload"
                            enabled: !page.card.actionBlocked
                            onClicked: page.updateRequested(page.unfinished.key, continueButton)
                        }
                    }
                    DLReasonHover {
                        reason: page.card.actionBlocked || ""
                        DLButton {
                            objectName: "auxDiscardButton"
                            text: qsTr("Abort"); iconName: "x"
                            enabled: !page.card.actionBlocked
                            onClicked: page.backend.discardAuxUpdate()
                        }
                    }
                }
            }
            Text {
                objectName: "auxLastProblem"
                width: parent.width; wrapMode: Text.Wrap
                visible: text.length > 0
                text: page.card.lastProblem || ""
                font: Theme.fontBodyDefault; color: Theme.stateFault
            }

            Item {
                width: parent.width; height: Math.max(header.height, actions.height)
                Column {
                    id: header
                    width: parent.width - actions.width - Theme.space16
                    spacing: Theme.space4
                    Text {
                        objectName: "auxLabel"
                        width: parent.width; elide: Text.ElideRight
                        text: page.node.label || ""
                        font: Theme.fontTitlePage; color: Theme.textPrimary
                    }
                    Text {
                        width: parent.width; elide: Text.ElideRight
                        text: [page.node.typeName || "", qsTr("%1 loop").arg(page.node.loopName || "")].join(" · ")
                        font: Theme.fontMonoSmall; color: Theme.textSecondary
                    }
                }
                Row {
                    id: actions
                    anchors.right: parent.right
                    spacing: Theme.space8
                    DLButton {
                        objectName: "auxOpenInLayout"
                        kind: DLButton.Ghost
                        text: qsTr("Open in Layout")
                        onClicked: page.layoutRequested(page.node.key)
                    }
                    DLButton {
                        objectName: "auxOpenFirmware"
                        kind: DLButton.Ghost
                        text: qsTr("Versions…")
                        onClicked: page.firmwareRequested()
                    }
                    DLReasonHover {
                        visible: page.node.staged === false
                        reason: page.card.updateBlocked || ""
                        DLButton {
                            id: updateButton
                            objectName: "auxUpdateButton"
                            text: qsTr("Update firmware…"); iconName: "upload"
                            enabled: !page.card.updateBlocked
                            onClicked: page.updateRequested(page.node.key, updateButton)
                        }
                    }
                }
            }

            Row {
                width: parent.width
                spacing: Theme.space24

                Column {
                    width: parent.width - page.sideWidth - parent.spacing
                    spacing: Theme.space24

                    Card {
                        id: settingsCard
                        objectName: "auxSettings"
                        width: parent.width; height: implicitHeight
                        title: qsTr("Settings")
                        Repeater {
                            model: page.node.wiring || []
                            delegate: TargetRow {
                                width: settingsCard.width - 2 * Theme.space24
                                backend: page.backend; blocked: page.node.blocked || ""
                            }
                        }
                        Text {
                            objectName: "auxDriveNotice"
                            width: parent.width; wrapMode: Text.Wrap
                            visible: text.length > 0
                            text: page.hardware.driveNotice || ""
                            font: Theme.fontCaption; color: Theme.textSecondary
                        }
                        Text {
                            objectName: "auxDriveNote"
                            width: parent.width; wrapMode: Text.Wrap
                            visible: text.length > 0
                            text: page.node.driveNote || ""
                            font: Theme.fontCaption; color: Theme.stateArmed
                        }
                        Column {
                            width: parent.width
                            spacing: Theme.space8
                            Repeater {
                                model: page.backend.auxParams
                                delegate: ParamRow {
                                    width: settingsCard.width - 2 * Theme.space24
                                    backend: page.backend; hardware: page.hardware
                                    rebootBlocked: page.node.blocked || ""; liveBlocked: page.node.paramBlocked || ""
                                }
                            }
                        }
                    }
                    Card {
                        objectName: "auxBoardCard"
                        width: parent.width; height: implicitHeight
                        title: qsTr("Board")
                        Text {
                            width: parent.width; wrapMode: Text.Wrap
                            text: page.boards.length > 0
                                ? qsTr("Offers the pins and units of the channels on this aux, and tells what its drive levels mean. The choice stays in this window; it isn't sent to the device.")
                                : qsTr("Wire the bus first: it decides which boards fit.")
                            font: Theme.fontCaption; color: Theme.textSecondary
                        }
                        Row {
                            visible: page.boards.length > 0
                            width: parent.width
                            spacing: Theme.space12
                            DLComboBox {
                                id: boardBox
                                objectName: "auxBoard"
                                width: Math.min(320, parent.width / 2)
                                model: page.boards
                                textRole: "name"
                                currentIndex: page.boardIndex()
                                Accessible.name: qsTr("Board of %1").arg(page.node.label || "")
                                onActivated: function(index) {
                                    page.backend.declareAuxBoard(page.node.key, model[index].value)
                                    currentIndex = Qt.binding(page.boardIndex)
                                }
                            }
                            DLButton {
                                objectName: "auxUseReported"
                                visible: (page.status.reported || 0) !== 0 && page.status.reported !== page.hardware.declared
                                text: qsTr("Use reported board")
                                onClicked: page.backend.declareAuxBoard(page.node.key, page.status.reported)
                            }
                        }
                        Text {
                            objectName: "auxBoardNote"
                            width: parent.width; wrapMode: Text.Wrap
                            visible: text.length > 0
                            readonly property int reported: page.status.reported || 0
                            readonly property int declared: page.hardware.declared || 0
                            text: page.hardware.blocked ? page.hardware.blocked
                                : reported === 0 ? (declared === 0 ? "" : qsTr("Not checked against the aux."))
                                : declared === reported ? qsTr("The aux reports this board.")
                                : qsTr("The aux reports %1.").arg(page.status.reportedName || "")
                            font: Theme.fontCaption; color: Theme.textSecondary
                        }
                    }
                    Card {
                        id: channelsCard
                        objectName: "auxChannels"
                        width: parent.width; height: implicitHeight
                        title: qsTr("Channels")
                        contentSpacing: Theme.space8
                        Text {
                            width: parent.width; wrapMode: Text.Wrap
                            text: page.channels.length > 0 ? qsTr("The instances wired to this aux. Each opens in Layout.")
                                                           : qsTr("No instance is wired to this aux.")
                            font: Theme.fontCaption; color: Theme.textSecondary
                        }
                        Repeater {
                            model: page.channels.length
                            Column {
                                id: channel
                                required property int index
                                readonly property var row: page.channels[index] || ({})
                                width: channelsCard.width - 2 * Theme.space24
                                DLTreeItem {
                                    objectName: "auxChannel" + channel.index
                                    width: parent.width
                                    depth: 1
                                    label: channel.row.label || ""; typeName: channel.row.typeName || ""
                                    health: channel.row.health || 0; healthText: channel.row.healthText || ""
                                    pending: channel.row.pending || ""
                                    onClicked: page.layoutRequested(channel.row.key)
                                }
                                Text {
                                    objectName: "auxChannelConditions" + channel.index
                                    x: Theme.space8; width: parent.width - 2 * Theme.space8
                                    elide: Text.ElideRight
                                    visible: text.length > 0
                                    text: channel.row.conditions || ""
                                    font: Theme.fontCaption; color: Theme.stateFault
                                }
                            }
                        }
                    }
                }

                Card {
                    objectName: "auxStatusCard"
                    width: page.sideWidth; height: implicitHeight
                    title: qsTr("Status · live")
                    contentSpacing: Theme.space8
                    actions: DLBadge {
                        objectName: "auxState"
                        visible: text.length > 0
                        text: page.status.state || ""
                        tone: page.status.tone === "ok" ? DLBadge.Ok : page.status.tone === "pending" ? DLBadge.Pending
                            : page.status.tone === "fault" ? DLBadge.Fault : DLBadge.Neutral
                    }
                    Text {
                        objectName: "auxStatusNote"
                        width: parent.width; wrapMode: Text.Wrap
                        visible: text.length > 0
                        text: page.status.note || ""
                        font: Theme.fontCaption; color: Theme.textSecondary
                    }
                    Repeater {
                        model: (page.status.rows || []).length
                        InfoRow {
                            required property int index
                            readonly property var row: (page.status.rows || [])[index] || ({})
                            objectName: "auxStatus_" + (row.key || "")
                            labelWidth: 150; wrap: true
                            label: row.label || ""
                            value: row.value || "—"
                        }
                    }
                }
            }
        }
    }
}
