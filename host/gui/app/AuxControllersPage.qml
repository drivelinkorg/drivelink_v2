import QtQuick
import DriveLink.Style

// The aux controllers of the running layout: a firmware update for each, and
// the update another host left unfinished. Not in Figma, by decision
// (design-figma.md).
Flickable {
    id: page
    objectName: "auxControllersPage"

    required property var backend
    readonly property var card: backend.auxControllers
    readonly property var unfinished: card.unfinished || ({})
    // The shell opens the image picker for this aux.
    signal updateRequested(string node)

    contentHeight: updateCard.height + 2 * Theme.space24
    clip: true
    boundsBehavior: Flickable.StopAtBounds

    Card {
        id: updateCard
        objectName: "auxUpdateCard"
        x: Theme.space24; y: Theme.space24
        width: Math.min(page.width - 2 * Theme.space24, 960)
        height: implicitHeight
        title: qsTr("Aux controller firmware")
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
                text: qsTr("This window isn't running it; another host may be. It blocks ARM, configuration changes and reboots. Continue with the same image, or abort it.")
                font: Theme.fontCaption; color: Theme.textSecondary
            }
            DLProgressBar { width: parent.width; value: page.unfinished.progress || 0 }
            Row {
                spacing: Theme.space8
                DLReasonHover {
                    reason: page.card.actionBlocked || ""
                    DLButton {
                        objectName: "auxContinueButton"
                        text: qsTr("Continue…"); iconName: "upload"
                        enabled: !page.card.actionBlocked
                        onClicked: page.updateRequested(page.unfinished.key)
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
        Repeater {
            // By count: the rows' texts change without rebuilding the buttons.
            model: (page.card.rows || []).length
            Item {
                id: row
                required property int index
                readonly property var node: (page.card.rows || [])[index] || ({})
                width: parent.width
                height: updateButton.height
                Text {
                    id: label
                    anchors.verticalCenter: parent.verticalCenter
                    width: 240; elide: Text.ElideRight
                    text: row.node.label || ""
                    font: Theme.fontBodyStrong; color: Theme.textPrimary
                }
                Text {
                    objectName: "auxConditions" + row.index
                    anchors.left: label.right; anchors.right: updateHover.left
                    anchors.margins: Theme.space12
                    anchors.verticalCenter: parent.verticalCenter
                    elide: Text.ElideRight
                    text: row.node.conditions || qsTr("No active condition")
                    font: Theme.fontBodyDefault; color: row.node.conditions ? Theme.stateFault : Theme.textSecondary
                }
                DLReasonHover {
                    id: updateHover
                    anchors.right: parent.right
                    reason: page.card.updateBlocked || ""
                    DLButton {
                        id: updateButton
                        objectName: "auxUpdateButton" + row.index
                        text: qsTr("Update…"); iconName: "upload"
                        enabled: !page.card.updateBlocked
                        onClicked: page.updateRequested(row.node.key)
                    }
                }
            }
        }
    }
}
