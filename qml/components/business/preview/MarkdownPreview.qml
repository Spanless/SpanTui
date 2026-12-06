import QtQuick
import QtQuick.Controls
import SpanTui

DesktopScrollView {
    id: root
    property string markdown: ""
    property url documentBaseUrl: ""
    // Relative links open in-app only; never hand to shell (would execute scripts/binaries).
    signal fileLinkActivated(url target)
    property bool previewActive: visible
    onPreviewActiveChanged: {
        if (!previewActive) {
            TaskProgress.finish("markdown-render", TaskProgress.Cancelled)
            TaskProgress.finish("markdown-images", TaskProgress.Cancelled)
        }
    }
    readonly property int remoteImageCount: markdownRenderer.remoteImageCount
    readonly property bool remoteImagesAllowed: markdownRenderer.remoteImagesAllowed
    function allowRemoteImages() { markdownRenderer.allowRemoteImages() }
    wheelLineExtent: previewMetrics.lineSpacing
    clip: true
    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
    // Viewport owns width: binding ScrollView.contentWidth back to TextEdit.contentWidth
    // loops because availableWidth depends on scrollbar geometry.
    contentWidth: availableWidth
    readonly property font documentFont: Appearance.uiFont(Appearance.uiFontSize, Appearance.fontRevision)
    FontMetrics {
        id: previewMetrics
        font: root.documentFont
    }

    onDocumentFontChanged: markdownRenderer.setDocumentFont(documentFont)

    readonly property real targetImageWidth: Math.max(1, root.availableWidth - Theme.spaceLg * 2)
    property real appliedImageWidth: targetImageWidth
    onTargetImageWidthChanged: {
        if (appliedImageWidth <= 1 || !root.previewActive) {
            imageWidthDebounce.stop()
            appliedImageWidth = targetImageWidth
            return
        }
        imageWidthDebounce.restart()
    }
    Timer {
        id: imageWidthDebounce
        interval: Theme.durHover
        onTriggered: root.appliedImageWidth = root.targetImageWidth
    }

    MarkdownDocumentRenderer {
        id: markdownRenderer
        source: root.markdown
        active: root.previewActive
        dark: Theme.dark
        maximumImageWidth: root.appliedImageWidth
        property bool remoteImagesRunning: false

        onRenderingStarted: {
            TaskProgress.start("markdown-render", qsTr("Rendering Markdown"))
            TaskProgress.update("markdown-render", -1, qsTr("Preparing preview"))
        }
        onRenderingFinished: TaskProgress.finish("markdown-render", TaskProgress.Succeeded)
        onRenderingCancelled: TaskProgress.finish("markdown-render", TaskProgress.Cancelled)
        onRemoteImageCancelled: {
            remoteImagesRunning = false
            TaskProgress.finish("markdown-images", TaskProgress.Cancelled, qsTr("Document changed"))
        }
        onRemoteImageProgressChanged: {
            const pending = pendingRemoteImageCount
            const total = remoteImageTotal
            const failed = remoteImageFailedCount
            const completed = Math.max(0, total - pending)
            if (total <= 0) {
                if (remoteImagesRunning) {
                    remoteImagesRunning = false
                    TaskProgress.finish("markdown-images", TaskProgress.Succeeded)
                }
                return
            }
            if (pending <= 0) {
                remoteImagesRunning = false
                const detail = failed > 0
                             ? qsTr("%1 of %2, %3 failed").arg(completed).arg(total).arg(failed)
                             : qsTr("%1 of %2").arg(completed).arg(total)
                TaskProgress.finish("markdown-images",
                                    failed > 0 ? TaskProgress.Failed
                                               : TaskProgress.Succeeded,
                                    detail)
                return
            }
            if (!remoteImagesRunning) {
                remoteImagesRunning = true
                TaskProgress.start("markdown-images", qsTr("Loading images"))
            }
            TaskProgress.update("markdown-images",
                                total > 0 ? completed / total : -1,
                                failed > 0
                                    ? qsTr("%1 of %2, %3 failed").arg(completed).arg(total).arg(failed)
                                    : qsTr("%1 of %2").arg(completed).arg(total))
        }
    }

    RenderTextEdit {
        id: body
        width: root.availableWidth
        readOnly: true
        selectByMouse: true
        baseUrl: root.documentBaseUrl
        wrapMode: TextEdit.Wrap
        padding: Theme.spaceLg
        color: Theme.text
        selectionColor: Theme.textSelection
        selectedTextColor: Theme.text
        font: root.documentFont
        Component.onCompleted: {
            markdownRenderer.setDocumentFont(root.documentFont)
            markdownRenderer.attach(textDocument)
        }
        onLinkActivated: function(link) {
            if (link.startsWith("#")) {
                const target = markdownRenderer.anchorPosition(link)
                if (target >= 0) {
                    cursorPosition = target
                    ensureCursorVisible()
                    if (root.contentItem) {
                        const targetY = body.cursorRectangle.y
                        const maxScroll = Math.max(0, root.contentItem.contentHeight - root.contentItem.height)
                        root.contentItem.contentY = Math.max(0, Math.min(targetY - Theme.spaceMd, maxScroll))
                    }
                }
                return
            }
            if (link.startsWith("https://") || link.startsWith("http://")) {
                Qt.openUrlExternally(link)
                return
            }
            if (link.indexOf(":") >= 0 || link.startsWith("//"))
                return
            const base = root.documentBaseUrl
            if (!base || base.toString().length === 0)
                return
            const resolved = base.toString().endsWith("/")
                             ? (base.toString() + link)
                             : (base.toString() + "/" + link)
            if (resolved.startsWith("file:"))
                root.fileLinkActivated(resolved)
        }
    }

    Component.onDestruction: {
        TaskProgress.finish("markdown-render", TaskProgress.Cancelled)
        TaskProgress.finish("markdown-images", TaskProgress.Cancelled)
    }
}
