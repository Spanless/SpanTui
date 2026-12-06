import QtQuick
import SpanTui

ContentContainer {
    required property string id
    required property string kind
    required property string zone
    required property rect cell
    required property int edges
    required property string sessionId
    required property string projectPath
    required property string hostZone
    required property TileDragController dragController

    visible: zone === hostZone
    tileId: id
    tileKind: kind
    tileSessionId: sessionId
    tileProjectPath: projectPath
    tileZone: hostZone
    tileEdges: edges
    lifted: hostZone === "center" && dragController.sourceTileId === id
    liftHovered: lifted && dragController.overSource
    onDragStarted: (scenePos, pressScenePos) => dragController.begin(id, scenePos, pressScenePos)
    onDragMoved: scenePos => dragController.move(id, scenePos)
    onDragReleased: scenePos => dragController.release(id, scenePos)
    onDragCanceled: dragController.cancel(id)
}
