import QtQuick
import SpanTui

Image {
    id: root

    property string path: ""
    property real size: Theme.iconMd
    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)

    width: size
    height: size
    source: path.length > 0
            ? "image://programicon/" + encodeURIComponent(path.replace(/\\/g, "/"))
            : ""
    sourceSize: Qt.size(Math.ceil(size * renderDpr), Math.ceil(size * renderDpr))
    fillMode: Image.PreserveAspectFit
    smooth: true
    asynchronous: true
}
