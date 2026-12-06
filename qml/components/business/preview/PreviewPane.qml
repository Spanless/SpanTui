pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SpanTui

Item {
    id: root
    required property DocumentManager documentManager
    required property GitRepository gitRepository
    property bool editingMarkdown: false
    property string diffMode: "split"
    signal documentActivated()
    signal fileLinkActivated(url target)
    signal openFileRequested(string path, int line, int column)

    // Freeze width during splitter drag so TextEdit Markdown reflow does not run per frame.
    property bool resizeDeferred: false
    property bool backgroundEnabled: true

    property real frozenLayoutWidth: 0
    property real frozenLayoutHeight: 0

    readonly property bool layoutFrozen: resizeDeferred
    readonly property real layoutWidth: layoutFrozen && frozenLayoutWidth > 0
                                        ? frozenLayoutWidth : documentBody.width
    readonly property real layoutHeight: layoutFrozen && frozenLayoutHeight > 0
                                         ? frozenLayoutHeight : documentBody.height
    readonly property bool hasDocument: documentManager && documentManager.activeIndex >= 0
    readonly property bool showingDiff: hasDocument && documentManager.activeIsDiff
    readonly property bool showingMarkdownPreview: hasDocument && !showingDiff
                                                   && documentManager.activeMarkdown && !editingMarkdown
    readonly property bool showingCode: hasDocument && !showingMarkdownPreview && !showingDiff

    property bool _codeVisited: false
    property bool _diffVisited: false
    property bool _markdownVisited: false

    function _latchActiveView(): void {
        if (showingCode)
            _codeVisited = true
        if (showingDiff)
            _diffVisited = true
        if (showingMarkdownPreview)
            _markdownVisited = true
    }

    onShowingCodeChanged: if (showingCode) _codeVisited = true
    onShowingDiffChanged: if (showingDiff) _diffVisited = true
    onShowingMarkdownPreviewChanged: if (showingMarkdownPreview) _markdownVisited = true
    Component.onCompleted: _latchActiveView()

    function openFind(): void {
        if (root.showingCode) {
            root._codeVisited = true
            if (editorSurfaceLoader.item && editorSurfaceLoader.visible)
                editorSurfaceLoader.item.activeSearch()
        }
    }

    function saveDocument(): void {
        if (editorSurfaceLoader.item && editorSurfaceLoader.visible)
            editorSurfaceLoader.item.saveDocument()
        else if (root.documentManager && !root.showingDiff)
            root.documentManager.saveActiveDocument()
    }

    function focusEditor(): void {
        root._latchActiveView()
        if (diffSurfaceLoader.visible && diffSurfaceLoader.item)
            diffSurfaceLoader.item.focusPreview()
        else if (editorSurfaceLoader.visible && editorSurfaceLoader.item)
            editorSurfaceLoader.item.focusPreview()
    }

    function freezeLayout(): void {
        if (documentBody.width > 0)
            frozenLayoutWidth = documentBody.width
        if (documentBody.height > 0)
            frozenLayoutHeight = documentBody.height
    }

    function thawLayout(): void {
        if (!resizeDeferred) {
            frozenLayoutWidth = 0
            frozenLayoutHeight = 0
        }
    }

    onResizeDeferredChanged: {
        if (resizeDeferred)
            freezeLayout()
        else
            thawLayout()
    }

    Rectangle {
        anchors.fill: parent
        visible: root.backgroundEnabled
        color: Theme.surfaceBase
        z: Theme.zBelow
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        InlineBanner {
            Layout.fillWidth: true
            active: root.hasDocument && !root.showingDiff && root.documentManager.activeMissing
            text: qsTr("The file is missing on disk.")
        }

        InlineBanner {
            Layout.fillWidth: true
            active: root.hasDocument && !root.showingDiff && root.documentManager.activeConflict
            tone: "warning"
            text: qsTr("This file changed on disk while you have unsaved edits.")
            secondaryActionText: qsTr("Keep edits")
            actionText: qsTr("Reload from disk")
            onSecondaryActionTriggered: root.documentManager.keepLocalChanges(root.documentManager.activeIndex)
            onActionTriggered: root.documentManager.reloadFromDisk(root.documentManager.activeIndex)
        }

        InlineBanner {
            Layout.fillWidth: true
            active: root.hasDocument && !root.showingDiff && markdownPreviewLoader.visible
                    && markdownPreviewLoader.item !== null
                    && markdownPreviewLoader.item.remoteImageCount > 0
                    && !markdownPreviewLoader.item.remoteImagesAllowed
            tone: "info"
            text: qsTr("This document has %n remote image(s). Loading them reveals your IP address to external servers.",
                       "", markdownPreviewLoader.item ? markdownPreviewLoader.item.remoteImageCount : 0)
            actionText: qsTr("Load")
            onActionTriggered: {
                if (markdownPreviewLoader.item)
                    markdownPreviewLoader.item.allowRemoteImages()
            }
        }

        Item {
            id: documentBody
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            visible: root.hasDocument

            Item {
                id: layoutHost
                width: root.layoutWidth
                height: root.layoutHeight
                x: 0
                y: 0

                Loader {
                    id: editorSurfaceLoader
                    anchors.fill: parent
                    active: root._codeVisited
                    visible: root.showingCode
                    sourceComponent: Component {
                        CodePreview {
                            documentIndex: root.documentManager && !root.showingDiff ? root.documentManager.activeIndex : -1
                            manager: root.documentManager
                            repository: root.gitRepository
                            documentActive: root.hasDocument && visible
                        }
                    }
                }

                Loader {
                    id: diffSurfaceLoader
                    anchors.fill: parent
                    active: root._diffVisited
                    visible: root.showingDiff
                    sourceComponent: Component {
                        DiffPreview {
                            manager: root.documentManager
                            repository: root.gitRepository
                            mode: root.diffMode
                            diffActive: root.showingDiff
                            onOpenFileRequested: (path, line, column) => root.openFileRequested(path, line, column)
                        }
                    }
                }

                Loader {
                    id: markdownPreviewLoader
                    anchors.fill: parent
                    active: root._markdownVisited
                    visible: root.showingMarkdownPreview
                    sourceComponent: Component {
                        MarkdownPreview {
                            previewActive: visible
                            markdown: root.showingMarkdownPreview && root.documentManager ? root.documentManager.activeText : ""
                            documentBaseUrl: root.documentManager ? root.documentManager.activeBaseUrl : ""
                            onFileLinkActivated: function(target) { root.fileLinkActivated(target) }
                        }
                    }
                }
            }
        }

        EmptyState {
            Layout.fillWidth: true
            Layout.fillHeight: true
            active: !root.hasDocument
            icon: "files"
            title: qsTr("Nothing to preview")
            subtitle: qsTr("Select a file in the file tree")
        }
    }

    Connections {
        target: root.documentManager
        function onDocumentActivated(): void {
            root.documentActivated()
            root.focusEditor()
        }
    }
}
