import QtQuick
import SpanTui

Item {
    id: root

    property string kind: "info"
    property real size: Theme.iconMd

    readonly property color toneColor: kind === "success" ? Theme.statusSuccess
                                     : kind === "error" ? Theme.statusError
                                     : kind === "warning" ? Theme.statusWarning
                                     : Theme.statusInfo

    implicitWidth: size
    implicitHeight: size

    function replay() {
        badge.active = false
        if (root.kind !== "busy" && root.visible)
            entrance.restart()
    }

    onKindChanged: replay()
    onVisibleChanged: replay()
    Component.onCompleted: replay()

    // One-tick gap between drop and raise creates an off->on edge for replay.
    Timer {
        id: entrance
        interval: 0
        onTriggered: {
            badge.active = true
            settle.restart()
        }
    }

    Timer {
        id: settle
        interval: Theme.durSlow * 2
        onTriggered: badge.active = false
    }

    HoverHandler { id: hover }

    Icon {
        id: badge
        anchors.centerIn: parent
        visible: root.kind !== "busy"
        name: root.kind === "busy" ? "" : "status-" + root.kind
        size: root.size
        color: root.toneColor
        hovered: hover.hovered
        active: false
    }

    LoadingSpinner {
        anchors.centerIn: parent
        visible: root.kind === "busy"
        active: visible
        size: root.size
    }
}
