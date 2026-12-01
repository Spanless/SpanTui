pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SpanTui

Popup {
    id: root

    property bool closeOnEscape: true
    property bool closeOnOutside: true
    property bool dimmed: false
    property bool motionEnabled: true

    property Item anchorItem: null
    property string anchorAlign: "left"
    property bool anchorFlip: false
    property bool followAnchor: true
    property bool autoSizeToContent: true
    property int anchorGap: Theme.spaceSm
    property int edgeMargin: Theme.spaceMd
    property int maxHeightMargin: Theme.spaceLg

    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property bool reduceMotion: Appearance.reduceMotion

    signal opening(var source)
    signal popupClosed()

    function openBelow(item) {
        if (!_beginOpen(item))
            return
        anchorItem = item
        opening(item)
        _applyAutoSize()
        _placeBelow()
        open()
    }

    function placeAt(item, localX, localY) {
        if (!_beginOpen(item))
            return
        anchorItem = null
        opening(item)
        _applyAutoSize()
        const point = item.mapToItem(Overlay.overlay, localX, localY)
        _clampTo(point.x, point.y)
        open()
    }

    // Gate on visible, not opened: opened flips after the enter transition, causing
    // a visible jump once first-frame polish settles implicit sizes.
    function reposition() {
        if (!visible || !anchorItem)
            return
        _placeBelow()
    }

    function _beginOpen(item) {
        if (toggleGuard.shouldSkip(item))
            return false
        if (opened && toggleGuard.lastSource === item) {
            close()
            return false
        }
        if (!Overlay.overlay || !item)
            return false
        toggleGuard.remember(item)
        parent = Overlay.overlay
        return true
    }

    function _applyAutoSize() {
        if (!autoSizeToContent)
            return
        width = PixelGrid.snapSize(implicitWidth, renderDpr)
        height = Math.min(PixelGrid.snapSize(implicitHeight, renderDpr),
                          Overlay.overlay.height - maxHeightMargin)
    }

    function _placeBelow() {
        const overlay = Overlay.overlay
        const w = width
        const h = height
        var px
        if (anchorAlign === "right")
            px = anchorItem.mapToItem(overlay, anchorItem.width - w, 0).x
        else if (anchorAlign === "center")
            px = anchorItem.mapToItem(overlay, anchorItem.width / 2 - w / 2, 0).x
        else
            px = anchorItem.mapToItem(overlay, 0, 0).x
        var py = anchorItem.mapToItem(overlay, 0,
                                      anchorItem.height + anchorGap).y
        if (anchorFlip && py + h > overlay.height - edgeMargin) {
            const anchorTop = anchorItem.mapToItem(overlay, 0, 0)
            py = Math.max(edgeMargin, anchorTop.y - h - anchorGap)
        }
        _clampTo(px, py)
    }

    function _clampTo(px, py) {
        const overlay = Overlay.overlay
        x = Math.max(edgeMargin,
                     Math.min(px, overlay.width - width - edgeMargin))
        y = Math.max(edgeMargin,
                     Math.min(py, overlay.height - height - edgeMargin))
    }

    PopupToggleGuard { id: toggleGuard }

    modal: false
    focus: true
    // CloseOnPressOutside fires on every flagged popup at once, so only the top of
    // PopupLayerStack carries it; Overlay.modal receives no pointer events.
    closePolicy: {
        var flags = root.closeOnEscape ? Popup.CloseOnEscape
                                       : Popup.NoAutoClose
        if (root.closeOnOutside && PopupLayerStack.top === root)
            flags |= Popup.CloseOnPressOutside
        return flags
    }

    enter: PopupEnter { enabled: root.motionEnabled && !root.reduceMotion }
    exit: PopupExit { enabled: root.motionEnabled && !root.reduceMotion }

    Overlay.modal: Rectangle {
        color: root.dimmed ? Theme.scrim : "transparent"
        Behavior on opacity {
            enabled: !root.reduceMotion
            NumberAnimation { duration: Theme.durMid }
        }
    }

    background: PopupSurface {
        devicePixelRatio: root.renderDpr
    }

    onOpened: PopupLayerStack.push(root)
    onAboutToHide: toggleGuard.arm()
    onClosed: {
        PopupLayerStack.remove(root)
        root.popupClosed()
    }
    // Destruction while open can skip closed; a dead top entry would block lower popups.
    Component.onDestruction: PopupLayerStack.remove(root)
    onWidthChanged: if (followAnchor)
                        reposition()
    onHeightChanged: if (followAnchor)
                         reposition()

    // Ancestor movement emits no geometry signal to the popup, so track per frame.
    FrameAnimation {
        running: root.visible && root.followAnchor && root.anchorItem !== null
        onTriggered: root.reposition()
    }
}
