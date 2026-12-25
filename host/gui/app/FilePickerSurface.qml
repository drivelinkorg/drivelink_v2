import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import DriveLink.Style

FocusScope {
    id: surface
    objectName: "embeddedFilePicker"
    required property FilePicker picker
    readonly property bool narrow: width < 820
    readonly property bool directoryMode: picker.mode === FilePicker.SelectDirectory
    readonly property bool showingReplace: picker.overwritePath !== ""
    property bool showingPlaces: false
    property bool showingFilters: false
    property bool namingFolder: false
    property int sortColumn: FilePicker.ByName
    property bool descending: false
    readonly property string activeFilter: picker.filters[picker.filter] ?? ""
    readonly property string listedPath: picker.pathText
    readonly property string instruction: activeFocus ? qsTr("Escape: Cancel") : ""

    visible: picker.active
    width: Math.max(0, Math.min(parent.width - 2 * Theme.space24, 1040))
    height: Math.max(0, Math.min(parent.height - 2 * Theme.space24, 680))
    Accessible.role: Accessible.Pane
    Accessible.name: picker.title
    onInstructionChanged: if (instruction !== "") Accessible.announce(instruction)
    onListedPathChanged: pathField.text = listedPath
    onVisibleChanged: {
        if (!visible) return
        pathField.text = listedPath
        showingPlaces = false
        showingFilters = false
        namingFolder = false
        sortColumn = FilePicker.ByName
        descending = false
        rows.forceActiveFocus(Qt.OtherFocusReason)
    }
    onShowingReplaceChanged: if (showingReplace && !picker.checking) keepEditing.forceActiveFocus(Qt.OtherFocusReason)

    function focusPath() {
        pathField.forceActiveFocus(Qt.ShortcutFocusReason)
        pathField.selectAll()
    }

    function requestEscape() {
        if (showingReplace) {
            picker.escape()
            primary.forceActiveFocus(Qt.OtherFocusReason)
        } else if (namingFolder) {
            namingFolder = false
            newFolder.forceActiveFocus(Qt.OtherFocusReason)
        } else if (showingFilters) {
            showingFilters = false
            filterButton.forceActiveFocus(Qt.OtherFocusReason)
        } else if (showingPlaces) {
            showingPlaces = false
            placesButton.forceActiveFocus(Qt.OtherFocusReason)
        } else {
            picker.escape()
        }
    }

    function orderBy(column) {
        descending = column === sortColumn ? !descending : false
        sortColumn = column
        picker.sortBy(column, descending)
    }

    function heading(label, column) {
        return label + (sortColumn === column ? (descending ? " ↓" : " ↑") : "")
    }

    function selectPlace(path) {
        picker.navigate(path)
        if (narrow) {
            showingPlaces = false
            rows.forceActiveFocus()
        }
    }

    component Action: DLButton {
        Keys.onReturnPressed: click()
        Keys.onEnterPressed: click()
    }

    component IconAction: DLIconButton {
        Keys.onReturnPressed: click()
        Keys.onEnterPressed: click()
    }

    component LocationButton: Action {
        id: location
        kind: DLButton.Ghost
        Accessible.name: text
        contentItem: Text {
            text: location.text
            textFormat: Text.PlainText
            elide: Text.ElideMiddle
            color: location.foreground
            font: Theme.fontBodyDefault
            verticalAlignment: Text.AlignVCenter
        }
    }

    Shortcut {
        sequence: "Ctrl+L"
        enabled: surface.visible
        onActivated: surface.focusPath()
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.bgRaised
        border.color: Theme.borderDefault
        border.width: Theme.borderWidth
        radius: Theme.radiusLg
        DLShadow { dialog: true; radius: parent.radius }
        MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.space24
        spacing: Theme.space8

        Text {
            Layout.fillWidth: true
            text: surface.picker.title
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: Theme.textPrimary
            font: Theme.fontTitleSection
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space4
            Action {
                id: placesButton
                visible: surface.narrow
                text: qsTr("Places")
                iconName: "folder-open"
                onClicked: {
                    surface.showingPlaces = !surface.showingPlaces
                    if (surface.showingPlaces) places.forceActiveFocus()
                }
            }
            IconAction {
                iconName: "chevron-left"; toolTipText: qsTr("Back")
                enabled: surface.picker.canGoBack
                onClicked: surface.picker.back()
            }
            IconAction {
                iconName: "chevron-right"; toolTipText: qsTr("Forward")
                enabled: surface.picker.canGoForward
                onClicked: surface.picker.forward()
            }
            IconAction {
                iconName: "chevron-up"; toolTipText: qsTr("Parent folder")
                enabled: surface.picker.canGoUp
                onClicked: surface.picker.up()
            }
            IconAction {
                iconName: "refresh-cw"; toolTipText: qsTr("Refresh")
                onClicked: surface.picker.refresh()
            }
            Flickable {
                id: crumbs
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.sizeControl
                contentWidth: crumbRow.width
                contentHeight: height
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                onContentWidthChanged: contentX = Math.max(0, contentWidth - width)
                Row {
                    id: crumbRow
                    Repeater {
                        model: surface.picker.breadcrumbs
                        LocationButton {
                            required property var modelData
                            width: Math.min(implicitWidth, 240)
                            text: modelData.label
                            onClicked: surface.picker.navigate(modelData.path)
                            onActiveFocusChanged: if (activeFocus) {
                                if (x < crumbs.contentX) crumbs.contentX = x
                                else if (x + width > crumbs.contentX + crumbs.width)
                                    crumbs.contentX = x + width - crumbs.width
                            }
                        }
                    }
                }
            }
        }

        RowLayout {
            spacing: Theme.space8
            DLTextField {
                id: pathField
                objectName: "pickerPath"
                Layout.fillWidth: true
                Layout.minimumWidth: 120
                placeholderText: qsTr("Local path (Ctrl+L)")
                Accessible.name: qsTr("Local path")
                selectByMouse: true
                onAccepted: surface.picker.enterPath(text)
                onTextEdited: surface.picker.pathEdited()
            }
            DLTextField {
                objectName: "pickerSearch"
                Layout.preferredWidth: surface.narrow ? 144 : 216
                Layout.minimumWidth: 80
                placeholderText: qsTr("Search this folder")
                Accessible.name: placeholderText
                text: surface.picker.search
                onTextEdited: surface.picker.search = text
            }
        }

        RowLayout {
            Layout.fillHeight: true
            Layout.fillWidth: true
            spacing: Theme.space12
            ColumnLayout {
                visible: !surface.narrow || surface.showingPlaces
                Layout.preferredWidth: 176
                Layout.fillWidth: surface.narrow
                Layout.fillHeight: true
                Text { text: qsTr("Places"); font: Theme.fontBodyStrong; color: Theme.textPrimary }
                ListView {
                    id: places
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    activeFocusOnTab: true
                    Accessible.role: Accessible.List
                    Accessible.name: qsTr("Places")
                    model: surface.picker.places
                    Basic.ScrollBar.vertical: Basic.ScrollBar {}
                    Keys.onPressed: function(event) {
                        if (event.key === Qt.Key_Home || event.key === Qt.Key_End) {
                            currentIndex = count === 0 ? -1 : event.key === Qt.Key_Home ? 0 : count - 1
                            event.accepted = true
                        }
                    }
                    Keys.onReturnPressed: if (currentItem) surface.selectPlace(currentItem.modelData.path)
                    Keys.onEnterPressed: if (currentItem) surface.selectPlace(currentItem.modelData.path)
                    delegate: LocationButton {
                        required property var modelData
                        required property int index
                        width: ListView.view.width
                        kind: ListView.isCurrentItem && places.activeFocus ? DLButton.Secondary : DLButton.Ghost
                        focusPolicy: Qt.NoFocus
                        text: modelData.label
                        Accessible.description: modelData.path
                        onClicked: {
                            places.currentIndex = index
                            surface.selectPlace(modelData.path)
                        }
                    }
                }
            }

            ColumnLayout {
                visible: !surface.narrow || !surface.showingPlaces
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true
                    Action {
                        Layout.fillWidth: true
                        kind: DLButton.Ghost
                        text: surface.heading(qsTr("Name"), FilePicker.ByName)
                        onClicked: surface.orderBy(FilePicker.ByName)
                    }
                    Action {
                        Layout.preferredWidth: 3 * Theme.sizeControl
                        kind: DLButton.Ghost
                        text: surface.heading(qsTr("Size"), FilePicker.BySize)
                        onClicked: surface.orderBy(FilePicker.BySize)
                    }
                    Action {
                        Layout.preferredWidth: 156
                        kind: DLButton.Ghost
                        text: surface.heading(qsTr("Modified"), FilePicker.ByModified)
                        onClicked: surface.orderBy(FilePicker.ByModified)
                    }
                }
                ListView {
                    id: rows
                    objectName: "pickerRows"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    activeFocusOnTab: true
                    keyNavigationEnabled: false
                    boundsBehavior: Flickable.StopAtBounds
                    Accessible.role: Accessible.List
                    Accessible.name: qsTr("Folder contents")
                    model: surface.picker
                    Basic.ScrollBar.vertical: Basic.ScrollBar {}

                    function moveTo(index) {
                        if (count === 0 || surface.picker.loading) return
                        currentIndex = Math.max(0, Math.min(count - 1, index))
                        positionViewAtIndex(currentIndex, ListView.Contain)
                        surface.picker.chooseRow(currentIndex, false)
                    }

                    Keys.onUpPressed: moveTo(currentIndex - 1)
                    Keys.onDownPressed: moveTo(currentIndex + 1)
                    Keys.onPressed: function(event) {
                        if (event.key === Qt.Key_Home || event.key === Qt.Key_End) {
                            moveTo(event.key === Qt.Key_Home ? 0 : count - 1)
                            event.accepted = true
                        }
                    }
                    Keys.onReturnPressed: surface.picker.chooseRow(currentIndex, true)
                    Keys.onEnterPressed: surface.picker.chooseRow(currentIndex, true)

                    delegate: Rectangle {
                        id: entry
                        required property int index
                        required property string entryName
                        required property string entryKind
                        required property bool directory
                        required property var byteSize
                        required property var modified
                        readonly property bool current: ListView.isCurrentItem && rows.activeFocus
                        readonly property bool selected: surface.picker.name === entryName
                                                         && directory === surface.directoryMode
                        width: ListView.view.width
                        height: Theme.sizeControl
                        radius: Theme.radiusSm
                        color: selected ? Theme.bgPressed : hover.hovered ? Theme.bgHover : "transparent"
                        opacity: surface.picker.loading ? 0.4 : 1
                        Accessible.role: Accessible.ListItem
                        Accessible.name: entryName
                        Accessible.description: entryKind
                        Accessible.selectable: true
                        Accessible.selected: selected || current
                        Accessible.onPressAction: rows.moveTo(index)

                        DLFocusRing { visible: entry.current }
                        HoverHandler { id: hover }
                        TapHandler {
                            onTapped: {
                                rows.forceActiveFocus(Qt.MouseFocusReason)
                                rows.moveTo(entry.index)
                            }
                            onDoubleTapped: surface.picker.chooseRow(entry.index, true)
                        }
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.space8
                            anchors.rightMargin: Theme.space12
                            spacing: Theme.space8
                            DLIcon { name: entry.directory ? "folder-open" : "file"; color: Theme.textSecondary }
                            Text {
                                Layout.fillWidth: true
                                text: entry.entryName
                                textFormat: Text.PlainText
                                elide: Text.ElideMiddle
                                font: Theme.fontBodyDefault
                                color: Theme.textPrimary
                            }
                            Text {
                                Layout.preferredWidth: 3 * Theme.sizeControl
                                text: entry.byteSize === undefined || entry.byteSize === null ? "" : Number(entry.byteSize).toLocaleString(Qt.locale(), "f", 0)
                                font: Theme.fontMonoSmall
                                color: Theme.textSecondary
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.preferredWidth: 140
                                text: entry.modified && !isNaN(entry.modified.getTime())
                                      ? entry.modified.toLocaleString(Qt.locale(), Locale.ShortFormat) : ""
                                font: Theme.fontMonoSmall
                                color: Theme.textSecondary
                                elide: Text.ElideRight
                            }
                        }
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: rows.count === 0 && !surface.picker.loading && surface.picker.problem === ""
                        text: surface.picker.search === "" && surface.picker.filter === surface.picker.filters.length - 1
                              ? qsTr("This folder is empty.") : qsTr("No matching entries.")
                        color: Theme.textSecondary
                        font: Theme.fontBodyDefault
                    }
                }
            }
        }

        RowLayout {
            visible: surface.showingFilters && !surface.directoryMode
            Layout.fillWidth: true
            Repeater {
                model: surface.picker.filters
                LocationButton {
                    required property string modelData
                    required property int index
                    Layout.fillWidth: true
                    text: modelData
                    kind: index === surface.picker.filter ? DLButton.Secondary : DLButton.Ghost
                    onClicked: {
                        surface.picker.filter = index
                        surface.showingFilters = false
                        filterButton.forceActiveFocus()
                    }
                }
            }
        }

        RowLayout {
            visible: surface.namingFolder
            DLTextField {
                id: folderName
                Layout.fillWidth: true
                placeholderText: qsTr("New folder name")
                Accessible.name: placeholderText
            }
            Action {
                text: qsTr("Create folder")
                onClicked: {
                    surface.namingFolder = false
                    surface.picker.createDirectory(folderName.text)
                    rows.forceActiveFocus()
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            DLTextField {
                objectName: "pickerName"
                visible: !surface.directoryMode
                enabled: !surface.picker.loading
                Layout.fillWidth: true
                Layout.minimumWidth: 100
                placeholderText: qsTr("File name")
                Accessible.name: placeholderText
                text: surface.picker.name
                onTextEdited: surface.picker.name = text
            }
            Action {
                id: filterButton
                visible: !surface.directoryMode
                text: qsTr("File type")
                toolTipText: surface.activeFilter
                Accessible.description: surface.activeFilter
                iconName: "chevron-down"
                onClicked: surface.showingFilters = !surface.showingFilters
            }
            DLCheckBox {
                text: qsTr("Hidden files")
                checked: surface.picker.showHidden
                onToggled: surface.picker.showHidden = checked
            }
            Item { visible: surface.directoryMode; Layout.fillWidth: true }
            IconAction {
                id: newFolder
                iconName: "plus"; toolTipText: qsTr("New folder")
                enabled: surface.picker.folder !== "" && !surface.picker.loading && !surface.picker.checking && !surface.showingReplace
                onClicked: {
                    surface.namingFolder = !surface.namingFolder
                    if (surface.namingFolder) {
                        folderName.clear()
                        folderName.forceActiveFocus()
                    }
                }
            }
        }

        Text {
            id: status
            objectName: "pickerStatus"
            Layout.fillWidth: true
            Layout.minimumHeight: implicitHeight
            maximumLineCount: 2
            wrapMode: Text.WrapAnywhere
            elide: Text.ElideRight
            textFormat: Text.PlainText
            font: Theme.fontBodyDefault
            color: surface.picker.problem === "" ? Theme.textSecondary : Theme.stateFault
            text: surface.picker.problem !== "" ? surface.picker.problem
                : surface.picker.loading ? qsTr("Loading folder…")
                : surface.picker.checking ? qsTr("Checking destination…")
                : qsTr("Drop one local file or folder here to select it.")
            Accessible.role: Accessible.StatusBar
            onTextChanged: if (surface.visible && status.text !== "") Accessible.announce(status.text)
        }

        Text {
            id: replacePrompt
            visible: surface.showingReplace
            Layout.fillWidth: true
            text: qsTr("Replace the existing file at %1?").arg(surface.picker.overwritePath)
            textFormat: Text.PlainText
            wrapMode: Text.WrapAnywhere
            elide: Text.ElideRight
            maximumLineCount: 2
            color: Theme.textPrimary
            font: Theme.fontBodyStrong
            Accessible.role: Accessible.AlertMessage
            onVisibleChanged: if (replacePrompt.visible) Accessible.announce(replacePrompt.text)
        }
        RowLayout {
            Layout.fillWidth: true
            Text {
                text: surface.instruction
                color: Theme.textSecondary
                font: Theme.fontCaption
            }
            Item { Layout.fillWidth: true }
            Action {
                objectName: "pickerCancel"
                text: qsTr("Cancel")
                onClicked: surface.picker.cancel()
            }
            Action {
                id: keepEditing
                visible: surface.showingReplace
                text: qsTr("Keep editing")
                onClicked: surface.requestEscape()
            }
            Action {
                id: replace
                objectName: "pickerReplace"
                visible: surface.showingReplace
                enabled: !surface.picker.checking
                text: qsTr("Replace")
                kind: DLButton.Danger
                onClicked: {
                    keepEditing.forceActiveFocus()
                    surface.picker.replace()
                }
            }
            Action {
                id: primary
                objectName: "pickerAccept"
                visible: !surface.showingReplace
                enabled: surface.picker.canAccept
                kind: DLButton.Primary
                text: surface.picker.actionLabel !== "" ? surface.picker.actionLabel
                    : surface.directoryMode ? qsTr("Select Folder")
                    : surface.picker.mode === FilePicker.SaveFile ? qsTr("Save") : qsTr("Open")
                onClicked: surface.picker.accept()
            }
        }
    }

    DropArea {
        anchors.fill: parent
        enabled: surface.visible
        onEntered: function(drag) { drag.accepted = true }
        onDropped: function(drop) {
            surface.picker.dropUrls(drop.hasUrls ? drop.urls : [])
            // Never acknowledge a move/copy to the source. The picker only
            // picks a candidate and creates no file from a dropped item.
            drop.accepted = false
        }
    }
}
