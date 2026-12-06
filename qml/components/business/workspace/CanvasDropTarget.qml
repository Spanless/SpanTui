import QtQuick
import SpanTui

Item {
    id: root

    required property TileDragController dragController
    property bool interactionAnimationsEnabled: true

    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property real inset: Theme.spaceSm + Theme.thumbInset
    readonly property bool shown: dragController.active && dragController.hasDrop
    readonly property bool animate: interactionAnimationsEnabled && !Appearance.reduceMotion
    readonly property bool swapping: shownSlot === WorkspaceLayout.DropSwap
    property rect frame: Qt.rect(0, 0, 0, 0)
    property int shownSlot: -1
    property bool morph: false

    function place(): void {
        const zone = dragController.zone
        frame = Qt.rect(zone.x + inset, zone.y + inset,
                        Math.max(0, zone.width - inset * 2), Math.max(0, zone.height - inset * 2))
        shownSlot = dragController.slot
    }

    // Enter in place, then morph between zones; leaving fades out where it was.
    onShownChanged: {
        if (!shown)
            return
        morph = false
        place()
        morph = true
    }

    Connections {
        target: root.dragController
        function onZoneChanged(): void {
            if (root.shown)
                root.place()
        }
        function onSlotChanged(): void {
            if (root.shown)
                root.place()
        }
    }

    x: frame.x
    y: frame.y
    width: frame.width
    height: frame.height
    opacity: shown ? 1 : 0
    visible: opacity > 0

    Behavior on opacity {
        enabled: root.animate
        NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
    }
    Behavior on x {
        enabled: root.animate && root.morph
        NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
    }
    Behavior on y {
        enabled: root.animate && root.morph
        NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
    }
    Behavior on width {
        enabled: root.animate && root.morph
        NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
    }
    Behavior on height {
        enabled: root.animate && root.morph
        NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
    }

    CrispSurface {
        anchors.fill: parent
        devicePixelRatio: root.renderDpr
        radius: Theme.radiusMd
        fillTopColor: Theme.dropTargetFill
        fillMiddleColor: fillTopColor
        fillBottomColor: fillTopColor
        strokeEnabled: true
        strokeWidthPx: Math.max(1, 1.5 * root.renderDpr)
        strokeColor: Theme.dropTargetStroke
        shadowEnabled: false
    }

    Item {
        anchors.centerIn: parent
        width: Theme.sizeLg
        height: Theme.sizeLg
        opacity: root.swapping ? 1 : 0
        scale: root.swapping ? 1 : Theme.pressScale
        visible: opacity > 0

        Behavior on opacity {
            enabled: root.animate
            NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
        }
        Behavior on scale {
            enabled: root.animate
            NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
        }

        CrispSurface {
            anchors.fill: parent
            devicePixelRatio: root.renderDpr
            radius: Theme.radiusLg
            elevation: "floating"
            fillTopColor: Theme.overlaySurface
            fillMiddleColor: fillTopColor
            fillBottomColor: fillTopColor
        }

        Icon {
            anchors.centerIn: parent
            name: "arrow-left-right"
            size: Theme.iconMd
            color: Theme.accent
        }
    }
}
