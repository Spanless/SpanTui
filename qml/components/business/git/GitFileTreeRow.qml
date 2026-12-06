pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SpanTui

ListItem {
    id: root

    property string fileName: ""
    property bool directory: false
    property bool expanded: false
    property bool revealed: true
    property bool animateReveal: false
    property bool revealReady: false
    // Skip height animation when ListView recycles this delegate for another row.
    property int recycleKey: 0
    property bool loading: false
    property bool rootDirectory: false
    property int depth: 0
    property string gitStatus: ""
    property string aggregateGitStatus: ""
    property bool contentVisible: true
    property bool statusVisible: true
    property string statusText: ""

    readonly property string effectiveGitStatus:
        directory ? aggregateGitStatus : gitStatus

    readonly property color statusColor: Theme.gitStatusColor(effectiveGitStatus)

    expandable: directory
    toggleOnPress: false
    height: revealed ? rowHeight : 0
    implicitHeight: height
    clip: height < rowHeight
    enabled: height > 1
    opacity: height > 0.5 ? 1 : 0 // style-ok: half-grown collapse threshold

    Component.onCompleted: revealReady = true
    onRecycleKeyChanged: {
        revealReady = false
        Qt.callLater(function() { root.revealReady = true })
    }

    Behavior on height {
        enabled: root.animateReveal && root.revealReady
        NumberAnimation {
            duration: Theme.durFast
            easing.type: Easing.OutCubic
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: root.contentVisible
                            ? root.depth * Theme.treeDepthStep : 0
        spacing: Theme.spaceSm
        z: Theme.zRaised
        visible: root.opacity > 0

        TreeChevron {
            Layout.preferredWidth: Theme.iconSm
            Layout.preferredHeight: Theme.iconSm
            visible: root.contentVisible && root.directory && !root.loading
            expanded: root.expanded
            interactive: true
            onToggled: root.toggled()
        }

        Loader {
            Layout.preferredWidth: Theme.iconSm
            Layout.preferredHeight: Theme.iconSm
            visible: root.contentVisible && root.directory && root.loading
            active: root.directory && root.loading
            sourceComponent: loadingSpinnerComponent
        }

        Item {
            Layout.preferredWidth: Theme.iconSm
            Layout.preferredHeight: Theme.iconSm
            visible: root.contentVisible && !root.directory
        }

        FileIcon {
            visible: root.contentVisible
            fileName: root.fileName
            isDir: root.directory
            expanded: root.expanded
            isRoot: root.rootDirectory
            size: Theme.iconMd
            color: root.statusColor
        }

        UiText {
            visible: root.contentVisible
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            size: "md"
            text: root.fileName
            color: root.statusColor
            elide: Text.ElideRight
        }

        GitStatusMark {
            id: statusMark
            status: root.effectiveGitStatus
            text: root.statusText.length > 0 ? root.statusText : statusMark.letter
            visible: root.contentVisible && root.statusVisible && text.length > 0
        }
    }

    Component {
        id: loadingSpinnerComponent
        LoadingSpinner {
            active: root.contentVisible && root.directory && root.loading
            size: Theme.iconSm
        }
    }
}
