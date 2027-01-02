import QtQuick
import DriveLink.Style

// Updates of DriveLink itself (distribution/D-DU10a-4): a channel, its newest version, and the way back.
// Installing asks here, inline. The shell disconnects the device first.
Card {
    id: card
    objectName: "updateCard"
    title: qsTr("Updates")

    required property var updater
    property string version
    // Why the device doesn't allow an installation now; "" when it does.
    property string blockedReason
    signal installRequested(bool back)

    readonly property var offer: updater.offer
    readonly property bool offered: offer.version !== undefined
    readonly property bool busy: updater.phase !== ""
    readonly property string blocked: blockedReason !== "" ? blockedReason : busy ? qsTr("Wait until it is done.") : ""
    // What the inline question is about: "", "install" or "back".
    property string asking
    // "disabled while armed" also holds for a question that is open already.
    readonly property string askedVersion: asking === "back" ? updater.previous : asking === "install" && offered ? offer.version : ""

    // The question is about one downloaded version. When a check finds another one, it closes.
    readonly property string readyVersion: offered && offer.downloaded === true ? offer.version : ""
    onReadyVersionChanged: if (asking === "install") asking = ""

    function channelText(channel) { return channel === "main" ? qsTr("Main") : channel === "release" ? qsTr("Release") : qsTr("None") }

    component Caption: Text {
        width: parent.width; wrapMode: Text.Wrap
        visible: text.length > 0
        textFormat: Text.PlainText
        font: Theme.fontCaption; color: Theme.textSecondary
    }

    InfoRow { objectName: "updateInstalled"; label: qsTr("Installed"); value: card.version; mono: true }
    InfoRow {
        objectName: "updateChecked"
        label: qsTr("Checked")
        value: isNaN(card.updater.checkedAt.getTime()) ? qsTr("Not yet") : Qt.formatDateTime(card.updater.checkedAt, "yyyy-MM-dd hh:mm")
    }

    Column {
        width: parent.width
        spacing: Theme.space8
        Text { text: qsTr("Channel"); font: Theme.fontBodyStrong; color: Theme.textPrimary }
        Row {
            spacing: Theme.space4
            Repeater {
                model: [{value: "release", name: "channelRelease", text: qsTr("Release")},
                        {value: "main", name: "channelMain", text: qsTr("Main")}]
                delegate: DLTabButton {
                    required property var modelData
                    objectName: modelData.name
                    text: modelData.text
                    checkable: false
                    checked: card.updater.channel === modelData.value
                    onClicked: { card.asking = ""; card.updater.channel = modelData.value }
                }
            }
        }
        Caption {
            text: card.updater.channel === "main" ? qsTr("Every merged change, built daily. Less tested than a release.")
                                                  : qsTr("Finished versions.")
        }
    }

    Column {
        width: parent.width
        spacing: Theme.space8
        visible: card.updater.phase === "checking"
        Caption { text: qsTr("Looking for a newer version…") }
        DLProgressBar { width: parent.width; indeterminate: true }
    }
    Text {
        objectName: "updateError"
        width: parent.width; wrapMode: Text.Wrap
        visible: text.length > 0
        text: card.updater.error
        textFormat: Text.PlainText
        font: Theme.fontBodyDefault; color: Theme.stateFault
    }
    Caption {
        objectName: "updateNone"
        text: card.busy || card.updater.error !== "" || card.offered ? ""
            : card.updater.hidden !== "" ? qsTr("DriveLink %1 isn't offered, because you skipped it or went back from it. Check now shows it.").arg(card.updater.hidden)
            : isNaN(card.updater.checkedAt.getTime()) ? "" : qsTr("There is no newer version in this channel.")
    }

    Callout {
        objectName: "updateOffer"
        visible: card.offered
        color: Theme.bgRaised
        spacing: Theme.space12
        Text {
            objectName: "updateOfferTitle"
            width: parent.width; wrapMode: Text.Wrap
            text: qsTr("DriveLink %1 is available").arg(card.offer.version || "")
            textFormat: Text.PlainText
            font: Theme.fontBodyStrong; color: Theme.textPrimary
        }
        Caption {
            text: qsTr("%1 MB, published %2.").arg(Math.max(1, Math.round((card.offer.size || 0) / 1e6))).arg((card.offer.published || "").slice(0, 10))
                  + (card.offer.older === true ? " " + qsTr("It is older than the installed version.") : "")
        }
        Repeater {
            model: card.offer.notes || []
            Caption { required property string modelData; text: modelData }
        }
        Text {
            visible: changes.text.length > 0
            text: qsTr("What's new"); font: Theme.fontBodyDefault; color: Theme.textPrimary
        }
        Flickable {
            width: parent.width
            height: Math.min(changes.implicitHeight, 200)
            visible: changes.text.length > 0
            contentWidth: width; contentHeight: changes.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            // Plain text: it comes from the network and must never be read as markup.
            Caption {
                id: changes
                objectName: "updateChanges"
                text: (card.offer.changelog || "").trim()
            }
        }
        Column {
            width: parent.width
            spacing: Theme.space8
            visible: card.updater.phase === "downloading"
            Caption { objectName: "updateProgress"; text: qsTr("Downloading: %1 %").arg(Math.round(card.updater.progress * 100)) }
            DLProgressBar { width: parent.width; value: card.updater.progress }
            DLButton { objectName: "updateCancel"; text: qsTr("Cancel"); onClicked: card.updater.cancel() }
        }
        Row {
            spacing: Theme.space8
            visible: card.updater.installable && card.updater.phase !== "downloading" && card.asking !== "install"
            DLButton {
                objectName: "updateDownload"
                visible: card.offer.downloaded !== true
                enabled: !card.busy
                kind: DLButton.Primary
                text: qsTr("Download"); iconName: "download"
                onClicked: card.updater.download()
            }
            DLReasonHover {
                visible: card.offer.downloaded === true
                reason: card.blocked
                DLButton {
                    objectName: "updateInstall"
                    enabled: card.blocked === ""
                    kind: DLButton.Primary
                    text: qsTr("Install and restart")
                    onClicked: card.asking = "install"
                }
            }
            DLButton {
                objectName: "updateSkip"
                enabled: !card.busy
                text: qsTr("Skip this version")
                onClicked: { card.asking = ""; card.updater.skip() }
            }
        }
    }

    Callout {
        objectName: "updateQuestion"
        visible: card.askedVersion !== ""
        color: Theme.bgRaised
        spacing: Theme.space12
        Text {
            objectName: "updateQuestionText"
            width: parent.width; wrapMode: Text.Wrap
            text: (card.asking === "back" ? (card.updater.ubuntu ? qsTr("DriveLink goes back to %1 and starts again. Your settings stay. There is no second step back.")
                                                                 : qsTr("DriveLink closes, goes back to %1 and starts again. Your settings stay. There is no second step back."))
                                          : (card.updater.ubuntu ? qsTr("DriveLink installs %1 and starts again. Your settings stay.")
                                                                 : qsTr("DriveLink closes, installs %1 and starts again. Your settings stay."))).arg(card.askedVersion)
            textFormat: Text.PlainText
            font: Theme.fontBodyDefault; color: Theme.textPrimary
        }
        Caption {
            objectName: "updateQuestionApt"
            text: !card.updater.ubuntu || card.askedVersion === "" ? ""
                : qsTr("All DriveLink packages on this PC change together. Ubuntu asks for the password of an administrator. From then on apt gets DriveLink from the channel %1.")
                      .arg(card.channelText(card.updater.channelOf(card.askedVersion)))
                  + (card.asking === "back" ? " " + qsTr("It doesn't install %1 again, but the next version.").arg(card.version) : "")
        }
        Caption { text: card.blockedReason }
        Row {
            spacing: Theme.space8
            DLButton {
                objectName: "updateConfirm"
                enabled: card.blocked === ""
                kind: DLButton.Primary
                text: card.asking === "back" ? qsTr("Go back") : qsTr("Install")
                onClicked: {
                    const back = card.asking === "back"
                    card.asking = ""
                    card.installRequested(back)
                }
            }
            DLButton { objectName: "updateDecline"; text: qsTr("Cancel"); onClicked: card.asking = "" }
        }
    }

    Caption {
        objectName: "updateNotInstallable"
        text: card.updater.installable ? "" : card.updater.ubuntu ? qsTr("This copy isn't from DriveLink's Ubuntu packages, so it can't update itself.")
            : qsTr("This copy wasn't installed by the DriveLink setup, so it can't update itself.")
    }

    Column {
        width: parent.width
        DLSwitch {
            objectName: "updateDaily"
            enabled: card.updater.automatic
            text: qsTr("Check at start and once a day")
            checked: card.updater.automatic && card.updater.checkDaily
            onToggled: card.updater.checkDaily = checked
        }
        DLSwitch {
            objectName: "updateAuto"
            enabled: card.updater.automatic && card.updater.installable
            text: qsTr("Download new versions automatically")
            checked: enabled && card.updater.autoDownload
            onToggled: card.updater.autoDownload = checked
        }
        Caption { text: card.updater.automatic ? "" : qsTr("A development build checks only when you ask for it.") }
    }

    // With each installation apt's source follows by itself. This is for a PC where it doesn't yet.
    Column {
        objectName: "updateApt"
        width: parent.width
        spacing: Theme.space8
        visible: card.updater.ubuntu && card.updater.installable
        InfoRow { objectName: "updateAptChannel"; label: qsTr("apt's channel"); value: card.channelText(card.updater.aptChannel) }
        Caption {
            text: card.updater.phase === "source" ? qsTr("Ubuntu asks for the password of an administrator…")
                : card.updater.aptInTheWay !== "" ? qsTr("%1 has DriveLink's source in a form that DriveLink doesn't change. Remove it there first.").arg(card.updater.aptInTheWay)
                : card.updater.aptChannel === "" ? qsTr("The system's updates don't include DriveLink.") : ""
        }
        DLReasonHover {
            visible: card.updater.aptInTheWay === "" && card.updater.aptChannel !== card.updater.channel
            reason: card.blocked
            DLButton {
                objectName: "updateSource"
                enabled: card.blocked === ""
                text: qsTr("Use %1 for apt").arg(card.channelText(card.updater.channel))
                onClicked: card.updater.setAptSource()
            }
        }
    }

    Row {
        spacing: Theme.space8
        DLButton {
            objectName: "updateCheck"
            enabled: !card.busy
            text: qsTr("Check now"); iconName: "refresh-cw"
            onClicked: card.updater.checkNow()
        }
        DLReasonHover {
            visible: card.updater.previous !== ""
            reason: card.blocked
            DLButton {
                objectName: "updateBack"
                enabled: card.blocked === ""
                text: qsTr("Go back to %1").arg(card.updater.previous)
                onClicked: card.asking = "back"
            }
        }
    }
}
