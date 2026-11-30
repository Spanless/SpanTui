import QtQuick
import SpanTui

WheelHandler {
    id: handler
    required property var viewport
    property real lineExtent: Theme.sizeSm
    property int wheelScrollLines: 3

    target: null
    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
    acceptedModifiers: Qt.KeyboardModifierMask
    // blocking: true prevents ancestor and child viewports from scrolling together.
    blocking: true
    onWheel: event => {
        event.accepted = ScrollPolicy.handleWheel(
            viewport, event, lineExtent, wheelScrollLines, parent)
    }
}
