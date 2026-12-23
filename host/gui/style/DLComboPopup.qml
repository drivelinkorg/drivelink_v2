import QtQuick
import QtQuick.Templates as T

// The list that opens under a combo box (DLComboBox, DLRefPicker): never
// modal and never dimming, so DISARM stays reachable; at most `maxHeight`
// tall, scrolling beyond. Colours, sizes and the shadow come from Theme.
T.Popup {
    id: popup
    required property T.ComboBox combo
    property real maxHeight: 320
    // Wider than its box, for entries that say more than the box shows.
    property real minWidth: 0
    y: combo.height + Theme.space4
    width: Math.max(combo.width, minWidth)
    implicitHeight: Math.min(contentItem.implicitHeight + topPadding + bottomPadding, maxHeight)
    padding: Theme.space4
    modal: false
    dim: false

    contentItem: ListView {
        clip: true
        implicitHeight: contentHeight
        model: popup.combo.delegateModel
        currentIndex: popup.combo.highlightedIndex
    }
    background: Rectangle {
        color: Theme.bgRaised
        radius: Theme.radiusMd
        border.width: Theme.borderWidth
        border.color: Theme.borderDefault
        DLShadow { radius: parent.radius }
    }
}
