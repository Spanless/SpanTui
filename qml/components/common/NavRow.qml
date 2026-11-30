import QtQuick
import QtQuick.Layouts
import SpanTui

ListItem {
    id: root

    property string icon: ""
    property string label: ""
    property color contentColor: Theme.text
    property color iconColor: selected || hovered ? contentColor : Theme.muted
    Behavior on iconColor { ColorAnimation { duration: Theme.durHover } }
    property bool shimmer: false
    property alias trailing: trailingHost.data

    cursorShape: Qt.PointingHandCursor

    RowLayout {
        anchors.fill: parent
        spacing: Theme.spaceSm
        Icon {
            name: root.icon
            size: root.contentIcon
            color: root.iconColor
            hovered: root.hovered
            pressed: root.mouseArea.pressed
            active: root.selected
        }
        UiText {
            Layout.fillWidth: true
            color: root.contentColor
            shimmer: root.shimmer
            text: root.label
            elide: Text.ElideRight
        }
        Item {
            id: trailingHost
            Layout.alignment: Qt.AlignVCenter
            Layout.preferredWidth: childrenRect.width
            Layout.preferredHeight: childrenRect.height
        }
    }
}
