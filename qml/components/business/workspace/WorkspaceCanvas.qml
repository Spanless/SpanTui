pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SpanTui

Item {
    id: root

    property bool interactionAnimationsEnabled: true
    readonly property bool resizeActive: seams.seamDragging
    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property real hairline: PixelGrid.hairline(renderDpr)
    readonly property int layerSlot: 1
    readonly property int layerColumnSeam: 20
    readonly property int layerRowSeam: 21
    readonly property int layerEdgeHandle: 30
    readonly property int layerPerimeter: 32
    readonly property int layerDragPreview: 35
    readonly property int layerDropTarget: 40
    readonly property int layerDragShield: 45
    readonly property int layerDragGhost: 50
    readonly property int layerOverlayCatcher: 60
    readonly property int layerOverlay: 61
    readonly property real overlayMaxShare: 0.85
    readonly property bool overlayOpen: WorkspaceLayout.leftOverlayOpen || WorkspaceLayout.rightOverlayOpen
    readonly property real islandX: WorkspaceLayout.leftWidth
    readonly property real islandY: 0
    readonly property real rightDockWidth: WorkspaceLayout.rightWidth
    readonly property real islandW: Math.max(0, width - islandX - rightDockWidth)
    readonly property real islandH: height
    readonly property bool windowActive: Window.active

    onWindowActiveChanged: {
        if (!windowActive)
            tileDrag.abort()
    }

    function previewViewport(): void {
        WindowTransition.previewLocalViewport(Math.round(width), Math.round(height))
    }

    onWidthChanged: previewViewport()
    onHeightChanged: previewViewport()
    Component.onCompleted: previewViewport()

    Connections {
        target: WindowTransition
        function onEpochChanged(): void { root.previewViewport() }
    }

    CanvasSeamController {
        id: seams
        canvas: root
    }

    TileDragController {
        id: tileDrag
        canvas: root
        islandX: root.islandX
        islandY: root.islandY
    }

    Shortcut {
        sequence: "Escape"
        enabled: tileDrag.active
        onActivated: tileDrag.abort()
    }

    function overlayWidth(panelWidth: real): real {
        return Math.min(panelWidth, Math.round(root.width * root.overlayMaxShare))
    }

    readonly property string openOverlay: WorkspaceLayout.leftOverlayOpen ? "left"
                                          : WorkspaceLayout.rightOverlayOpen ? "right" : ""
    property Item focusBeforeOverlay: null
    onOpenOverlayChanged: {
        if (openOverlay.length > 0) {
            if (!focusBeforeOverlay)
                focusBeforeOverlay = Window.activeFocusItem
            const slot = openOverlay === "left" ? leftSlot : rightSlot
            slot.forceActiveFocus()
        } else if (focusBeforeOverlay) {
            focusBeforeOverlay.forceActiveFocus()
            focusBeforeOverlay = null
        }
    }

    MouseArea {
        anchors.fill: parent
        z: root.layerOverlayCatcher
        visible: root.overlayOpen
        acceptedButtons: Qt.AllButtons
        onPressed: WorkspaceLayout.closeOverlays()
        onWheel: wheel => { wheel.accepted = true }
    }

    CrispSurface {
        z: root.layerOverlay - 1
        x: leftSlot.x
        y: leftSlot.y
        width: leftSlot.width
        height: leftSlot.height
        visible: leftSlot.floating && leftSlot.visible
        elevation: "floating"
        fillTopColor: Theme.surfaceBase
        strokeEnabled: false
    }
    CrispSurface {
        z: root.layerOverlay - 1
        x: rightSlot.x
        y: rightSlot.y
        width: rightSlot.width
        height: rightSlot.height
        visible: rightSlot.floating && rightSlot.visible
        elevation: "floating"
        fillTopColor: Theme.surfaceBase
        strokeEnabled: false
    }

    FocusScope {
        id: leftSlot
        readonly property bool floating: WorkspaceLayout.leftFloating
        readonly property bool open: WorkspaceLayout.leftOverlayOpen
        x: floating && !open ? -width : 0
        y: root.islandY
        z: floating ? root.layerOverlay : root.layerSlot
        width: floating ? root.overlayWidth(WorkspaceLayout.leftPanelWidth) : WorkspaceLayout.leftWidth
        height: root.islandH
        visible: floating ? open || slideIn.running : width > 0
        Keys.onEscapePressed: WorkspaceLayout.closeOverlays()

        Behavior on x {
            enabled: leftSlot.floating && root.interactionAnimationsEnabled
            NumberAnimation { id: slideIn; duration: Theme.durMid; easing.type: Easing.OutCubic }
        }

        Repeater {
            model: WorkspaceLayout
            delegate: ZoneTileDelegate {
                hostZone: "left"
                dragController: tileDrag
                canvas: root
                width: leftSlot.width
                height: leftSlot.height
            }
        }
    }

    Item {
        id: island
        objectName: "workspaceCenterCard"
        x: root.islandX
        y: root.islandY
        z: root.layerSlot
        width: root.islandW
        height: root.islandH
        clip: true

        Item {
            id: centerViewport
            anchors.fill: parent
            clip: true

            Item {
                id: centerSlot
                anchors.fill: parent

                Repeater {
                    model: WorkspaceLayout
                    delegate: ZoneTileDelegate {
                        hostZone: "center"
                        dragController: tileDrag
                        canvas: root
                        x: cell.x
                        y: cell.y
                        width: cell.width
                        height: cell.height
                    }
                }

                Repeater {
                    model: WorkspaceLayout.centerSeams.length
                    delegate: CanvasSeamHandle {
                        required property int index
                        readonly property var seam: WorkspaceLayout.centerSeams[index] || ({})
                        readonly property bool vertical: Boolean(seam.vertical)
                        orientation: vertical ? Qt.Vertical : Qt.Horizontal
                        x: vertical ? Number(seam.x) - width / 2 : Number(seam.x)
                        y: vertical ? Number(seam.y) : Number(seam.y) - height / 2
                        width: vertical ? Theme.handleW : Number(seam.length)
                        height: vertical ? Number(seam.length) : Theme.handleW
                        z: vertical ? root.layerColumnSeam : root.layerRowSeam
                        edge: vertical ? "right" : "bottom"
                        enabled: Number(seam.maxPosition) > Number(seam.minPosition)
                        interactionAnimationsEnabled: root.interactionAnimationsEnabled
                        onDragStarted: seams.beginCenterSeam(seam)
                        onDragged: delta => seams.updateCenterPreview(delta)
                        onDragEnded: seams.commitCenterSeam()
                    }
                }

                PixelLine {
                    visible: seams.seamDragging && seams.seamKind === "center"
                    z: root.layerDragPreview
                    vertical: seams.previewLineVertical
                    x: seams.previewLineX - root.islandX
                    y: seams.previewLineY - root.islandY
                    width: vertical ? implicitWidth : seams.previewLineLength
                    height: vertical ? seams.previewLineLength : implicitHeight
                    lineColor: Theme.accent
                }

                CanvasDropTarget {
                    z: root.layerDropTarget
                    interactionAnimationsEnabled: root.interactionAnimationsEnabled
                    dragController: tileDrag
                }
            }
        }
    }

    FocusScope {
        id: rightSlot
        readonly property bool floating: WorkspaceLayout.rightFloating
        readonly property bool open: WorkspaceLayout.rightOverlayOpen
        x: floating && !open ? root.width : root.width - width
        y: root.islandY
        z: floating ? root.layerOverlay : root.layerSlot
        width: floating ? root.overlayWidth(WorkspaceLayout.rightPanelWidth) : WorkspaceLayout.rightWidth
        height: root.islandH
        visible: floating ? open || slideInRight.running : width > 0
        Keys.onEscapePressed: WorkspaceLayout.closeOverlays()

        Behavior on x {
            enabled: rightSlot.floating && root.interactionAnimationsEnabled
            NumberAnimation { id: slideInRight; duration: Theme.durMid; easing.type: Easing.OutCubic }
        }

        RightDock {
            anchors.fill: parent
        }
    }

    CanvasSeamHandle {
        id: leftSeam
        x: root.islandX - width / 2
        y: root.islandY
        width: Theme.handleW
        height: root.islandH
        z: root.layerEdgeHandle
        visible: WorkspaceLayout.leftWidth > 0
        railEndInset: 6
        edge: "right"
        interactionAnimationsEnabled: root.interactionAnimationsEnabled
        onDragStarted: seams.beginLeftSeam()
        onDragged: delta => seams.updateLeftPreview(delta)
        onDragEnded: seams.commitLeftSeam()
    }
    CanvasSeamHandle {
        id: rightSeam
        x: root.width - WorkspaceLayout.rightWidth - width / 2
        y: root.islandY
        width: Theme.handleW
        height: root.islandH
        z: root.layerEdgeHandle
        visible: WorkspaceLayout.rightWidth > 0
        railEndInset: 6
        edge: "left"
        interactionAnimationsEnabled: root.interactionAnimationsEnabled
        onDragStarted: seams.beginRightSeam()
        onDragged: delta => seams.updateRightPreview(delta)
        onDragEnded: seams.commitRightSeam()
    }
    MouseArea {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 36  // style-ok: collapsed-sidebar reopen hit strip
        z: root.layerEdgeHandle - 1
        visible: WorkspaceLayout.leftCollapsed
        cursorShape: Qt.PointingHandCursor
        onClicked: WorkspaceController.toggleSidePanel("left")
    }

    PixelLine {
        visible: seams.seamDragging && (seams.seamKind === "left" || seams.seamKind === "right")
        z: root.layerDragPreview
        vertical: true
        x: seams.previewLineX
        y: seams.previewLineY
        width: implicitWidth
        height: seams.previewLineLength
        lineColor: Theme.accent
    }

    PixelLine {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        z: root.layerPerimeter
        vertical: true
        lineColor: Theme.border
    }

    MouseArea {
        anchors.fill: parent
        z: root.layerDragShield
        visible: tileDrag.active
        acceptedButtons: Qt.NoButton
        cursorShape: Qt.ClosedHandCursor
    }

    CanvasDragGhost {
        z: root.layerDragGhost
        canvas: root
        dragController: tileDrag
        interactionAnimationsEnabled: root.interactionAnimationsEnabled
        devicePixelRatio: root.renderDpr
    }
}
