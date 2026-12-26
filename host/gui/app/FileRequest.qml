import QtQuick

// One workflow's request to the shell's file picker. `host` is the shell
// (openFilePicker, fileSelection), passed in by whoever creates the workflow.
// `payload` is what the caller needs with the result, such as a run number:
// it is kept from open() to chosen(). The request ends without a result when
// `context` changes or this item goes away, so a file never reaches another
// session or instance.
Item {
    id: request

    property var host
    property var context
    readonly property bool active: requestId !== 0
    property int requestId: 0
    property var payload

    // `target` is for the writer of a saved file (FilePicker.acceptedTarget).
    signal chosen(url file, var payload, var target)

    onContextChanged: if (active) host.fileSelection.cancel()

    function open(options, launcher, payload) {
        if (!host || active) return
        request.payload = payload
        requestId = host.openFilePicker(options, request, launcher)
    }

    Connections {
        target: request.host ? request.host.fileSelection : null
        function onFinished(id, url, launcher) {
            if (!request.active || id !== request.requestId) return
            const payload = request.payload
            const target = request.host.fileSelection.acceptedTarget()
            request.requestId = 0
            request.payload = undefined
            if (url.toString() !== "") request.chosen(url, payload, target)
        }
    }
}
