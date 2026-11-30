pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import SpanTui

Item {
    id: root
    readonly property int layerSeam: 30
    readonly property int layerBody: 12
    readonly property int layerTile: 11
    z: root.layerTile
    implicitWidth: 0
    implicitHeight: 0

    property string tileId: ""
    property string tileKind: ""
    property string tileSessionId: ""
    property string tileProjectPath: ""
    property string sessionId: tileSessionId
    property string projectPath: tileProjectPath
    property string tileZone: "center"
    property int tileColumn: 0
    property int tileRow: 0
    property int tileRowSpan: 1
    property bool zoneStacked: false
    property Item canvas: null
    readonly property bool dragging: header.dragging
    property bool closing: false
    property bool geometryReady: false
    property int sessionRevision: 0
    property bool editingMarkdown: false
    signal editorFindRequested()
    readonly property int lifecycleNormal: 0
    readonly property int lifecycleMoving: 1
    readonly property int lifecycleHidden: 2
    readonly property int lifecycleClosing: 3

    Behavior on x {
        enabled: root.geometryReady && root.canvas
                 && root.canvas.interactionAnimationsEnabled
                 && !root.dragging && !root.canvas.resizeActive
        NumberAnimation { id: xAnim; duration: Theme.durMid; easing.type: Easing.OutCubic }
    }
    Behavior on y {
        enabled: root.geometryReady && root.canvas
                 && root.canvas.interactionAnimationsEnabled
                 && !root.dragging && !root.canvas.resizeActive
        NumberAnimation { id: yAnim; duration: Theme.durMid; easing.type: Easing.OutCubic }
    }
    readonly property bool containerMoving: root.dragging
                                            || (xAnim ? xAnim.running : false)
                                            || (yAnim ? yAnim.running : false)
                                            || (root.canvas ? root.canvas.resizeActive : false)
    readonly property bool effectiveResizeDeferred: (root.hostWindow ? root.hostWindow.panelResizeActive : false)
                                                    || root.containerMoving
    // Exclude x/y changes: moving a container is not a terminal resize.
    readonly property int contentLifecycle: root.closing ? root.lifecycleClosing
                                        : !root.visible ? root.lifecycleHidden
                                        : root.effectiveResizeDeferred ? root.lifecycleMoving
                                                                       : root.lifecycleNormal
    readonly property ProjectContext projectContext:
        projectPath.length > 0 ? WorkspaceController.projectContext(projectPath)
                               : null
    readonly property FileTreeModel projectFileTree:
        projectContext ? projectContext.fileTree : null
    readonly property GitRepository projectGit:
        projectContext ? projectContext.gitRepository : null
    readonly property DocumentManager editorDocuments:
        tileKind === "editor" && projectContext
        ? projectContext.editorDocuments(tileId) : null

    signal dragBegan(point globalPos)
    signal dragMoved(point globalPos)
    signal dragEnded(point globalPos)

    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property bool isFocused: WorkspaceLayout.focusedTileId === tileId
    readonly property Window hostWindow: Window.window
    readonly property Item windowFocusItem: hostWindow ? hostWindow.activeFocusItem : null
    readonly property bool hasPaneHeader: tileKind !== "projects"
    readonly property bool isRightmostCenterColumn: tileZone === "center"
        && (tileColumn === Math.max(0, WorkspaceLayout.centerColumnWidths.length - 1))
    readonly property RemoteSystemMonitor remoteMonitor: {
        const context = projectPath.length > 0 ? WorkspaceController.remoteContextForScope(projectPath) : null
        return context ? context.systemMonitor : null
    }

    function closeThis() {
        if (root.tileKind === "terminal") {
            terminalCloseDialog.openFor(TerminalSettings.terminateOnTileClose,
                                        function(terminateSession) {
                TerminalSettings.terminateOnTileClose = terminateSession
                root.closing = true
                if (!WorkspaceController.closeTerminalTile(root.tileId, terminateSession))
                    root.closing = false
            })
            return
        }
        WorkspaceController.requestCloseTile(root.tileId)
    }

    function activateThis() {
        WorkspaceController.focusTile(root.tileId)
    }

    onWindowFocusItemChanged: {
        let item = root.windowFocusItem
        while (item) {
            if (item === root) {
                root.activateThis()
                return
            }
            item = item.parent
        }
    }

    Component.onCompleted: {
        if (root.tileZone === "center" && WindowChrome && WindowChrome.addInteractiveItem)
            WindowChrome.addInteractiveItem(header.interactiveContent)
        root.geometryReady = true
    }

    Connections {
        target: TerminalManager
        function onSessionStatesChanged() { root.sessionRevision += 1 }
    }
    Connections {
        target: SessionModel
        function onSessionsChanged() { root.sessionRevision += 1 }
    }
    Connections {
        target: root.editorDocuments
        function onActiveDocumentChanged(): void {
            if (root.editorDocuments && !root.editorDocuments.activeMarkdown)
                root.editingMarkdown = false
        }
    }
    Rectangle {
        anchors.fill: parent
        color: Theme.surfaceRaised
    }

    PixelLine {
        z: root.layerSeam
        vertical: true
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        lineColor: Theme.border
        visible: !(root.isRightmostCenterColumn && root.canvas
                   && root.canvas.rightDockWidth > 0)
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
        z: root.layerBody
        clip: true
        spacing: 0

        PaneHeader {
            id: header
            Layout.fillWidth: true
            Layout.preferredHeight: root.tileRow === 0 && root.hostWindow && root.hostWindow.topBarHeight > 0
                                    ? root.hostWindow.topBarHeight : Theme.paneHeaderH
            leadingInset: root.tileZone === "center" && root.tileRow === 0 && root.tileColumn === 0
                          && root.hostWindow ? root.hostWindow.topLeftInset : 0
            trailingInset: root.tileZone === "center" && root.tileRow === 0 && root.isRightmostCenterColumn
                           && WorkspaceLayout.rightWidth <= 0 && root.hostWindow
                           ? root.hostWindow.topRightInset : 0
            visible: root.hasPaneHeader
            dragEnabled: root.tileZone === "center"

            onPressed: root.activateThis()
            onDragBegan: pos => root.dragBegan(pos)
            onDragMoved: pos => root.dragMoved(pos)
            onDragEnded: pos => root.dragEnded(pos)
            onDragCanceled: { }

            leading: Loader {
                anchors.fill: parent
                sourceComponent: {
                    switch (root.tileKind) {
                    case "terminal": return terminalHeader
                    case "editor": return editorHeader
                    default: return null
                    }
                }
            }

            ChromeButton {
                size: "sm"
                kind: "ghost"
                iconName: "x"
                tip: qsTr("Close pane")
                onClicked: root.closeThis()
            }
        }

        PixelLine {
            id: headerSeam
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
            visible: root.hasPaneHeader
            lineColor: Theme.border
        }

        Loader {
            id: bodyLoader
            Layout.fillWidth: true
            Layout.fillHeight: true
            // WorkspaceCanvas creates one delegate set per zone; inactive mirror delegates must
            // not instantiate a second TerminalView for the same session.
            active: root.visible && !root.closing
            sourceComponent: {
                switch (root.tileKind) {
                case "projects": return projectsBody
                case "terminal": return terminalBody
                case "editor": return editorBody
                default: return null
                }
            }
        }
    }

    Component {
        id: terminalHeader
        TerminalHeaderRow {
            id: terminalHeaderRow
            readonly property TerminalSession termSession: {
                const _ = root.sessionRevision
                return TerminalManager.session(root.sessionId)
            }
            title: {
                const _ = root.sessionRevision
                return TerminalManager.sessionTitle(root.sessionId)
                      || SessionModel.nameForSessionId(root.sessionId)
                      || qsTr("Terminal")
            }
            running: termSession !== null && termSession.running
            busy: termSession !== null && termSession.running && termSession.active
            focused: root.isFocused
            branchAvailable: Boolean(root.projectGit && root.projectGit.available)
            branchName: root.projectGit ? root.projectGit.currentBranch : ""
            diffAdditions: root.projectGit ? root.projectGit.diffAdditions : 0
            diffDeletions: root.projectGit ? root.projectGit.diffDeletions : 0
            branchMenuOpen: terminalBranchPopup.opened
            sessionId: root.sessionId
            remoteMonitor: root.remoteMonitor
            onBranchClicked: anchor => {
                root.activateThis()
                if (!terminalBranchPopup.opened)
                    terminalHeaderRow.dismissResources()
                terminalBranchPopup.openBelow(anchor)
            }
            onResourceDetailOpening: terminalBranchPopup.close()
        }
    }

    Component {
        id: editorHeader
        EditorHeaderRow {
            documents: root.editorDocuments
            count: root.editorDocuments ? root.editorDocuments.count : 0
            activeIndex: root.editorDocuments ? root.editorDocuments.activeIndex : -1
            activeMarkdown: root.editorDocuments ? root.editorDocuments.activeMarkdown : false
            activeModified: root.editorDocuments ? root.editorDocuments.activeModified : false
            focused: root.isFocused
            editingMarkdown: root.editingMarkdown
            findShortcut: Shortcuts.nativeText("editor.find")
            saveShortcut: Shortcuts.nativeText("editor.save")
            onDocumentActivated: index => {
                root.activateThis()
                if (root.editorDocuments)
                    root.editorDocuments.activate(index)
            }
            onDocumentCloseRequested: index => {
                if (root.editorDocuments)
                    root.editorDocuments.closeDocument(index)
            }
            onCloseOthersRequested: index => {
                if (root.editorDocuments)
                    root.editorDocuments.closeOthers(index)
            }
            onCloseAllRequested: {
                if (root.editorDocuments)
                    root.editorDocuments.closeAll()
            }
            onEditingMarkdownToggled: {
                root.activateThis()
                root.editingMarkdown = !root.editingMarkdown
            }
            onFindRequested: {
                root.activateThis()
                root.editorFindRequested()
            }
            onSaveRequested: {
                root.activateThis()
                if (root.editorDocuments)
                    root.editorDocuments.saveActiveDocument()
            }
        }
    }
    Component {
        id: projectsBody
        Sidebar { anchors.fill: parent }
    }

    Component {
        id: terminalBody
        TerminalPane {
            anchors.fill: parent
            sessionId: root.sessionId
            color: Theme.terminalBackdrop
            backgroundEnabled: true
            interactionAnimationsEnabled: root.hostWindow
                ? root.hostWindow.interactionAnimationsEnabled : true
            contentLifecycle: root.contentLifecycle
        }
    }

    Component {
        id: editorBody
        PreviewPane {
            id: editorPreviewPane
            anchors.fill: parent
            documentManager: root.editorDocuments
            gitRepository: root.projectGit
            editingMarkdown: root.editingMarkdown
            backgroundEnabled: true
            resizeDeferred: root.effectiveResizeDeferred
            onFileLinkActivated: function(target) {
                WorkspaceController.openFileUrl(root.projectPath, target)
            }
            Connections {
                target: root
                function onEditorFindRequested(): void {
                    editorPreviewPane.openFind()
                }
            }
        }
    }

    BranchPopup {
        id: terminalBranchPopup
        repository: root.projectGit
        parent: root.hostWindow ? root.hostWindow.contentItem : root
    }
    TerminalCloseDialog { id: terminalCloseDialog }
}
