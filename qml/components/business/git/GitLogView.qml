pragma Translator: "GitHistoryPane"
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SpanTui

Item {
    id: root
    required property GitRepository repository
    readonly property GitRepository gitRepository: repository
    readonly property GitItemModel historyModel: gitRepository ? gitRepository.history : null

    property string query: ""
    readonly property bool filtering: historyProxy.filtering
    property bool activated: false

    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property int rowHeight: PixelGrid.snapSize(Theme.sizeMd, renderDpr)
    readonly property real graphPad: 12
    readonly property real graphMaxWidth: Math.max(graphPad * 2, Math.min(200, width * 0.32))
    readonly property int refLimit: root.width >= 600 ? 2 : root.width >= 400 ? 1 : 0
    readonly property bool showAuthor: root.width >= 660
    readonly property bool showDate: root.width >= 480
    readonly property bool showLongDate: root.width >= 760

    readonly property string selectedHash: gitRepository ? gitRepository.selectedCommit : ""

    onVisibleChanged: {
        if (visible) {
            activated = true
        } else {
            hoverRow = null
            tipRow = null
        }
    }
    Component.onCompleted: {
        if (visible)
            activated = true
    }

    GitHistoryFilterModel {
        id: historyProxy
        sourceHistory: root.activated ? root.historyModel : null
        query: root.query
    }

    property Item hoverRow: null
    property Item tipRow: null
    readonly property var tipCommit: tipRow ? tipRow.item : null

    onHoverRowChanged: {
        if (hoverRow) {
            tipGrace.stop()
            tipRow = hoverRow
        } else if (!commitCard.hovered) {
            tipGrace.restart()
        }
    }

    Timer {
        id: tipGrace
        interval: Theme.durMid
        onTriggered: root.tipRow = null
    }

    function shortDate(value: var): string {
        const date = String(value || "").replace("T", " ")
        return date.length > 16 ? date.substring(0, 16) : date
    }

    function compactDate(value: var): string {
        const date = String(value || "").replace("T", " ")
        return date.length > 10 ? date.substring(0, 10) : date
    }

    function rowRefs(decorations: var, limit: int): var {
        if (limit <= 0)
            return []
        const refs = []
        const locals = {}
        const source = decorations || []
        for (let i = 0; i < source.length; ++i) {
            const ref = source[i]
            if (ref.kind === "local") {
                const chip = { label: ref.label, kind: ref.kind, head: ref.head, remotes: [] }
                locals[ref.label] = chip
                refs.push(chip)
            }
        }
        for (let i = 0; i < source.length; ++i) {
            const ref = source[i]
            if (ref.kind === "local")
                continue
            if (ref.kind === "remote") {
                const slash = ref.label.indexOf("/")
                const remote = slash > 0 ? ref.label.substring(0, slash) : ""
                const branch = slash > 0 ? ref.label.substring(slash + 1) : ref.label
                if (branch === "HEAD")
                    continue
                if (locals[branch] !== undefined) {
                    locals[branch].remotes.push(remote)
                    continue
                }
            }
            refs.push(ref)
        }
        refs.sort((a, b) => (b.head === true) - (a.head === true))
        if (refs.length <= limit)
            return refs
        const shown = refs.slice(0, limit)
        shown.push({ label: "+" + (refs.length - limit), kind: "more", head: false })
        return shown
    }

    function isHeadCommit(item: var): bool {
        if (!item)
            return false
        const refs = item.decorations || []
        for (let i = 0; i < refs.length; ++i) {
            if (refs[i].head === true)
                return true
        }
        return false
    }

    function showCommit(item: var): void {
        if (!item || !item.hash || !gitRepository)
            return
        gitRepository.selectHistoryCommit(item.hash)
    }

    function selectRow(row: int): void {
        if (row < 0 || row >= historyProxy.count)
            return
        showCommit(historyProxy.itemAt(row))
        historyList.positionViewAtIndex(row, ListView.Contain)
    }

    function clearQuery(): void {
        query = ""
        if (filterBar.text.length > 0)
            filterBar.text = ""
    }

    function goToCommit(hash: string): void {
        const sourceRow = historyProxy.sourceRowOfHash(hash)
        if (sourceRow < 0)
            return
        const proxyRow = historyProxy.proxyRowForSourceRow(sourceRow)
        if (proxyRow >= 0) {
            selectRow(proxyRow)
            return
        }
        clearQuery()
        Qt.callLater(function() {
            const nextRow = historyProxy.rowOfHash(hash)
            if (nextRow >= 0)
                root.selectRow(nextRow)
        })
    }

    function stepSelection(delta: int): void {
        const count = historyProxy.count
        if (count === 0 || delta === 0)
            return
        const current = historyProxy.rowOfHash(selectedHash)
        const base = current < 0 ? (delta > 0 ? -1 : count) : current
        selectRow(Math.max(0, Math.min(count - 1, base + delta)))
    }

    function handleListKey(event: KeyEvent): void {
        const pageRows = Math.max(1, Math.floor(historyList.height / Theme.sizeMd) - 1)
        const allRows = historyProxy.count
        if (event.key === Qt.Key_Up) stepSelection(-1)
        else if (event.key === Qt.Key_Down) stepSelection(1)
        else if (event.key === Qt.Key_PageUp) stepSelection(-pageRows)
        else if (event.key === Qt.Key_PageDown) stepSelection(pageRows)
        else if (event.key === Qt.Key_Home) stepSelection(-allRows)
        else if (event.key === Qt.Key_End) stepSelection(allRows)
        else if (event.key === Qt.Key_Escape && filtering) clearQuery()
        else if (Shortcuts.matches("git.copyHash", event.key, event.modifiers)
                 && selectedHash.length > 0)
            Clipboard.copyText(selectedHash)
        else
            return
        event.accepted = true
    }

    function openCommitMenu(source: Item, x: real, y: real, item: var): void {
        if (!item || !item.hash)
            return
        const actions = [
            { text: qsTr("Show commit details"),
              icon: "git-commit",
              action: function() { root.showCommit(item) } }
        ]
        const parents = item.parents || []
        if (parents.length > 0)
            actions.push({ separator: true })
        for (let i = 0; i < parents.length; ++i) {
            const parent = parents[i]
            const shortParent = String(parent).substring(0, 7)
            actions.push({
                text: parents.length > 1
                      ? qsTr("Go to parent %1 (%2)").arg(i + 1).arg(shortParent)
                      : qsTr("Go to parent (%1)").arg(shortParent),
                icon: "arrow-down",
                enabled: historyProxy.sourceRowOfHash(parent) >= 0,
                action: function() { root.goToCommit(parent) }
            })
        }
        actions.push({ separator: true })
        actions.push({ text: qsTr("Copy commit hash"), icon: "copy",
                       action: function() { Clipboard.copyText(item.hash) } })
        actions.push({ text: qsTr("Copy commit subject"), icon: "copy",
                       action: function() { Clipboard.copyText(item.subject) } })
        commitMenu.openAt(source, x, y, actions)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        visible: Boolean(root.gitRepository) && !root.gitRepository.historyViewLoading

        FilterBar {
            id: filterBar
            Layout.fillWidth: true
            placeholderText: qsTr("Filter commits")
            text: root.query
            onEdited: text => root.query = text
            onAccepted: {
                if (historyProxy.count > 0 && historyProxy.rowOfHash(root.selectedHash) < 0)
                    root.selectRow(0)
                historyList.forceActiveFocus()
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            DesktopListView {
                id: historyList
                anchors.fill: parent
                anchors.rightMargin: -Theme.spaceMd
                model: historyProxy
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                reuseItems: true
                keyNavigationEnabled: false
                activeFocusOnTab: true
                // Claim bound chord before macOS menu bar Copy or window shortcuts.
                Keys.onShortcutOverride: event => {
                    event.accepted = root.selectedHash.length > 0
                        && Shortcuts.matches("git.copyHash", event.key, event.modifiers)
                }
                Keys.onPressed: event => root.handleListKey(event)
                onAtYEndChanged: {
                    if (atYEnd && count > 0 && root.gitRepository)
                        root.gitRepository.loadMoreHistory()
                }

                delegate: Item {
                    id: commitRow
                    required property var item
                    required property int index
                    readonly property bool selected: Boolean(item && item.hash === root.selectedHash)
                    width: historyList.width - Theme.spaceMd
                    height: root.rowHeight

                    ListView.onPooled: {
                        if (root.hoverRow === commitRow)
                            root.hoverRow = null
                        if (root.tipRow === commitRow)
                            root.tipRow = null
                    }

                    ListItem {
                        anchors.fill: parent
                        selected: commitRow.selected
                        cursorShape: Qt.PointingHandCursor
                        onClicked: mouse => {
                            historyList.forceActiveFocus()
                            if (mouse.button === Qt.RightButton)
                                root.openCommitMenu(this, mouse.x, mouse.y, commitRow.item)
                            else
                                root.showCommit(commitRow.item)
                        }
                        onHoveredChanged: {
                            if (hovered)
                                root.hoverRow = commitRow
                            else if (root.hoverRow === commitRow)
                                root.hoverRow = null
                        }
                    }

                    RowLayout {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spaceSm + commitGraph.graphWidth + Theme.spaceSm
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.rightMargin: Theme.spaceMd
                        spacing: Theme.spaceMd

                        UiText {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: commitRow.item ? commitRow.item.subject : ""
                            size: "md"
                            emphasis: root.isHeadCommit(commitRow.item)
                            elide: Text.ElideRight
                        }
                        Repeater {
                            model: root.rowRefs(commitRow.item ? commitRow.item.decorations : null, root.refLimit)
                            delegate: GitRefBadge {
                                required property var modelData
                                ref: modelData
                            }
                        }
                        UiText {
                            visible: root.showAuthor
                            Layout.preferredWidth: visible ? 92 : 0
                            Layout.minimumWidth: 0
                            Layout.maximumWidth: visible ? 92 : 0
                            text: commitRow.item ? commitRow.item.author : ""
                            tone: "muted"
                            size: "sm"
                            elide: Text.ElideRight
                        }
                        UiText {
                            visible: root.showDate
                            Layout.preferredWidth: visible ? implicitWidth : 0
                            Layout.minimumWidth: Layout.preferredWidth
                            Layout.maximumWidth: Layout.preferredWidth
                            text: commitRow.item
                                  ? (root.showLongDate
                                     ? root.shortDate(commitRow.item.date)
                                     : root.compactDate(commitRow.item.date))
                                  : ""
                            tone: "muted"
                            size: "sm"
                            elide: Text.ElideNone
                        }
                    }
                }
            }

            GitCommitGraphItem {
                id: commitGraph
                x: Theme.spaceSm
                y: 0
                width: graphWidth
                height: historyList.height
                z: Theme.zRaised
                model: historyProxy
                selectedHash: root.selectedHash
                scrollY: historyList.contentY - historyList.originY
                rowHeight: root.rowHeight
                devicePixelRatio: root.renderDpr
                palette: Theme.gitGraph
                fadeSegment: Theme.fadeMd
                fadeNode: Theme.fadeLg
                graphMaxWidth: root.graphMaxWidth
                hoverActive: graphHover.hovered
                hoverPosition: graphHover.point.position

                HoverHandler {
                    id: graphHover
                }
            }
        }
    }

    EmptyState {
        anchors.fill: parent
        anchors.topMargin: root.filtering ? filterBar.height : 0
        active: Boolean(root.gitRepository)
                && !root.gitRepository.historyViewLoading
                && !root.gitRepository.commitViewLoading
                && (!root.gitRepository.available || (root.activated && historyProxy.count === 0))
        icon: "git-branch"
        title: (root.gitRepository && root.gitRepository.available)
               ? qsTr("No commits found")
               : qsTr("This project is not a Git repository")
        subtitle: (root.gitRepository && root.gitRepository.available)
                  ? qsTr("Choose another reference or clear the filter")
                  : qsTr("Initialize Git outside SpanTui, then refresh")
    }

    PaneLoading {
        anchors.fill: parent
        active: Boolean(root.gitRepository && root.gitRepository.historyViewLoading)
        message: qsTr("Loading history…")
    }

    AppContextMenu { id: commitMenu }

    CommitHoverCard {
        id: commitCard
        row: root.tipRow
        commit: root.tipCommit
        repository: root.gitRepository
        fallbackParent: root
        visible: Boolean(root.tipCommit && root.tipCommit.hash) && !commitMenu.opened
        onHoveredChanged: {
            if (hovered)
                tipGrace.stop()
            else if (!root.hoverRow)
                tipGrace.restart()
        }
        onShowDetailsRequested: commit => {
            root.tipRow = null
            root.showCommit(commit)
        }
    }
}
