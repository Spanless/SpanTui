import QtQuick
import QtQuick.Layouts
import SpanTui

ListItem {
    id: root

    property string path: ""
    property int additions: 0
    property int deletions: 0
    property bool expanded: true
    property real statWidth: 0

    signal toggleRequested()

    cursorShape: Qt.PointingHandCursor
    expandable: true
    onToggled: root.toggleRequested()

    // Measure via TextMetrics: an elided Text reports its elided width as implicitWidth.
    TextMetrics { id: pathMetrics; font: pathText.font; text: pathText.text }

    RowLayout {
        anchors.fill: parent
        spacing: root.contentGap
        z: Theme.zRaised

        TreeChevron {
            Layout.preferredWidth: Theme.iconSm
            Layout.minimumWidth: Theme.iconSm
            Layout.preferredHeight: Theme.iconSm
            expanded: root.expanded
            interactive: false
        }
        FileIcon {
            isDir: true
            expanded: root.expanded
            size: Theme.iconMd
            color: Theme.muted
        }
        UiText {
            id: pathText
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.preferredWidth: Math.ceil(pathMetrics.advanceWidth) + 1
            Layout.maximumWidth: Math.ceil(pathMetrics.advanceWidth) + 1
            text: root.path.length > 0 ? root.path : qsTr("Repository root")
            size: "md"
            elide: Text.ElideLeft
        }
        Item {
            Layout.fillWidth: true
        }
        Item {
            readonly property real columnWidth: Math.max(root.statWidth, stat.implicitWidth)
            Layout.preferredWidth: columnWidth
            Layout.minimumWidth: columnWidth
            Layout.fillHeight: true
            DiffStat {
                id: stat
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                additions: root.additions
                deletions: root.deletions
            }
        }
    }

    HoverTip {
        shown: root.hovered && pathText.truncated
        text: root.path
    }
}
