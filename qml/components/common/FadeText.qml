import QtQuick
import SpanTui

Item {
    id: root

    property alias text: label.text
    property string size: "md"
    property string tone: "default"
    property alias color: label.color
    property color fadeColor: Theme.surfaceRaised
    property real fadeWidth: Theme.sizeMd

    implicitWidth: label.implicitWidth
    implicitHeight: label.implicitHeight

    UiText {
        id: label
        width: parent.width
        height: parent.height
        size: root.size
        tone: root.tone
        elide: Text.ElideNone
        clip: true
        verticalAlignment: Text.AlignVCenter
    }

    Item {
        visible: label.contentWidth > label.width
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Math.min(root.fadeWidth, parent.width)

        // QML Gradient runs top-to-bottom; rotate 90deg for horizontal fade.
        Rectangle {
            anchors.centerIn: parent
            width: parent.height
            height: parent.width
            rotation: -90
            gradient: Gradient {
                GradientStop { position: 0.0; color: "transparent" }
                GradientStop { position: 1.0; color: root.fadeColor }
            }
        }
    }
}
