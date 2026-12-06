pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SpanTui

Item {
    id: root
    required property GitRepository repository
    readonly property GitRepository gitRepository: repository
    property string scope: "changes"

    property GitItemModel model: null
    property bool loading: false
    property bool allowWorkspaceOpen: true
    property string emptyText: qsTr("No changed files")
    property string mode: "unified"
    property bool grouped: false
    property bool fastScroll: false

    GitCommitDiffRowModel {
        id: diffRows
        active: root.visible
        sourceModel: root.model
        grouped: root.grouped
    }

    readonly property real statWidth: Math.ceil(Math.max(
        diffRows.statSingleChars * statGlyph.advanceWidth,
        diffRows.statPairChars > 0
            ? diffRows.statPairChars * statGlyph.advanceWidth + Theme.spaceSm
            : 0))
    TextMetrics {
        id: statGlyph
        font: Appearance.editorFont(Theme.uiSm, Appearance.fontRevision)
        text: "0"
    }
    TextMetrics { id: countFullMetrics; font: countText.font; text: countText.fullText }
    TextMetrics { id: countNumberMetrics; font: countText.font; text: String(root.fileCount) }

    readonly property int fileCount: diffRows.fileCount
    readonly property bool anyExpanded: diffRows.anyExpanded

    property var pendingBodies: ({})
    signal bodiesChanged(var paths)

    function requestBody(path: string): void {
        if (path.length === 0)
            return
        root.pendingBodies[path] = true
        Qt.callLater(root.flushBodyRequests)
    }

    function flushBodyRequests(): void {
        const paths = Object.keys(root.pendingBodies)
        root.pendingBodies = ({})
        if (paths.length > 0 && root.gitRepository)
            root.gitRepository.requestDiffLines(root.scope, paths)
    }

    onModelChanged: root.pendingBodies = ({})

    Connections {
        target: root.model
        ignoreUnknownSignals: true
        function onModelReset(): void { root.pendingBodies = ({}) }
    }

    Connections {
        target: root.gitRepository
        ignoreUnknownSignals: true
        function onDiffLinesChanged(scope: string, paths: var): void {
            if (scope === root.scope)
                root.bodiesChanged(paths)
        }
    }

    function setAllExpanded(expanded: bool): void {
        diffRows.setAllExpanded(expanded)
    }

    function togglePath(path: string): void {
        diffRows.togglePath(path)
    }

    function toggleDir(dir: string): void {
        diffRows.toggleDir(dir)
    }

    function openFileDiff(path: string, oldPath: string, status: string): void {
        if (path.length === 0 || !root.gitRepository
                || root.gitRepository.projectPath.length === 0)
            return
        const commitHash = root.scope === "commit" ? root.gitRepository.selectedCommit : ""
        if (root.scope === "commit" && commitHash.length === 0)
            return
        WorkspaceController.openDiff(
            root.gitRepository.projectPath,
            root.scope,
            path,
            commitHash,
            oldPath,
            status.length > 0 ? status : "modified")
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        visible: !root.loading || root.fileCount > 0
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.sizeMd

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Theme.spaceMd
                anchors.rightMargin: Theme.spaceMd
                spacing: Theme.spaceSm

                // Slot owns width so swapping short/long count text cannot feed back into layout.
                Item {
                    id: countSlot
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumWidth: Math.ceil(countNumberMetrics.advanceWidth) + 1
                    Layout.preferredWidth: Math.ceil(countFullMetrics.advanceWidth) + 1

                    UiText {
                        id: countText
                        readonly property string fullText: qsTr("%1 files").arg(root.fileCount)
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        text: countSlot.width >= countFullMetrics.advanceWidth
                              ? fullText : String(root.fileCount)
                        size: "md"
                        elide: Text.ElideRight
                    }
                }
                DiffStat {
                    Layout.alignment: Qt.AlignVCenter
                    Layout.minimumWidth: implicitWidth
                    additions: diffRows.totalAdditions
                    deletions: diffRows.totalDeletions
                }
                SegmentedControl {
                    size: "sm"
                    model: [
                        { key: "unified", iconName: "diff-unified", tip: qsTr("Unified diff") },
                        { key: "split", iconName: "diff-split", tip: qsTr("Side-by-side diff") }
                    ]
                    current: root.mode
                    onPicked: key => root.mode = key
                }
                ChromeButton {
                    size: "sm"
                    iconName: "folder"
                    kind: root.grouped ? "selected" : "ghost"
                    tip: root.grouped ? qsTr("Show as list")
                                      : qsTr("Group by directory")
                    enabled: root.fileCount > 0
                    onClicked: root.grouped = !root.grouped
                }
                ChromeButton {
                    size: "sm"
                    iconName: "chevrons-up-down"
                    kind: "ghost"
                    tip: root.anyExpanded ? qsTr("Collapse all diffs")
                                          : qsTr("Expand all diffs")
                    enabled: root.fileCount > 0
                    onClicked: root.setAllExpanded(!root.anyExpanded)
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: root.fileCount > 0

            DesktopListView {
                id: fileList
                anchors.fill: parent
                anchors.rightMargin: -Theme.spaceMd
                model: diffRows
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                reuseItems: true

                property real lastContentY: 0
                onContentYChanged: {
                    if (Math.abs(contentY - lastContentY) > height * 0.5) {
                        root.fastScroll = true
                        settleTimer.restart()
                    } else if (root.fastScroll) {
                        settleTimer.restart()
                    }
                    lastContentY = contentY
                }
                Timer {
                    id: settleTimer
                    interval: Theme.durFast
                    onTriggered: root.fastScroll = false
                }

                delegate: Item {
                    id: section
                    required property bool isHeader
                    required property string dirPath
                    required property string filePath
                    required property string oldPath
                    required property string gitStatus
                    required property int additions
                    required property int deletions
                    required property bool binary
                    required property bool dirOpen
                    required property bool expanded

                    property bool live: false
                    property bool pooled: false
                    readonly property bool wantsBody: expanded && !isHeader && !binary && live && !pooled

                    // Copy lines: the service cache may evict entries at any time.
                    property var body: null
                    readonly property bool bodyShown: wantsBody && body !== null
                        && !body.tooLarge && body.error.length === 0

                    function syncBody(): void {
                        if (!section.wantsBody || !root.gitRepository) {
                            section.body = null
                            return
                        }
                        const fresh = root.gitRepository.diffLines(root.scope, section.filePath)
                        if (fresh)
                            section.body = fresh
                        else
                            root.requestBody(section.filePath)
                    }
                    onWantsBodyChanged: syncBody()
                    onFilePathChanged: {
                        section.body = null
                        section.syncBody()
                    }
                    Component.onCompleted: section.live = !root.fastScroll
                    ListView.onPooled: {
                        section.pooled = true
                        section.live = false
                        section.body = null
                    }
                    ListView.onReused: {
                        section.pooled = false
                        section.live = !root.fastScroll
                    }
                    Connections {
                        target: (!section.live && !section.pooled) ? root : null
                        function onFastScrollChanged(): void {
                            if (!root.fastScroll)
                                section.live = true
                        }
                    }
                    Connections {
                        target: section.wantsBody ? root : null
                        function onBodiesChanged(paths: var): void {
                            if (paths.length === 0 || paths.indexOf(section.filePath) >= 0)
                                section.syncBody()
                        }
                    }

                    width: fileList.width - Theme.spaceMd
                    height: rowLoader.height + (detail.active ? detail.height : 0)

                    Loader {
                        id: rowLoader
                        width: parent.width
                        sourceComponent: section.isHeader ? dirRowComponent : fileRowComponent
                    }

                    Component {
                        id: dirRowComponent
                        DiffDirRow {
                            path: section.dirPath
                            additions: section.additions
                            deletions: section.deletions
                            expanded: section.dirOpen
                            statWidth: root.statWidth
                            onToggleRequested: diffRows.toggleDir(section.dirPath)
                        }
                    }

                    Component {
                        id: fileRowComponent
                        DiffFileRow {
                            indent: root.grouped ? Theme.iconSm + Theme.spaceSm : 0
                            showDirectory: !root.grouped
                            statWidth: root.statWidth
                            path: section.filePath
                            oldPath: section.oldPath
                            gitStatus: section.gitStatus
                            additions: section.additions
                            deletions: section.deletions
                            binary: section.binary
                            expanded: section.expanded
                            onToggleRequested: diffRows.togglePath(section.filePath)
                            onOpenRequested: root.openFileDiff(
                                section.filePath, section.oldPath, section.gitStatus)
                        }
                    }

                    Loader {
                        id: detail
                        anchors.top: rowLoader.bottom
                        x: Theme.spaceSm
                        width: parent.width - Theme.spaceSm * 2
                        active: section.expanded && !section.isHeader && !section.pooled
                        sourceComponent: Column {
                            Item {
                                id: diffLoading
                                width: parent.width
                                height: visible ? Theme.sizeMd : 0
                                visible: !section.binary && section.body === null
                                Row {
                                    anchors.centerIn: parent
                                    spacing: Theme.spaceSm
                                    LoadingSpinner {
                                        anchors.verticalCenter: parent.verticalCenter
                                        active: diffLoading.visible && section.live
                                        size: Theme.iconSm
                                    }
                                    UiText {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: qsTr("Loading diff…")
                                        tone: "muted"
                                        size: "sm"
                                    }
                                }
                            }

                            Loader {
                                width: parent.width
                                active: section.bodyShown
                                sourceComponent: CodeViewport {
                                    id: diffViewport
                                    underlayColor: Theme.surfaceRaised
                                    height: implicitHeight
                                    diffLines: section.body ? section.body.lines : []
                                    mode: root.mode
                                    openPath: section.filePath
                                    interactiveLines: root.allowWorkspaceOpen && Boolean(root.gitRepository && root.gitRepository.projectPath.length > 0)
                                    maxImplicitHeight: Math.min(360, Math.max(140, fileList.height * 0.55)) // style-ok: inline diff height clamp
                                    onLineActivated: (path, line, col) => {
                                        if (root.allowWorkspaceOpen && root.gitRepository && root.gitRepository.projectPath.length > 0) {
                                            WorkspaceController.openFile(root.gitRepository.projectPath, path, line, col)
                                        }
                                    }
                                    onContextMenuRequested: (mx, my) => {
                                        diffContextMenu.openAt(diffViewport, mx, my, [
                                            { text: qsTr("Copy"), icon: "copy", enabled: diffViewport.hasSelection,
                                              action: function() { diffViewport.copySelection() } },
                                            { text: qsTr("Select All"),
                                              action: function() { diffViewport.selectAll() } }
                                        ])
                                    }
                                }
                            }

                            Item {
                                id: bodyNotice
                                readonly property var body: section.wantsBody ? section.body : null
                                width: parent.width
                                height: visible ? Theme.sizeMd : 0
                                visible: body !== null
                                         && (body.truncated || body.tooLarge || body.error.length > 0)
                                UiText {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.leftMargin: Theme.spaceMd
                                    anchors.rightMargin: Theme.spaceMd
                                    anchors.verticalCenter: parent.verticalCenter
                                    horizontalAlignment: Text.AlignHCenter
                                    elide: Text.ElideRight
                                    text: {
                                        const body = bodyNotice.body
                                        if (!body)
                                            return ""
                                        if (body.tooLarge)
                                            return qsTr("Diff too large to display")
                                        if (body.error.length > 0)
                                            return body.error
                                        return qsTr("Showing the first %1 of %2 lines")
                                            .arg(body.lines.length).arg(body.totalLines)
                                    }
                                    tone: "muted"
                                    size: "sm"
                                }
                            }

                            Item {
                                width: parent.width
                                height: visible ? Theme.sizeMd : 0
                                visible: section.binary
                                UiText {
                                    anchors.centerIn: parent
                                    text: qsTr("Binary file differs")
                                    tone: "muted"
                                    size: "sm"
                                }
                            }
                        }
                    }
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: root.fileCount === 0 && !root.loading
            UiText {
                anchors.centerIn: parent
                text: root.emptyText
                tone: "muted"
                size: "md"
            }
        }
    }

    PaneLoading {
        anchors.fill: parent
        active: root.loading && root.fileCount === 0
        message: qsTr("Loading changes…")
    }

    AppContextMenu { id: diffContextMenu }
}
