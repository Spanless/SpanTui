import QtQuick
import QtQuick.Controls
import SpanTui

Item {
    id: root

    readonly property int searchBarZ: 40
    readonly property int searchBarMaxWidth: 620
    readonly property int searchBarMinWidth: 360

    required property DocumentManager manager
    required property GitRepository repository
    property int documentIndex: manager ? manager.activeIndex : -1
    property bool documentActive: manager && documentIndex === manager.activeIndex
    property bool searchVisible: false
    property bool gotoVisible: false
    property bool baseRequestPending: true
    property bool baseLoaded: false
    property string loadedBaseHeadKey: ""
    property bool loadedBaseIgnored: false
    property int loadedDocumentIndex: -1
    property string loadedFilePath: ""
    property int loadedRevision: -1

    readonly property string filePath: manager ? manager.pathAt(documentIndex) : ""
    readonly property string displayPath: manager && documentIndex >= 0
                                          ? manager.activeRelativePath : ""
    readonly property string encoding: manager && documentIndex >= 0
                                       ? manager.activeEncoding : "UTF-8"
    readonly property string lineEnding: manager && documentIndex >= 0
                                         ? manager.activeLineEnding : "LF"
    readonly property int contentRevision: manager && documentIndex >= 0
                                           ? manager.contentRevisionAt(documentIndex) : 0

    function focusPreview(): void {
        codeViewport.focusViewport()
    }

    function saveDocument(): void {
        if (manager && documentIndex >= 0)
            manager.saveDocument(documentIndex)
    }

    function undo(): void { codeViewport.undo() }
    function redo(): void { codeViewport.redo() }
    function cut(): void { codeViewport.cut() }
    function copySelection(): void { codeViewport.copySelection() }
    function pasteClipboard(): void { codeViewport.pasteClipboard() }
    function selectAll(): void { codeViewport.selectAll() }

    function closeSearchUi(): void {
        searchVisible = false
        gotoVisible = false
        editorController.clearSearch()
        focusPreview()
    }

    function activeSearch(): void {
        const seed = editorController.selectedText().split("\n")[0]
        searchVisible = true
        gotoVisible = false
        searchBar.focusSearch(seed)
        if (seed.length > 0)
            searchBar.emitQuery()
    }

    function openGoto(): void {
        gotoVisible = true
        searchVisible = false
        searchBar.focusGoto()
    }

    function currentHeadKey(): string {
        if (!repository || !repository.available)
            return ""
        const headHash = repository.history && repository.history.count > 0
            ? String(repository.history.itemAt(0).hash || "")
            : ""
        return repository.repositoryRoot + "|" + repository.currentBranch + "|" + headHash
    }

    function requestBase(): void {
        if (baseRequestPending && repository && repository.available
                && filePath.length > 0) {
            baseRequestPending = false
            if (manager && manager.gitStatusAt(documentIndex) === "ignored") {
                loadedBaseIgnored = true
                baseLoaded = false
                editorController.clearBaseContent()
            } else {
                loadedBaseIgnored = false
                loadedBaseHeadKey = currentHeadKey()
                repository.requestBaseContent(filePath)
            }
        }
    }

    function maybeRefreshBase(): void {
        if (!manager || documentIndex < 0 || filePath.length === 0)
            return
        const ignored = manager.gitStatusAt(documentIndex) === "ignored"
        if (ignored) {
            if (!loadedBaseIgnored || baseLoaded) {
                loadedBaseIgnored = true
                baseLoaded = false
                baseRequestPending = false
                editorController.clearBaseContent()
            }
            return
        }
        const headKey = currentHeadKey()
        if (baseLoaded && !loadedBaseIgnored && headKey === loadedBaseHeadKey)
            return
        loadedBaseIgnored = false
        baseRequestPending = true
        Qt.callLater(root.requestBase)
    }

    function syncFromDocument(forceReload: bool): void {
        if (!manager || documentIndex < 0) {
            if (manager)
                manager.unbindEditor(editorController)
            loadedDocumentIndex = -1
            loadedFilePath = ""
            loadedRevision = -1
            baseLoaded = false
            loadedBaseHeadKey = ""
            loadedBaseIgnored = false
            editorController.clearDocument()
            return
        }
        const rev = manager.contentRevisionAt(documentIndex)
        const path = manager.pathAt(documentIndex)
        if (!forceReload && loadedFilePath === path && loadedRevision === rev) {
            loadedDocumentIndex = documentIndex
            return
        }
        loadedDocumentIndex = documentIndex
        loadedFilePath = path
        loadedRevision = rev
        baseLoaded = false
        loadedBaseHeadKey = ""
        loadedBaseIgnored = false
        editorController.clearBaseContent()
        manager.bindEditor(documentIndex, editorController)
        codeViewport.viewportItem.contentX = 0

        baseRequestPending = true
        requestBase()
        Qt.callLater(function() {
            codeViewport.ensureCursorVisible()
        })
    }

    onFilePathChanged: Qt.callLater(function() { syncFromDocument(false) })
    onDocumentIndexChanged: Qt.callLater(function() { syncFromDocument(false) })
    onContentRevisionChanged: Qt.callLater(function() { syncFromDocument(false) })
    onDocumentActiveChanged: {
        if (!documentActive && manager)
            manager.syncBoundEditor(editorController)
    }
    Component.onCompleted: Qt.callLater(function() { syncFromDocument(true) })
    Component.onDestruction: {
        if (root.manager)
            root.manager.unbindEditor(editorController)
    }

    Connections {
        target: root.manager
        function onActiveDocumentChanged(): void {
            Qt.callLater(function() { root.syncFromDocument(false) })
        }
        function onActiveTextChanged(): void {
            Qt.callLater(function() { root.syncFromDocument(false) })
        }
    }
    Connections {
        target: repository
        function onBaseContentReady(path: string, text: string, existsInHead: bool): void {
            if (path === root.filePath && !(root.manager
                    && root.manager.gitStatusAt(root.documentIndex) === "ignored")) {
                root.baseLoaded = true
                editorController.setBaseContent(text, existsInHead)
            }
        }
        function onRepositoryChanged(): void {
            root.maybeRefreshBase()
        }
        function onStatusMapChanged(): void {
            root.maybeRefreshBase()
        }
        function onBusyChanged(): void {
            if (root.baseRequestPending)
                Qt.callLater(root.requestBase)
        }
    }
    Connections {
        target: repository ? repository.history : null
        function onModelReset(): void { root.maybeRefreshBase() }
        function onRowsInserted(): void { root.maybeRefreshBase() }
        function onRowsRemoved(): void { root.maybeRefreshBase() }
        function onDataChanged(): void { root.maybeRefreshBase() }
    }

    EditorController {
        id: editorController
    }

    CodeViewport {
        id: codeViewport
        objectName: "workspaceCodePreview"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: statusBar.top
        mode: "editor"
        controller: editorController
        tabWidth: editorController.tabWidth
        underlayColor: Theme.surfaceBase
        emptyText: qsTr("Empty file")

        onContextMenuRequested: (mx, my) => {
            editorMenu.openAt(codeViewport, mx, my, [
                { text: qsTr("Undo"), icon: "undo", enabled: editorController.canUndo,
                  action: function() { codeViewport.undo() } },
                { text: qsTr("Redo"), enabled: editorController.canRedo,
                  action: function() { codeViewport.redo() } },
                { separator: true },
                { text: qsTr("Cut"), enabled: editorController.lineCount > 0,
                  action: function() { codeViewport.cut() } },
                { text: qsTr("Copy"), icon: "copy", enabled: editorController.lineCount > 0,
                  action: function() { codeViewport.copySelection() } },
                { text: qsTr("Paste"), icon: "paste",
                  action: function() { codeViewport.pasteClipboard() } },
                { text: qsTr("Select All"), enabled: editorController.lineCount > 0,
                  action: function() { codeViewport.selectAll() } },
                { separator: true },
                { text: qsTr("Find…"), icon: "search",
                  action: function() { root.activeSearch() } },
                { text: qsTr("Go to Line…"),
                  action: function() { root.openGoto() } }
            ])
        }

        Keys.onShortcutOverride: event => {
            event.accepted = ["editor.save", "editor.copyLine", "editor.goToLine", "editor.find"]
                .some(id => Shortcuts.matches(id, event.key, event.modifiers))
        }
        Keys.onPressed: event => {
            let handled = false
            if (Shortcuts.matches("editor.save", event.key, event.modifiers)) {
                root.saveDocument(); handled = true
            }
            if (Shortcuts.matches("editor.copyLine", event.key, event.modifiers)) {
                codeViewport.copySelection(); handled = true
            }
            if (Shortcuts.matches("editor.goToLine", event.key, event.modifiers)) {
                root.openGoto(); handled = true
            }
            if (Shortcuts.matches("editor.find", event.key, event.modifiers)) {
                root.activeSearch(); handled = true
            }
            if (handled) {
                event.accepted = true
            }
        }
    }

    PaneLoading {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: statusBar.top
        active: root.manager && root.manager.loadingAt(root.documentIndex)
        message: qsTr("Loading file…")
    }

    EditorSearchBar {
        id: searchBar
        anchors.top: parent.top
        anchors.topMargin: Theme.spaceMd
        anchors.right: parent.right
        anchors.rightMargin: Theme.spaceMd
        width: root.gotoVisible && !root.searchVisible
               ? Math.max(0, Math.min(Theme.fieldMd, root.width - Theme.spaceMd * 2))
               : Math.max(0, Math.min(root.searchBarMaxWidth, root.width - Theme.spaceMd * 2,
                                      Math.max(root.searchBarMinWidth, root.width * 0.46)))
        searchVisible: root.searchVisible
        gotoVisible: root.gotoVisible
        searchValid: editorController.searchValid
        matchCount: editorController.matchCount
        currentIndex: editorController.currentMatchIndex
        lineCount: Math.max(1, editorController.lineCount)
        cursorLine: editorController.cursorLine
        onQueryChanged: (text, caseSensitive, wholeWord, regex) => {
            editorController.setSearch(text, caseSensitive, wholeWord, regex)
        }
        onNextRequested: backwards => editorController.stepSearch(backwards)
        onGoToLineRequested: line => {
            codeViewport.positionAtLine(line)
            root.gotoVisible = false
            root.focusPreview()
        }
        onCloseRequested: root.closeSearchUi()
        z: root.searchBarZ
    }

    EditorStatusBar {
        id: statusBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        displayPath: root.displayPath
        cursorLine: editorController.cursorLine
        cursorColumn: editorController.cursorColumn
        selectionLength: editorController.selectionLength
        tabWidth: editorController.tabWidth
        encoding: root.encoding
        lineEnding: root.lineEnding
        gitAdditions: editorController.gitAddedCount
        gitDeletions: editorController.gitDeletedCount
        onGoToLineRequested: root.openGoto()
        onCycleTabWidthRequested: editorController.tabWidth = editorController.tabWidth === 4 ? 2 : 4
    }

    AppContextMenu { id: editorMenu }
}
