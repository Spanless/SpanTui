import QtQuick
import SpanTui

QtObject {
    id: seams

    required property Item canvas

    property bool seamDragging: false
    property string seamKind: ""
    property real previewLeftWidth: 0
    property real previewRightWidth: 0
    property var centerSeam: null
    property real previewCenterPosition: 0
    property bool previewLineVertical: true
    property real seamStartValue: 0
    property real previewLineX: 0
    property real previewLineY: 0
    property real previewLineLength: 0

    function beginSeam(kind: string): void {
        WindowTransition.beginLocalResize()
        seamDragging = true
        seamKind = kind
    }

    function endSeam(): void {
        if (seamDragging)
            WindowTransition.endLocalResize()
        seamDragging = false
        seamKind = ""
    }

    function beginLeftSeam() {
        beginSeam("left")
        seamStartValue = WorkspaceLayout.leftWidth
        updateLeftPreview(0)
    }

    function updateLeftPreview(delta) {
        previewLeftWidth = WorkspaceLayout.clampedSideWidth(
                    "left", Math.round(seamStartValue + delta), Math.round(canvas.width))
        previewLineX = previewLeftWidth
        previewLineY = canvas.islandY + 6
        previewLineLength = Math.max(0, canvas.islandH - 12)
    }

    function commitLeftSeam() {
        if (!seamDragging || seamKind !== "left")
            return
        WorkspaceLayout.setLeftWidth(Math.round(previewLeftWidth), Math.round(canvas.width))
        endSeam()
    }

    function beginRightSeam() {
        beginSeam("right")
        seamStartValue = WorkspaceLayout.rightWidth
        updateRightPreview(0)
    }

    function updateRightPreview(delta) {
        previewRightWidth = WorkspaceLayout.clampedSideWidth(
                    "right", Math.round(seamStartValue - delta), Math.round(canvas.width))
        previewLineX = canvas.width - previewRightWidth
        previewLineY = canvas.islandY + 6
        previewLineLength = Math.max(0, canvas.islandH - 12)
    }

    function commitRightSeam() {
        if (!seamDragging || seamKind !== "right")
            return
        WorkspaceLayout.setRightWidth(Math.round(previewRightWidth), Math.round(canvas.width))
        endSeam()
    }

    function beginCenterSeam(seam) {
        beginSeam("center")
        centerSeam = seam
        seamStartValue = Number(seam.position)
        updateCenterPreview(0)
    }

    function updateCenterPreview(delta) {
        const seam = centerSeam
        if (!seam)
            return
        const position = Math.round(Math.max(Number(seam.minPosition),
                                             Math.min(Number(seam.maxPosition), seamStartValue + delta)))
        previewCenterPosition = position
        previewLineVertical = Boolean(seam.vertical)
        previewLineX = canvas.islandX + (previewLineVertical ? position : Number(seam.x))
        previewLineY = canvas.islandY + (previewLineVertical ? Number(seam.y) : position)
        previewLineLength = Number(seam.length)
    }

    function commitCenterSeam() {
        if (!seamDragging || seamKind !== "center" || !centerSeam)
            return
        WorkspaceLayout.setCenterSeam(String(centerSeam.path), Number(centerSeam.index), previewCenterPosition)
        centerSeam = null
        endSeam()
    }
}
