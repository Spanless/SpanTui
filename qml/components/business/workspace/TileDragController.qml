import QtQuick
import SpanTui

QtObject {
    id: drag

    required property Item canvas
    required property real islandX
    required property real islandY

    property string sourceTileId: ""
    readonly property bool active: sourceTileId.length > 0
    property point pointer: Qt.point(0, 0)
    property point origin: Qt.point(0, 0)
    property bool hasOrigin: false
    property bool guardOriginBand: false
    property bool overSource: false
    property bool hasDrop: false
    property int slot: -1
    property string targetTileId: ""
    property rect zone: Qt.rect(0, 0, 0, 0)

    readonly property Connections layoutWatch: Connections {
        target: WorkspaceLayout
        function onTilesChanged(): void { drag.revalidate() }
        function onGeometryChanged(): void { drag.revalidate() }
    }

    function begin(tileId: string, scenePos: point, pressScenePos: point): void {
        reset()
        if (WorkspaceLayout.tileById(tileId).id === undefined)
            return
        sourceTileId = tileId
        const press = canvas.mapFromItem(null, pressScenePos.x, pressScenePos.y)
        origin = Qt.point(press.x - islandX, press.y - islandY)
        hasOrigin = true
        guardOriginBand = true
        move(tileId, scenePos)
    }

    function move(tileId: string, scenePos: point): void {
        if (!active || tileId !== sourceTileId)
            return
        pointer = canvas.mapFromItem(null, scenePos.x, scenePos.y)
        resolve()
    }

    function release(tileId: string, scenePos: point): void {
        if (!active || tileId !== sourceTileId)
            return
        move(tileId, scenePos)
        const dropped = hasDrop
        const target = targetTileId
        const dropSlot = slot
        reset()
        if (dropped)
            WorkspaceLayout.applyCenterDrop(tileId, target, dropSlot)
    }

    function cancel(tileId: string): void {
        if (tileId === sourceTileId)
            reset()
    }

    function abort(): void {
        reset()
    }

    function revalidate(): void {
        if (!active)
            return
        if (WorkspaceLayout.tileById(sourceTileId).id === undefined)
            reset()
        else
            resolve()
    }

    function resolve(): void {
        const res = WorkspaceLayout.resolveCenterDrop(sourceTileId, pointer.x - islandX, pointer.y - islandY,
                                                      hasDrop ? targetTileId : "", hasDrop ? slot : -1,
                                                      hasOrigin ? origin.x : NaN, hasOrigin ? origin.y : NaN,
                                                      guardOriginBand)
        if (guardOriginBand && (Boolean(res.ok) || !Boolean(res.overSource) || !Boolean(res.originGuarded)))
            guardOriginBand = false
        const nextOverSource = Boolean(res.overSource)
        if (overSource !== nextOverSource)
            overSource = nextOverSource
        if (!res.ok) {
            clearDrop()
            return
        }
        if (zone.x !== res.x || zone.y !== res.y || zone.width !== res.width || zone.height !== res.height)
            zone = Qt.rect(res.x, res.y, res.width, res.height)
        if (targetTileId !== res.targetTileId)
            targetTileId = res.targetTileId
        if (slot !== res.slot)
            slot = res.slot
        hasDrop = true
    }

    function clearDrop(): void {
        hasDrop = false
        slot = -1
        targetTileId = ""
    }

    function reset(): void {
        clearDrop()
        overSource = false
        hasOrigin = false
        guardOriginBand = false
        sourceTileId = ""
    }
}
