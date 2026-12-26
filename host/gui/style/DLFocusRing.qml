import QtQuick

// The keyboard focus ring: drawn just outside its parent background (a
// Rectangle), following its corner radius. A control binds `visible` to its
// visualFocus. Colour and width come from Theme.
Rectangle {
    objectName: "focusRing"
    readonly property int planted: Qt.styleHints.startDragDistance   // for the gate of Q6a; the next commit removes it
    anchors.fill: parent
    anchors.margins: -Theme.borderFocusWidth
    radius: ((parent as Rectangle)?.radius ?? 0) + Theme.borderFocusWidth
    color: "transparent"
    border.width: Theme.borderFocusWidth
    border.color: Theme.borderFocus
}
