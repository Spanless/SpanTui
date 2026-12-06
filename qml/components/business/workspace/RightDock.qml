pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import SpanTui

Item {
    id: root

    property bool _gitVisited: false
    property bool _filesVisited: false
    property bool _remoteVisited: false

    readonly property string page: WorkspaceLayout.rightPage
    readonly property string projectPath: WorkspaceController.boundTerminalProjectPath
    readonly property ProjectContext projectContext:
        (root.visible || _gitVisited || _filesVisited) && projectPath.length > 0
        ? WorkspaceController.projectContext(projectPath) : null
    readonly property FileTreeModel projectFileTree: projectContext ? projectContext.fileTree : null
    readonly property GitRepository projectGit: projectContext ? projectContext.gitRepository : null
    readonly property string remoteHostId: WorkspaceController.boundRemoteHostId
    readonly property bool remote: remoteHostId.length > 0
    readonly property RemoteHostContext remoteContext:
        (root.visible || _remoteVisited) && remote
        ? WorkspaceController.remoteContext(remoteHostId) : null
    readonly property bool gitAvailable: Tools.gitAvailable
    readonly property bool gitPages: gitAvailable || Tools.checking
    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property Window hostWindow: Window.window
    readonly property real topBandHeight: hostWindow && hostWindow.topBarHeight > 0
                                          ? hostWindow.topBarHeight : Theme.paneHeaderH

    readonly property int layerSeam: 30

    function _latchCurrentPane(): void {
        if (!root.visible)
            return
        if (dockBody.currentIndex === 0) {
            if (root.gitAvailable)
                _gitVisited = true
        } else if (dockBody.currentIndex === 1) {
            _filesVisited = true
        } else if (dockBody.currentIndex === 2) {
            _remoteVisited = true
        }
    }

    onVisibleChanged: _latchCurrentPane()
    onGitAvailableChanged: _latchCurrentPane()

    Component.onCompleted: {
        if (WindowChrome && WindowChrome.addInteractiveItem)
            WindowChrome.addInteractiveItem(pageTabs)
        _latchCurrentPane()
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.surfaceRaised
    }

    PixelLine {
        z: root.layerSeam
        vertical: true
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        lineColor: Theme.border
    }
    PixelLine {
        z: root.layerSeam
        vertical: true
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        lineColor: Theme.border
    }
    PixelLine {
        z: root.layerSeam
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        lineColor: Theme.border
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Item {
            id: dockHeader
            Layout.fillWidth: true
            Layout.preferredHeight: root.topBandHeight

            SegmentedControl {
                id: pageTabs
                visible: !root.remote && root.gitPages
                anchors.left: parent.left
                anchors.leftMargin: Theme.spaceMd + Theme.spaceSm
                anchors.verticalCenter: parent.verticalCenter
                size: "md"
                tone: "subtle"
                iconCellWidth: Theme.sizeMd + Theme.spaceSm
                current: root.page
                model: [
                    { key: "files", iconName: "folder", tip: qsTr("Files") },
                    { key: "diff", iconName: "git-branch", tip: qsTr("Changes") },
                    { key: "history", iconName: "history", tip: qsTr("History") }
                ]
                onPicked: key => WorkspaceLayout.setRightPage(String(key))
            }

            UiText {
                visible: root.remote || !root.gitPages
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.spaceMd + Theme.spaceSm
                anchors.rightMargin: Theme.spaceMd + (root.hostWindow ? root.hostWindow.topRightInset : 0)
                anchors.verticalCenter: parent.verticalCenter
                size: "md"
                text: qsTr("Files")
                elide: Text.ElideRight
            }
        }

        PixelLine {
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
            lineColor: Theme.border
        }

        StackLayout {
            id: dockBody
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: Theme.spaceMd
            // Latch each pane on first visit so hidden panes skip cold-start instantiation
            // while never destroying an active ListView mid-incubation.
            currentIndex: root.remote ? 2 : (root.page === "files" || !root.gitPages ? 1 : 0)
            onCurrentIndexChanged: root._latchCurrentPane()

            Loader {
                Layout.fillWidth: true
                Layout.fillHeight: true
                active: root._gitVisited
                sourceComponent: Component {
                    GitPane {
                        repository: root.projectGit
                        section: root.page
                    }
                }
            }

            Loader {
                Layout.fillWidth: true
                Layout.fillHeight: true
                active: root._filesVisited
                sourceComponent: Component {
                    FileTreePane {
                        fileTreeModel: root.projectFileTree
                        projectPath: root.projectPath
                    }
                }
            }

            Loader {
                Layout.fillWidth: true
                Layout.fillHeight: true
                active: root._remoteVisited
                sourceComponent: Component {
                    RemoteFilePane {
                        fileModel: root.remoteContext ? root.remoteContext.fileModel : null
                        hostName: {
                            const _ = RemoteHosts.count
                            return root.remote ? RemoteHosts.hostName(root.remoteHostId) : ""
                        }
                    }
                }
            }
        }
    }
}
