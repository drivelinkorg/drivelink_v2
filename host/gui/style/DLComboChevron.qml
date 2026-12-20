import QtQuick

// A combo box's chevron (DLComboBox, DLRefPicker): its indicator, right-
// aligned in the control. Colour from Theme.
DLIcon {
    x: parent.width - width - Theme.space12
    anchors.verticalCenter: parent.verticalCenter
    name: "chevron-down"
    color: Theme.textSecondary
}
