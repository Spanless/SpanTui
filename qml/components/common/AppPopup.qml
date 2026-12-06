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
    readonly property Item overlayHost: Overlay.overlay
    property var _trackedAncestors: []

    signal opening(var source)
    signal popupClosed()

    function openBelow(item: Item): void {
        if (!_beginOpen(item))
            return
        anchorItem = item
        opening(item)
        _applyAutoSize()
        _placeBelow()
        open()
    }

    function placeAt(item: Item, localX: real, localY: real): void {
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
    function reposition(): void {
        if (!visible || !anchorItem)
            return
        _placeBelow()
    }

    function _beginOpen(item: Item): bool {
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

    function _applyAutoSize(): void {
        if (!autoSizeToContent || !Overlay.overlay)
            return
        width = PixelGrid.snapSize(implicitWidth, renderDpr)
        height = Math.min(PixelGrid.snapSize(implicitHeight, renderDpr),
                          Overlay.overlay.height - maxHeightMargin)
    }

    function _placeBelow(): void {
        const overlay = Overlay.overlay
        if (!overlay || !anchorItem || !anchorItem.parent)
            return
        const w = width
        const h = height
        let px = 0.0
        if (anchorAlign === "right")
            px = anchorItem.mapToItem(overlay, anchorItem.width - w, 0).x
        else if (anchorAlign === "center")
            px = anchorItem.mapToItem(overlay, anchorItem.width / 2 - w / 2, 0).x
        else
            px = anchorItem.mapToItem(overlay, 0, 0).x
        let py = anchorItem.mapToItem(overlay, 0,
                                      anchorItem.height + anchorGap).y
        if (anchorFlip && py + h > overlay.height - edgeMargin) {
            const anchorTop = anchorItem.mapToItem(overlay, 0, 0)
            py = Math.max(edgeMargin, anchorTop.y - h - anchorGap)
        }
        _clampTo(px, py)
    }

    function _clampTo(px: real, py: real): void {
        const overlay = Overlay.overlay
        if (!overlay)
            return
        x = Math.max(edgeMargin,
                     Math.min(px, overlay.width - width - edgeMargin))
        y = Math.max(edgeMargin,
                     Math.min(py, overlay.height - height - edgeMargin))
    }

    function _clearAncestorTracking(): void {
        const items = _trackedAncestors
        _trackedAncestors = []
        for (let i = 0; i < items.length; ++i) {
            const item = items[i]
            if (!item || !item.xChanged)
                continue
            item.xChanged.disconnect(root.reposition)
            item.yChanged.disconnect(root.reposition)
            item.parentChanged.disconnect(root._onAncestorParentChanged)
        }
    }

    function _syncAncestorTracking(): void {
        _clearAncestorTracking()
        if (!visible || !followAnchor || !anchorItem)
            return
        const overlay = overlayHost
        const tracked = []
        let node = anchorItem.parent
        while (node && node !== overlay) {
            node.xChanged.connect(root.reposition)
            node.yChanged.connect(root.reposition)
            node.parentChanged.connect(root._onAncestorParentChanged)
            tracked.push(node)
            node = node.parent
        }
        _trackedAncestors = tracked
    }

    function _onAncestorParentChanged(): void {
        _syncAncestorTracking()
        reposition()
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
    Component.onDestruction: {
        PopupLayerStack.remove(root)
        _clearAncestorTracking()
    }
    onVisibleChanged: {
        _syncAncestorTracking()
        if (visible && followAnchor && anchorItem)
            Qt.callLater(reposition)
    }
    onFollowAnchorChanged: {
        _syncAncestorTracking()
        if (visible && followAnchor && anchorItem)
            reposition()
    }
    onAnchorItemChanged: {
        _syncAncestorTracking()
        if (visible && followAnchor && anchorItem)
            reposition()
    }
    onOverlayHostChanged: {
        _syncAncestorTracking()
        if (visible && followAnchor && anchorItem)
            reposition()
    }
    onWidthChanged: if (followAnchor)
                        reposition()
    onHeightChanged: if (followAnchor)
                         reposition()
    onAnchorAlignChanged: if (followAnchor)
                              reposition()
    onAnchorFlipChanged: if (followAnchor)
                             reposition()
    onAnchorGapChanged: if (followAnchor)
                            reposition()
    onEdgeMarginChanged: if (followAnchor)
                             reposition()
    onRenderDprChanged: if (followAnchor)
                            reposition()

    Connections {
        target: root.visible && root.followAnchor ? root.anchorItem : null
        function onXChanged(): void { root.reposition() }
        function onYChanged(): void { root.reposition() }
        function onWidthChanged(): void { root.reposition() }
        function onHeightChanged(): void { root.reposition() }
        function onParentChanged(): void { root._onAncestorParentChanged() }
    }

    Connections {
        target: root.visible && root.followAnchor && root.anchorItem !== null ? root.overlayHost : null
        function onWidthChanged(): void { root.reposition() }
        function onHeightChanged(): void { root.reposition() }
    }
}
