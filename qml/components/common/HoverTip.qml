pragma ComponentBehavior: Bound

import QtQuick
import SpanTui

// Lazy tooltip host: instantiates Tip once on first hover so idle controls carry no ToolTip cost.
Loader {
    id: root

    property Item target: parent
    property string text: ""
    property bool shown: false
    property int delay: Theme.tipDelay
    property bool wrap: false
    property real maxTextWidth: 0
    property real minTextWidth: 0
    property int textVPad: Theme.spaceSm
    property real textLineHeight: 1.0
    property bool _armed: false

    function _armIfNeeded(): void {
        if (!_armed && shown && text.length > 0)
            _armed = true
    }

    onShownChanged: _armIfNeeded()
    onTextChanged: _armIfNeeded()
    Component.onCompleted: _armIfNeeded()

    active: _armed
    sourceComponent: Component {
        Tip {
            property bool ready: false
            Component.onCompleted: ready = true
            parent: root.target
            text: root.text
            visible: ready && root.shown && root.text.length > 0
            delay: root.delay
            wrap: root.wrap
            maxTextWidth: root.maxTextWidth
            minTextWidth: root.minTextWidth
            textVPad: root.textVPad
            textLineHeight: root.textLineHeight
        }
    }
}
