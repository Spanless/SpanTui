import QtQuick
import SpanTui

Item {
    id: root

    property bool expanded: false
    property bool hasContent: true
    property int spacing: 0
    default property alias contentData: content.data

    readonly property bool open: expanded && hasContent
    readonly property real contentHeight: Math.max(0, content.implicitHeight)

    property real reveal: 0

    width: parent ? parent.width : 0
    clip: reveal > 0 && reveal < 1
    height: reveal * contentHeight
    implicitHeight: height
    implicitWidth: width
    enabled: height > 1

    onOpenChanged: {
        // Explicit NumberAnimation (not Behavior) restarts from current value on rapid toggle.
        revealAnim.stop()
        if (Appearance.reduceMotion) {
            reveal = open ? 1 : 0
            return
        }
        revealAnim.from = reveal
        revealAnim.to = open ? 1 : 0
        revealAnim.start()
    }

    Component.onCompleted: {
        reveal = open ? 1 : 0
    }

    NumberAnimation {
        id: revealAnim
        target: root
        property: "reveal"
        duration: Theme.durFast
        easing.type: Easing.BezierSpline
        easing.bezierCurve: Theme.easeEmphasized
    }

    Column {
        id: content
        width: parent.width
        spacing: root.spacing
        visible: root.open || root.reveal > 0
        y: -(1 - root.reveal) * Theme.spaceSm
        opacity: root.height > 0.5 ? 1 : 0 // style-ok: half-grown collapse threshold
    }
}
