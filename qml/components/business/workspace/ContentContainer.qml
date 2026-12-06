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
    property int tileEdges: 0
    readonly property bool touchesTop: (tileEdges & WorkspaceLayout.EdgeTop) !== 0
    readonly property bool touchesLeft: (tileEdges & WorkspaceLayout.EdgeLeft) !== 0
    readonly property bool touchesRight: (tileEdges & WorkspaceLayout.EdgeRight) !== 0
    property Item canvas: null
    readonly property bool dragging: header.dragging
    property bool lifted: false
    property bool liftHovered: false
    property bool closing: false
    property bool geometryReady: false
    property int sessionRevision: 0
    property bool editingMarkdown: false
    property string diffMode: "split"
    signal editorFindRequested()
    readonly property int lifecycleNormal: 0
    readonly property int lifecycleMoving: 1
    readonly property int lifecycleHidden: 2
    readonly property int lifecycleClosing: 3

    readonly property bool liftAnimated: root.canvas !== null && root.canvas.interactionAnimationsEnabled
                                         && !Appearance.reduceMotion
    readonly property bool geometryAnimated: root.geometryReady && root.canvas !== null
                                             && root.canvas.interactionAnimationsEnabled
                                             && !root.canvas.resizeActive
    Behavior on x {
        enabled: root.geometryAnimated
        NumberAnimation { id: xAnim; duration: Theme.durMid; easing.type: Easing.OutCubic }
    }
    Behavior on y {
        enabled: root.geometryAnimated
        NumberAnimation { id: yAnim; duration: Theme.durMid; easing.type: Easing.OutCubic }
    }
    Behavior on width {
        enabled: root.geometryAnimated && root.tileZone === "center"
        NumberAnimation { id: widthAnim; duration: Theme.durMid; easing.type: Easing.OutCubic }
    }
    Behavior on height {
        enabled: root.geometryAnimated && root.tileZone === "center"
        NumberAnimation { id: heightAnim; duration: Theme.durMid; easing.type: Easing.OutCubic }
    }
    readonly property bool containerMoving: root.dragging || xAnim.running || yAnim.running
                                            || widthAnim.running || heightAnim.running
                                            || (root.canvas ? root.canvas.resizeActive : false)
    readonly property bool effectiveResizeDeferred: (root.hostWindow ? root.hostWindow.panelResizeActive : false)
                                                    || root.containerMoving
    // Exclude x/y changes: moving a container is not a terminal resize.
    readonly property int contentLifecycle: root.closing ? root.lifecycleClosing
                                        : !root.visible ? root.lifecycleHidden
                                        : root.effectiveResizeDeferred ? root.lifecycleMoving
                                                                       : root.lifecycleNormal
    readonly property ProjectContext projectContext:
        root.visible && projectPath.length > 0
        ? WorkspaceController.projectContext(projectPath)
        : null
    readonly property FileTreeModel projectFileTree:
        projectContext ? projectContext.fileTree : null
    readonly property GitRepository projectGit:
        projectContext ? projectContext.gitRepository : null
    readonly property DocumentManager editorDocuments:
        root.visible && tileKind === "editor" && projectContext
        ? projectContext.editorDocuments(tileId) : null

    property bool _branchPopupLoaded: false
    property bool _closeDialogLoaded: false

    signal dragStarted(point scenePos, point pressScenePos)
    signal dragMoved(point scenePos)
    signal dragReleased(point scenePos)
    signal dragCanceled()

    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property bool isFocused: WorkspaceLayout.focusedTileId === tileId
    readonly property Window hostWindow: Window.window
    readonly property Item windowFocusItem: hostWindow ? hostWindow.activeFocusItem : null
    readonly property bool hasPaneHeader: tileKind !== "projects"
    readonly property bool isRightmostCenterColumn: tileZone === "center" && touchesRight
    readonly property RemoteSystemMonitor remoteMonitor: {
        if (!root.visible || tileKind !== "terminal" || projectPath.length === 0)
            return null
        const context = WorkspaceController.remoteContextForScope(projectPath)
        return context ? context.systemMonitor : null
    }

    function closeThis(): void {
        if (root.tileKind === "terminal") {
            root._closeDialogLoaded = true
            if (closeDialogLoader.item) {
                closeDialogLoader.item.openFor(TerminalSettings.terminateOnTileClose,
                                               function(terminateSession) {
                    TerminalSettings.terminateOnTileClose = terminateSession
                    root.closing = true
                    if (!WorkspaceController.closeTerminalTile(root.tileId, terminateSession))
                        root.closing = false
                })
            }
            return
        }
        WorkspaceController.requestCloseTile(root.tileId)
    }

    function activateThis() {
        WorkspaceController.focusTile(root.tileId)
    }

    function openDiffSourceFile(relativePath: string, line: int, column: int): void {
        if (!relativePath || root.projectPath.length === 0)
            return
        const baseRoot = root.projectGit && root.projectGit.repositoryRoot.length > 0
                         ? root.projectGit.repositoryRoot : root.projectPath
        WorkspaceController.openFile(root.projectPath, baseRoot + "/" + relativePath, line, column)
    }

    onWindowFocusItemChanged: {
        if (!root.visible)
            return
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
        enabled: root.visible && root.tileKind === "terminal"
        function onSessionStatesChanged(): void { root.sessionRevision += 1 }
    }
    Connections {
        target: SessionModel
        enabled: root.visible && root.tileKind === "terminal"
        function onSessionsChanged(): void { root.sessionRevision += 1 }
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
        opacity: root.lifted ? Theme.liftedTileOpacity : 1
        Behavior on opacity {
            enabled: root.liftAnimated
            NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
        }

        PaneHeader {
            id: header
            Layout.fillWidth: true
            Layout.preferredHeight: root.touchesTop && root.hostWindow && root.hostWindow.topBarHeight > 0
                                    ? root.hostWindow.topBarHeight : Theme.paneHeaderH
            leadingInset: root.tileZone === "center" && root.touchesTop && root.touchesLeft
                          && root.hostWindow ? root.hostWindow.topLeftInset : 0
            trailingInset: root.tileZone === "center" && root.touchesTop && root.isRightmostCenterColumn
                           && WorkspaceLayout.rightWidth <= 0 && root.hostWindow
                           ? root.hostWindow.topRightInset : 0
            visible: root.hasPaneHeader
            dragEnabled: root.tileZone === "center"

            onPressed: root.activateThis()
            onDragStarted: (pos, pressPos) => root.dragStarted(pos, pressPos)
            onDragMoved: pos => root.dragMoved(pos)
            onDragReleased: pos => root.dragReleased(pos)
            onDragCanceled: root.dragCanceled()

            leading: Loader {
                anchors.fill: parent
                active: root.visible && (root.tileKind === "terminal" || root.tileKind === "editor")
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

    CrispSurface {
        anchors.fill: parent
        anchors.margins: Theme.spaceSm + Theme.thumbInset
        z: root.layerSeam + 1
        visible: opacity > 0
        opacity: root.lifted ? 1 : 0
        devicePixelRatio: root.renderDpr
        radius: Theme.radiusMd
        fillEnabled: root.liftHovered
        fillTopColor: Theme.dragOriginFill
        fillMiddleColor: fillTopColor
        fillBottomColor: fillTopColor
        strokeEnabled: true
        strokeWidthPx: Math.max(1, Math.round(root.renderDpr))
        strokeColor: root.liftHovered ? Theme.dropTargetStroke : Theme.dragPlaceholderStroke
        shadowEnabled: false
        Behavior on opacity {
            enabled: root.liftAnimated
            NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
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
            branchMenuOpen: Boolean(branchPopupLoader.item && branchPopupLoader.item.opened)
            sessionId: root.sessionId
            remoteMonitor: root.remoteMonitor
            onBranchClicked: anchor => {
                root.activateThis()
                if (!branchPopupLoader.item || !branchPopupLoader.item.opened)
                    terminalHeaderRow.dismissResources()
                root._branchPopupLoaded = true
                if (branchPopupLoader.item)
                    branchPopupLoader.item.openBelow(anchor)
            }
            onResourceDetailOpening: {
                if (branchPopupLoader.item)
                    branchPopupLoader.item.close()
            }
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
            activeIsDiff: root.editorDocuments ? root.editorDocuments.activeIsDiff : false
            activeDiffCanOpenFile: Boolean(root.editorDocuments && root.editorDocuments.activeIsDiff
                                           && root.editorDocuments.activeDiffScope === "changes"
                                           && root.editorDocuments.activeDiffStatus !== "deleted")
            diffMode: root.diffMode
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
            onDiffModePicked: mode => {
                root.activateThis()
                root.diffMode = mode
            }
            onOpenDiffFileRequested: {
                root.activateThis()
                if (root.editorDocuments && root.editorDocuments.activeIsDiff)
                    root.openDiffSourceFile(root.editorDocuments.activeDiffFilePath, 1, 1)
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
            diffMode: root.diffMode
            backgroundEnabled: true
            resizeDeferred: root.effectiveResizeDeferred
            onFileLinkActivated: function(target) {
                WorkspaceController.openFileUrl(root.projectPath, target)
            }
            onOpenFileRequested: (path, line, column) => {
                root.openDiffSourceFile(path, line, column)
            }
            Connections {
                target: root
                function onEditorFindRequested(): void {
                    editorPreviewPane.openFind()
                }
            }
        }
    }

    Loader {
        id: branchPopupLoader
        active: root.visible && root.tileKind === "terminal" && root._branchPopupLoaded
        sourceComponent: Component {
            BranchPopup {
                repository: root.projectGit
                parent: root.hostWindow ? root.hostWindow.contentItem : root
            }
        }
    }
    Loader {
        id: closeDialogLoader
        active: root.visible && root.tileKind === "terminal" && root._closeDialogLoaded
        sourceComponent: Component {
            TerminalCloseDialog {}
        }
    }
}
