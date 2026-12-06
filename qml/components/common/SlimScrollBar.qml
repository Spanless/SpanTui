import QtQuick
import QtQuick.Controls
import SpanTui

ScrollBar {
    id: control
    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property real axisExtent: vertical ? height : width

    property Item viewport: ScrollPolicy.isScrollViewport(parent) ? parent : null
    property real endInset: Theme.scrollPad
    property real endReserve: 0
    property bool centered: false

    readonly property real restThickness: PixelGrid.snapSize(Theme.spaceSm, renderDpr)
    readonly property real hoverThickness: PixelGrid.snapSize(6, renderDpr)  // style-ok: stays inside the spaceMd content padding
    readonly property real stripThickness: PixelGrid.snapSize(Theme.spaceMd, renderDpr)
    readonly property real edgeGap: PixelGrid.snapSize(Theme.scrollEdgeGap, renderDpr)
    readonly property real nearDistance: Theme.spaceLg

    property bool _scrolling: false
    readonly property bool expanded: hovered || pressed
    readonly property bool near: nearSense.hovered
    readonly property bool revealed: policy === ScrollBar.AlwaysOn
                                     || _scrolling || expanded || near

    function pulse() {
        _scrolling = true
        lingerTimer.restart()
    }

    policy: ScrollBar.AsNeeded
    // size < 1 hides non-overflowing bars so they do not eat edge clicks.
    visible: policy !== ScrollBar.AlwaysOff && size < 1
    minimumSize: axisExtent > 0
                 ? Math.min(1, PixelGrid.snapSize(Theme.sizeMd, renderDpr) / axisExtent)
                 : 0
    implicitWidth: stripThickness
    implicitHeight: stripThickness
    padding: 0
    topPadding: vertical ? endInset : 0
    bottomPadding: vertical ? endInset + endReserve : 0
    leftPadding: vertical ? 0 : endInset
    rightPadding: vertical ? 0 : endInset + endReserve

    hoverEnabled: true
    wheelEnabled: false

    onPressedChanged: {
        if (pressed && viewport && typeof viewport.cancelFlick === "function")
            viewport.cancelFlick()
    }

    Timer {
        id: lingerTimer
        interval: Theme.durSlow * 2
        onTriggered: control._scrolling = false
    }
    Connections {
        target: control.viewport
        ignoreUnknownSignals: true
        function onContentXChanged() { if (!control.vertical) control.pulse() }
        function onContentYChanged() { if (control.vertical) control.pulse() }
    }

    Item {
        id: nearStrip
        parent: control.parent ? control.parent : control
        visible: control.visible
        z: control.z
        x: control.vertical
           ? (control.parent ? Math.max(0, control.x - control.nearDistance) : -control.nearDistance)
           : control.x
        y: control.vertical
           ? control.y
           : (control.parent ? Math.max(0, control.y - control.nearDistance) : -control.nearDistance)
        width: control.vertical
               ? (control.parent
                  ? Math.max(0, Math.min(control.parent.width, control.x + control.width + control.nearDistance) - x)
                  : control.width + control.nearDistance * 2)
               : control.width
        height: control.vertical
                ? control.height
                : (control.parent
                   ? Math.max(0, Math.min(control.parent.height, control.y + control.height + control.nearDistance) - y)
                   : control.height + control.nearDistance * 2)

        HoverHandler {
            id: nearSense
            enabled: control.visible
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        }
    }

    property real _thickness: expanded ? hoverThickness : restThickness
    Behavior on _thickness {
        enabled: !Appearance.reduceMotion
        NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
    }
    readonly property bool leadingEdge: vertical && mirrored
    function _acrossOffset(extent) {
        if (centered)
            return PixelGrid.snapSize((extent - _thickness) / 2, renderDpr)
        return leadingEdge ? edgeGap : extent - edgeGap - _thickness
    }

    background: Item {
        implicitWidth: control.stripThickness
        implicitHeight: control.stripThickness

        CrispSurface {
            x: control.vertical ? control._acrossOffset(parent.width) : control.leftPadding
            y: control.vertical ? control.topPadding : control._acrossOffset(parent.height)
            width: control.vertical ? control._thickness : control.availableWidth
            height: control.vertical ? control.availableHeight : control._thickness
            devicePixelRatio: control.renderDpr
            radius: control._thickness / 2
            fillTopColor: Theme.stateHover
            fillMiddleColor: fillTopColor
            fillBottomColor: fillTopColor
            strokeEnabled: false
            opacity: control.expanded && control.revealed ? 1 : 0

            Behavior on opacity {
                enabled: !Appearance.reduceMotion
                NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
            }
        }
    }

    contentItem: Item {
        implicitWidth: control.stripThickness
        implicitHeight: control.stripThickness

        CrispSurface {
            x: control.vertical ? control._acrossOffset(parent.width) : 0
            y: control.vertical ? 0 : control._acrossOffset(parent.height)
            width: control.vertical ? control._thickness : parent.width
            height: control.vertical ? parent.height : control._thickness
            devicePixelRatio: control.renderDpr
            radius: control._thickness / 2
            fillTopColor: Theme.muted
            fillMiddleColor: fillTopColor
            fillBottomColor: fillTopColor
            strokeEnabled: false
            opacity: !control.revealed ? 0
                     : control.pressed ? 1
                     : control.hovered ? Theme.fadeLg
                     : Theme.fadeMd

            Behavior on opacity {
                enabled: !Appearance.reduceMotion
                NumberAnimation { duration: Theme.durMid; easing.type: Easing.OutCubic }
            }
        }
    }
}
