pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SpanTui

ListItem {
    id: root

    property string path: ""
    property string oldPath: ""
    property string gitStatus: "modified"
    property int additions: 0
    property int deletions: 0
    property bool expanded: false
    property bool binary: false
    property int indent: 0
    property bool showDirectory: true
    property real statWidth: 0

    signal toggleRequested()
    signal openRequested()

    readonly property string fileName: {
        const parts = path.split("/")
        return parts.length > 0 ? parts[parts.length - 1] : path
    }
    readonly property string directoryPath: {
        const slash = path.lastIndexOf("/")
        return slash > 0 ? path.substring(0, slash) : ""
    }
    readonly property bool renamed: oldPath.length > 0 && oldPath !== path
    readonly property string oldLabel: {
        if (!renamed)
            return ""
        const parts = oldPath.split("/")
        const oldName = parts[parts.length - 1]
        return oldName !== fileName ? oldName : oldPath
    }
    readonly property color statusColor: Theme.gitStatusColor(gitStatus)
    readonly property bool directoryShown: showDirectory && directoryPath.length > 0

    cursorShape: Qt.PointingHandCursor
    expandable: false
    toggleOnPress: false
    onPathChanged: clickToggleTimer.stop()
    onClicked: mouse => {
        if (mouse.button === Qt.LeftButton)
            clickToggleTimer.restart()
    }
    onDoubleClicked: mouse => {
        if (mouse.button === Qt.LeftButton) {
            clickToggleTimer.stop()
            root.openRequested()
        }
    }

    Timer {
        id: clickToggleTimer
        interval: Theme.durMid
        repeat: false
        onTriggered: root.toggleRequested()
    }

    // Measure via TextMetrics: elided Text reports its elided width as implicitWidth.
    TextMetrics { id: nameMetrics; font: nameText.font; text: nameText.text }
    TextMetrics { id: oldMetrics; font: oldText.font; text: oldText.text }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: root.indent
        spacing: root.contentGap
        z: Theme.zRaised

        TreeChevron {
            Layout.preferredWidth: Theme.iconSm
            Layout.minimumWidth: Theme.iconSm
            Layout.preferredHeight: Theme.iconSm
            expanded: root.expanded
            interactive: true
            onToggled: {
                clickToggleTimer.stop()
                root.toggleRequested()
            }
        }
        FileIcon {
            fileName: root.fileName
            size: Theme.iconMd
            color: root.statusColor
        }
        UiText {
            id: nameText
            readonly property real naturalWidth: Math.ceil(nameMetrics.advanceWidth) + 1
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.preferredWidth: naturalWidth
            Layout.maximumWidth: naturalWidth
            text: root.fileName
            color: root.statusColor
            font.strikeout: root.gitStatus === "deleted"
            size: "md"
            elide: Text.ElideRight
        }
        UiText {
            id: oldText
            readonly property real naturalWidth: Math.ceil(oldMetrics.advanceWidth) + 1
            visible: root.renamed
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.preferredWidth: naturalWidth
            Layout.maximumWidth: naturalWidth
            text: "← " + root.oldLabel
            tone: "muted"
            size: "sm"
            elide: Text.ElideMiddle
        }
        UiText {
            id: dirText
            visible: root.directoryShown
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.preferredWidth: 0
            opacity: width >= Theme.sizeLg * 2 ? 1 : 0
            text: root.directoryPath
            tone: "muted"
            size: "sm"
            elide: Text.ElideLeft
        }
        Item {
            visible: !root.directoryShown
            Layout.fillWidth: true
        }
        UiText {
            visible: root.binary
            text: qsTr("Binary")
            tone: "muted"
            size: "sm"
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

    // Lazy Loader: instantiating a ToolTip per row hurts scroll performance.
    Loader {
        anchors.fill: parent
        active: root.hovered && (nameText.truncated || oldText.truncated
                                 || (dirText.visible && dirText.truncated))
        sourceComponent: Item {
            Tip {
                visible: true
                text: root.renamed ? root.oldPath + " → " + root.path : root.path
            }
        }
    }
}
