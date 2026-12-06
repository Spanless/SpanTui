pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SpanTui

Item {
    id: root

    required property DocumentManager manager
    required property GitRepository repository
    property string mode: "split"
    property bool diffActive: false

    signal openFileRequested(string path, int line, int column)

    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property real statusBarHeight: PixelGrid.snapSize(Theme.sizeMd, renderDpr)
    readonly property real edgeMargin: PixelGrid.snapSize(Theme.spaceMd + Theme.spaceSm, renderDpr)
    readonly property real itemPadX: PixelGrid.snapSize(Theme.spaceSm + Theme.thumbInset, renderDpr)
    readonly property real pillHeight: PixelGrid.snapSize(Theme.sizeSm, renderDpr)
    readonly property real dividerHeight: PixelGrid.snapSize(12, renderDpr) // style-ok: status bar vertical divider height

    readonly property bool isDiff: Boolean(manager && manager.activeIsDiff)
    readonly property string scope: isDiff ? manager.activeDiffScope : ""
    readonly property string commitHash: isDiff ? manager.activeDiffCommit : ""
    readonly property string filePath: isDiff ? manager.activeDiffFilePath : ""
    readonly property string oldPath: isDiff ? manager.activeDiffOldPath : ""
    readonly property string gitStatus: isDiff ? manager.activeDiffStatus : ""
    readonly property string shortHash: commitHash.length > 7 ? commitHash.substring(0, 7) : commitHash
    readonly property bool renamed: oldPath.length > 0 && oldPath !== filePath
    readonly property string displayPath: renamed ? oldPath + " → " + filePath : filePath
    readonly property bool canOpenSource: scope === "changes" && gitStatus !== "deleted"
                                          && Boolean(repository && repository.projectPath.length > 0)

    property var body: null
    property bool settledEmpty: false
    property string lastTargetKey: ""
    property string lastBodyKey: ""

    readonly property bool repoUnavailable: !repository || !repository.available
    readonly property bool loading: diffActive && isDiff && filePath.length > 0
                                    && body === null && !settledEmpty
    readonly property bool hasError: Boolean(body && body.error && body.error.length > 0)
    readonly property bool tooLarge: Boolean(body && body.tooLarge)
    readonly property bool binary: Boolean(body && body.binary)
    readonly property var lines: body && body.lines ? body.lines : []
    readonly property bool hasRenderableLines: body !== null && !tooLarge && !hasError
                                               && !binary && lines.length > 0
    readonly property bool showEmpty: diffActive && isDiff && !loading && !hasRenderableLines
    readonly property int additions: body ? Number(body.additions || 0) : 0
    readonly property int deletions: body ? Number(body.deletions || 0) : 0
    readonly property string emptyIcon: repoUnavailable || hasError || tooLarge ? "alert"
                                      : binary ? "file" : "diff-unified"
    readonly property string emptyTitle: {
        if (repoUnavailable)
            return qsTr("Git repository unavailable")
        if (tooLarge)
            return qsTr("Diff too large to display")
        if (hasError)
            return body.error
        if (binary)
            return qsTr("Binary file differs")
        return qsTr("No textual changes")
    }

    function focusPreview(): void {
        diffViewport.focusViewport()
    }
    function copySelection(): void {
        diffViewport.copySelection()
    }
    function selectAll(): void {
        diffViewport.selectAll()
    }

    function bodyIdentity(candidate: var): string {
        if (!candidate)
            return ""
        return String(candidate.digest || "")
            + "|" + (candidate.tooLarge ? "1" : "0")
            + "|" + (candidate.binary ? "1" : "0")
            + "|" + String(candidate.totalLines || 0)
            + "|" + (candidate.truncated ? "1" : "0")
            + "|" + String(candidate.error || "")
    }

    function clearBody(settled: bool): void {
        if (body !== null)
            body = null
        lastBodyKey = ""
        settledEmpty = settled
    }

    function applyBody(fresh: var): void {
        const nextKey = bodyIdentity(fresh)
        if (body !== null && nextKey === lastBodyKey) {
            settledEmpty = false
            return
        }
        lastBodyKey = nextKey
        body = fresh
        settledEmpty = false
    }

    function syncBody(): void {
        if (!diffActive || !isDiff || filePath.length === 0) {
            clearBody(false)
            return
        }
        const key = scope + "\n" + commitHash + "\n" + filePath
        if (key !== lastTargetKey) {
            lastTargetKey = key
            lastBodyKey = ""
            diffViewport.viewportItem.contentX = 0
            diffViewport.viewportItem.contentY = 0
        }
        if (!repository || !repository.available) {
            clearBody(true)
            return
        }
        if (scope === "commit") {
            if (commitHash.length === 0) {
                clearBody(true)
                return
            }
            const fresh = repository.commitFileDiff(commitHash, filePath)
            if (fresh) {
                applyBody(fresh)
                return
            }
            clearBody(false)
            repository.requestCommitFileDiff(commitHash, filePath, oldPath)
            return
        }
        const fresh = repository.diffLines("changes", filePath)
        if (fresh) {
            applyBody(fresh)
            return
        }
        if (repository.changesViewLoading) {
            clearBody(false)
            return
        }
        if (!repository.hasWorkingChange(filePath)) {
            clearBody(true)
            return
        }
        clearBody(false)
        repository.requestDiffLines("changes", [filePath])
    }

    onDiffActiveChanged: Qt.callLater(syncBody)
    onIsDiffChanged: Qt.callLater(syncBody)
    onScopeChanged: Qt.callLater(syncBody)
    onCommitHashChanged: Qt.callLater(syncBody)
    onFilePathChanged: Qt.callLater(syncBody)
    onOldPathChanged: Qt.callLater(syncBody)
    onRepositoryChanged: Qt.callLater(syncBody)
    Component.onCompleted: Qt.callLater(syncBody)

    Connections {
        target: root.repository
        ignoreUnknownSignals: true
        function onRepositoryChanged(): void {
            root.syncBody()
        }
        function onBusyChanged(): void {
            if (root.scope === "changes" && root.body === null)
                root.syncBody()
        }
        function onDiffLinesChanged(changedScope: string, paths: var): void {
            if (root.scope === "changes" && changedScope === "changes"
                    && (paths.length === 0 || paths.indexOf(root.filePath) >= 0)) {
                root.syncBody()
            }
        }
        function onCommitFileDiffChanged(hash: string, path: string): void {
            if (root.scope === "commit"
                    && (hash.length === 0 || (hash === root.commitHash && path === root.filePath))) {
                root.syncBody()
            }
        }
    }

    Connections {
        target: root.repository ? root.repository.commitChanges : null
        ignoreUnknownSignals: true
        function onModelReset(): void {
            if (root.scope === "changes")
                Qt.callLater(root.syncBody)
        }
        function onRowsInserted(): void {
            if (root.scope === "changes" && root.body === null)
                Qt.callLater(root.syncBody)
        }
        function onRowsRemoved(): void {
            if (root.scope === "changes")
                Qt.callLater(root.syncBody)
        }
        function onDataChanged(): void {
            if (root.scope === "changes" && root.body === null)
                Qt.callLater(root.syncBody)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        InlineBanner {
            Layout.fillWidth: true
            active: root.hasRenderableLines && Boolean(root.body && root.body.truncated)
            tone: "info"
            text: root.body && root.body.truncated
                  ? qsTr("Showing the first %1 of %2 lines").arg(root.lines.length).arg(root.body.totalLines)
                  : ""
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            CodeViewport {
                id: diffViewport
                objectName: "workspaceDiffPreview"
                anchors.fill: parent
                visible: root.hasRenderableLines
                mode: root.mode
                diffLines: root.hasRenderableLines ? root.lines : []
                openPath: root.filePath
                interactiveLines: root.canOpenSource
                underlayColor: Theme.surfaceBase
                emptyText: ""
                onLineActivated: (path, line, column) => {
                    if (root.canOpenSource)
                        root.openFileRequested(path, line, column)
                }
                onContextMenuRequested: (mx, my) => {
                    diffMenu.openAt(diffViewport, mx, my, [
                        { text: qsTr("Copy"), icon: "copy", enabled: diffViewport.hasSelection,
                          action: function() { diffViewport.copySelection() } },
                        { text: qsTr("Select All"), enabled: diffViewport.visualRowCount > 0,
                          action: function() { diffViewport.selectAll() } }
                    ])
                }
            }

            EmptyState {
                anchors.fill: parent
                active: root.showEmpty
                icon: root.emptyIcon
                title: root.emptyTitle
            }

            PaneLoading {
                anchors.fill: parent
                active: root.loading
                message: qsTr("Loading diff…")
            }
        }

        Item {
            id: statusBar
            Layout.fillWidth: true
            Layout.preferredHeight: root.statusBarHeight

            Rectangle {
                anchors.fill: parent
                color: Theme.surfaceRaised
                z: Theme.zBelow
            }

            PixelLine {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                devicePixelRatio: root.renderDpr
                lineColor: Theme.separator
                opacity: Theme.fadeSm
            }

            UiText {
                anchors.left: parent.left
                anchors.leftMargin: root.edgeMargin
                anchors.right: statusRight.left
                anchors.rightMargin: Theme.spaceMd
                anchors.verticalCenter: parent.verticalCenter
                text: root.displayPath
                size: "sm"
                tone: "muted"
                elide: Text.ElideMiddle
            }

            Row {
                id: statusRight
                anchors.right: parent.right
                anchors.rightMargin: root.edgeMargin
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                spacing: Theme.spaceSm

                DiffStat {
                    id: diffStat
                    visible: root.additions > 0 || root.deletions > 0
                    anchors.verticalCenter: parent.verticalCenter
                    additions: root.additions
                    deletions: root.deletions
                    px: Theme.uiSm
                }

                PixelLine {
                    visible: diffStat.visible
                    vertical: true
                    anchors.verticalCenter: parent.verticalCenter
                    height: root.dividerHeight
                    devicePixelRatio: root.renderDpr
                    lineColor: Theme.border
                    opacity: Theme.fadeMd
                }

                Item {
                    visible: root.scope === "commit" && root.shortHash.length > 0
                    width: hashLabel.implicitWidth + root.itemPadX * 2
                    height: statusBar.height

                    HoverHandler {
                        id: hashHover
                        cursorShape: Qt.PointingHandCursor
                    }
                    TapHandler {
                        onTapped: Clipboard.copyText(root.commitHash)
                    }
                    CrispSurface {
                        anchors.centerIn: parent
                        width: parent.width
                        height: root.pillHeight
                        visible: hashHover.hovered
                        devicePixelRatio: root.renderDpr
                        radius: Theme.radiusXs
                        elevation: "none"
                        strokeEnabled: false
                        fillTopColor: Theme.hover
                        fillMiddleColor: fillTopColor
                        fillBottomColor: fillTopColor
                    }
                    MonoText {
                        id: hashLabel
                        anchors.centerIn: parent
                        text: root.shortHash
                        px: Theme.uiSm
                        color: hashHover.hovered ? Theme.text : Theme.muted
                    }
                    HoverTip {
                        shown: hashHover.hovered
                        text: qsTr("Copy commit hash")
                    }
                }

                UiText {
                    visible: root.scope === "changes"
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Working tree")
                    size: "sm"
                    tone: "muted"
                }
            }
        }
    }

    AppContextMenu { id: diffMenu }
}
