import QtQuick
import SpanTui

Item {
    id: root

    property bool active: false
    property string message: ""

    readonly property int layerOverlay: 20

    visible: active
    z: layerOverlay
    implicitWidth: content.implicitWidth
    implicitHeight: content.implicitHeight

    Rectangle {
        anchors.fill: parent
        color: Theme.surfaceRaised
    }

    Column {
        id: content
        anchors.centerIn: parent
        spacing: Theme.spaceMd

        LoadingSpinner {
            anchors.horizontalCenter: parent.horizontalCenter
            active: root.active
        }

        UiText {
            visible: root.message.length > 0
            anchors.horizontalCenter: parent.horizontalCenter
            text: root.message
            tone: "muted"
            size: "md"
        }
    }
}
