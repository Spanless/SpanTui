import QtQuick
import SpanTui

Row {
    id: root

    property string size: "md"

    spacing: Theme.spaceSm

    ChromeButton {
        anchors.verticalCenter: parent.verticalCenter
        size: root.size
        kind: "ghost"
        checked: WorkspaceLayout.leftShown
        iconName: "panel-left"
        tip: qsTr("Toggle project sidebar")
        onClicked: WorkspaceController.toggleSidePanel("left")
    }
    ChromeButton {
        anchors.verticalCenter: parent.verticalCenter
        size: root.size
        kind: "ghost"
        checked: WorkspaceLayout.rightShown
        iconName: "panel-right"
        tip: qsTr("Toggle side panel")
        onClicked: WorkspaceController.toggleSidePanel("right")
    }
}
