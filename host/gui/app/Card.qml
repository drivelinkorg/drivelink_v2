import QtQuick
import QtQuick.Templates as T
import DriveLink.Style

// A G3 card: surface frame with an optional title row and actions. A
// `collapsible` card opens and closes with its title row; the content binds to
// `expanded` itself, so a card can keep its warnings visible while closed.
Rectangle {
    id: card

    property string title
    property alias actions: actionRow.data
    default property alias content: body.data
    property real contentSpacing: Theme.space16
    property bool collapsible: false
    property bool expanded: true
    // Beside the title while the card is closed.
    property string summary

    implicitHeight: column.implicitHeight + 2 * Theme.space24
    color: Theme.bgSurface
    radius: Theme.radiusLg
    border.width: Theme.borderWidth
    border.color: Theme.borderDefault

    Column {
        id: column
        x: Theme.space24; y: Theme.space24
        width: card.width - 2 * Theme.space24
        spacing: Theme.space16

        Item {
            width: parent.width
            height: Math.max(titleText.implicitHeight, actionRow.implicitHeight)
            visible: card.title.length > 0 || actionRow.children.length > 0
            T.AbstractButton {
                id: toggle
                objectName: "cardToggle"
                anchors.fill: parent
                anchors.margins: -Theme.space8
                visible: card.collapsible
                hoverEnabled: true
                // Taking the focus sends or cancels an open edit in the card first.
                focusPolicy: Qt.StrongFocus
                Accessible.name: card.title
                Accessible.description: card.expanded ? qsTr("Expanded") : qsTr("Collapsed")
                Keys.onReturnPressed: toggle.click()
                Keys.onEnterPressed: toggle.click()
                onClicked: card.expanded = !card.expanded
                background: Rectangle {
                    radius: Theme.radiusMd
                    color: toggle.hovered ? Theme.bgHover : "transparent"
                    DLFocusRing { visible: toggle.visualFocus }
                }
                HoverHandler { cursorShape: Qt.PointingHandCursor }
            }
            DLIcon {
                id: chevron
                anchors.verticalCenter: parent.verticalCenter
                visible: card.collapsible
                name: card.expanded ? "chevron-down" : "chevron-right"
                size: Theme.sizeIconMd
                color: Theme.textSecondary
            }
            Text {
                id: titleText
                x: card.collapsible ? chevron.width + Theme.space8 : 0
                anchors.verticalCenter: parent.verticalCenter
                text: card.title
                font: Theme.fontTitleSection
                color: Theme.textPrimary
            }
            Text {
                objectName: "cardSummary"
                anchors.left: titleText.right
                anchors.leftMargin: Theme.space12
                anchors.right: actionRow.left
                anchors.rightMargin: Theme.space12
                anchors.verticalCenter: parent.verticalCenter
                visible: card.collapsible && !card.expanded
                text: card.summary
                font: Theme.fontBodyDefault
                color: Theme.textSecondary
                elide: Text.ElideRight
            }
            Row {
                id: actionRow
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.space8
            }
        }
        Column {
            id: body
            width: parent.width
            spacing: card.contentSpacing
        }
    }
}
