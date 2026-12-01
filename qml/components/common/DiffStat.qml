import QtQuick
import SpanTui

Row {
    id: root

    property int additions: 0
    property int deletions: 0
    property int px: Theme.uiSm

    spacing: Theme.spaceSm

    MonoText {
        anchors.verticalCenter: parent.verticalCenter
        visible: root.additions > 0
        text: "+" + root.additions
        color: Theme.gitAdded
        px: root.px
    }
    MonoText {
        anchors.verticalCenter: parent.verticalCenter
        visible: root.deletions > 0
        text: "-" + root.deletions
        color: Theme.gitDeleted
        px: root.px
    }
}
