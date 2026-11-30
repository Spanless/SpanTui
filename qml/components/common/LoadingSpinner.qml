import QtQuick
import SpanTui

Item {
    id: root

    property bool active: false
    property real size: Theme.iconMd

    // Gate on effective visibility so a hidden spinner stops the motion clock.
    readonly property bool spinning: active && visible

    implicitWidth: size
    implicitHeight: size
    width: size
    height: size

    Icon {
        anchors.centerIn: parent
        name: "loading"
        size: root.size
        color: Theme.muted
        hovered: root.spinning
        hoverIntent: false
    }
}
