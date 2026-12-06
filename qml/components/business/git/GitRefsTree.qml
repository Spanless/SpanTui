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

    property string query: ""
    readonly property bool filtering: refsModel.filtering
    property bool localExpanded: true
    property bool otherWorktreeExpanded: true
    property bool remoteExpanded: true
    property bool tagExpanded: true

    signal dismissRequested()

    GitRefsListModel {
        id: refsModel
        active: root.visible
        repository: root.gitRepository
        query: root.query
        localExpanded: root.localExpanded
        otherWorktreeExpanded: root.otherWorktreeExpanded
        remoteExpanded: root.remoteExpanded
        tagExpanded: root.tagExpanded
    }

    readonly property bool hasRows: refsModel.hasRows
    readonly property real contentTotalHeight: refsModel.sectionRowCount * Theme.sizeSm
        + refsModel.sectionGapCount * Theme.spaceSm + refsModel.itemRowCount * Theme.sizeMd

    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property bool refreshing: gitRepository ? gitRepository.refsRefreshing : false
    property bool refreshShown: refreshing
    property real _savedScrollY: -1

    implicitHeight: refsLayout.implicitHeight

    onRefreshingChanged: {
        if (refreshing) {
            refreshShown = true
            refreshHold.restart()
        } else if (!refreshHold.running) {
            refreshShown = false
        }
    }

    onVisibleChanged: {
        if (!visible)
            tipRow = null
    }

    Connections {
        target: refsModel
        function onModelAboutToBeReset(): void {
            root.tipRow = null
            root._savedScrollY = refsModel.shouldPreserveScroll() ? refsView.contentY : -1
        }
        function onModelReset(): void {
            if (root._savedScrollY > 0) {
                const maxY = Math.max(0, root.contentTotalHeight + Theme.scrollPad * 2 - refsView.height)
                refsView.contentY = Math.min(root._savedScrollY, maxY)
            }
            root._savedScrollY = -1
        }
    }

    Timer {
        id: refreshHold
        interval: Theme.durSlow
        onTriggered: {
            if (!root.refreshing)
                root.refreshShown = false
        }
    }

    function ensureFresh(): void {
        refsModel.ensureFresh()
    }

    function toggleRemoteGroup(group: string): void {
        refsModel.toggleRemoteGroup(group)
    }

    function clearFilterAndFocus(): void {
        if (query.length > 0)
            query = ""
        if (refFilter.text.length > 0)
            refFilter.text = ""
        refFilter.field.forceActiveFocus()
    }

    function worktreeBranchLabel(bare: bool, detached: bool, branch: string, head: string): string {
        if (bare)
            return qsTr("bare")
        if (detached || branch.length === 0)
            return head.length > 0 ? qsTr("detached %1").arg(head) : qsTr("detached")
        return branch
    }

    property Item tipRow: null
    property string tipText: ""
    function hoverTip(row: Item, hovered: bool, text: string): void {
        if (hovered && text.length > 0) {
            tipRow = row
            tipText = text
        } else if (tipRow === row) {
            tipRow = null
        }
    }

    function trackingTip(upstream: string, hasUpstream: bool, upstreamGone: bool,
                         ahead: int, behind: int): string {
        if (!hasUpstream)
            return qsTr("No upstream branch: never pushed, or not set to track one.")
        if (upstreamGone)
            return qsTr("Upstream %1 is gone: deleted on the remote and pruned here.").arg(upstream)
        const counts = ahead > 0 || behind > 0
            ? qsTr("Tracks %1: ↑%2 not pushed, ↓%3 not pulled.").arg(upstream).arg(ahead).arg(behind)
            : qsTr("Up to date with %1.").arg(upstream)
        return counts + "\n" + qsTr("As of the last fetch; this popup never fetches.")
    }

    function worktreeTip(displayPath: string, main: bool, locked: bool, lockReason: string,
                         prunable: bool, dirty: bool): string {
        const lines = [displayPath]
        if (main)
            lines.push(qsTr("Main worktree"))
        if (locked)
            lines.push(lockReason.length > 0 ? qsTr("Locked: %1").arg(lockReason) : qsTr("Locked"))
        if (prunable)
            lines.push(qsTr("Its folder is missing."))
        if (dirty)
            lines.push(qsTr("Uncommitted changes to tracked files."))
        return lines.join("\n")
    }

    function localTip(upstream: string, hasUpstream: bool, upstreamGone: bool,
                      ahead: int, behind: int, hasWorktree: bool, displayPath: string,
                      main: bool, locked: bool, lockReason: string,
                      prunable: bool, dirty: bool): string {
        const lines = [trackingTip(upstream, hasUpstream, upstreamGone, ahead, behind)]
        if (hasWorktree)
            lines.push(worktreeTip(displayPath, main, locked, lockReason, prunable, dirty))
        return lines.join("\n")
    }

    function copyText(text: string): void {
        if (text.length === 0)
            return
        Clipboard.copyText(text)
        dismissRequested()
    }

    function openWorktree(path: string, canOpen: bool, newTerminal: bool): void {
        if (!canOpen || path.length === 0)
            return
        if (WorkspaceController.openProjectFolder(path, newTerminal).length > 0)
            dismissRequested()
    }

    function revealPath(path: string): void {
        Qt.openUrlExternally(path.startsWith("file:") ? path
                                                      : "file:///" + path.replace(/\\/g, "/"))
        dismissRequested()
    }

    function worktreeActions(path: string, displayPath: string, current: bool,
                             prunable: bool, canOpen: bool): var {
        return [
            { text: qsTr("Open as project"), icon: "folder-open",
              enabled: canOpen && !current,
              action: function() { root.openWorktree(path, canOpen, false) } },
            { text: qsTr("Open in new terminal"), icon: "terminal",
              enabled: canOpen,
              action: function() { root.openWorktree(path, canOpen, true) } },
            { text: qsTr("Open in File Explorer"), icon: "external-link",
              enabled: !prunable,
              action: function() { root.revealPath(path) } },
            { text: qsTr("Copy path"), icon: "copy",
              action: function() { root.copyText(displayPath) } }
        ]
    }

    function commitAction(hash: string): var {
        return { text: qsTr("Copy commit hash"), icon: "git-commit", enabled: hash.length > 0,
                 action: function() { root.copyText(hash) } }
    }

    function openLocalMenu(source: Item, x: real, y: real, name: string, objectId: string,
                           hasWorktree: bool, wtPath: string, wtDisplayPath: string,
                           wtCurrent: bool, wtPrunable: bool, canOpen: bool): void {
        const actions = []
        if (hasWorktree) {
            const wtActions = worktreeActions(wtPath, wtDisplayPath, wtCurrent, wtPrunable, canOpen)
            for (let i = 0; i < wtActions.length; ++i)
                actions.push(wtActions[i])
            actions.push({ separator: true })
        }
        actions.push({ text: qsTr("Copy branch name"), icon: "copy",
                       action: function() { root.copyText(name) } })
        actions.push(commitAction(objectId))
        contextMenu.openAt(source, x, y, actions)
    }

    function openOtherWorktreeMenu(source: Item, x: real, y: real, objectId: string,
                                   wtPath: string, wtDisplayPath: string, wtCurrent: bool,
                                   wtPrunable: bool, canOpen: bool): void {
        const actions = worktreeActions(wtPath, wtDisplayPath, wtCurrent, wtPrunable, canOpen)
        actions.push({ separator: true })
        actions.push(commitAction(objectId))
        contextMenu.openAt(source, x, y, actions)
    }

    function openRemoteMenu(source: Item, x: real, y: real, name: string, objectId: string): void {
        contextMenu.openAt(source, x, y, [
            { text: qsTr("Copy branch name"), icon: "copy",
              action: function() { root.copyText(name) } },
            commitAction(objectId)
        ])
    }

    function openTagMenu(source: Item, x: real, y: real, name: string, objectId: string): void {
        contextMenu.openAt(source, x, y, [
            { text: qsTr("Copy tag name"), icon: "copy",
              action: function() { root.copyText(name) } },
            commitAction(objectId)
        ])
    }

    function localClicked(row: Item, mouse: var, name: string, objectId: string,
                          hasWorktree: bool, wtPath: string, wtDisplayPath: string,
                          wtCurrent: bool, wtPrunable: bool, canOpen: bool): void {
        if (mouse.button === Qt.LeftButton && hasWorktree && !wtCurrent && canOpen)
            openWorktree(wtPath, canOpen, false)
        else
            openLocalMenu(row, mouse.x, mouse.y, name, objectId,
                          hasWorktree, wtPath, wtDisplayPath, wtCurrent, wtPrunable, canOpen)
    }

    function otherWorktreeClicked(row: Item, mouse: var, objectId: string,
                                  wtPath: string, wtDisplayPath: string, wtCurrent: bool,
                                  wtPrunable: bool, canOpen: bool): void {
        if (mouse.button === Qt.LeftButton && !wtCurrent && canOpen)
            openWorktree(wtPath, canOpen, false)
        else
            openOtherWorktreeMenu(row, mouse.x, mouse.y, objectId,
                                  wtPath, wtDisplayPath, wtCurrent, wtPrunable, canOpen)
    }

    AppContextMenu { id: contextMenu }

    Tip {
        parent: root.tipRow ? root.tipRow : root
        visible: root.tipRow !== null && !contextMenu.visible
        text: root.tipText
        wrap: true
        maxTextWidth: Theme.dialogSm
        x: -width - Theme.spaceMd
        y: 0
    }

    component DirtyDot: Rectangle {
        Layout.alignment: Qt.AlignVCenter
        implicitWidth: Theme.spaceSm
        implicitHeight: Theme.spaceSm
        radius: width / 2
        color: Theme.gitModified
    }

    component WorktreeMark: RowLayout {
        id: mark
        property bool prunable: false
        property bool current: false
        property bool dirty: false
        spacing: Theme.spaceSm
        Icon {
            Layout.alignment: Qt.AlignVCenter
            name: "folder"
            size: Theme.iconSm
            color: mark.prunable ? Theme.danger
                 : mark.current ? Theme.accent : Theme.muted
        }
        DirtyDot {
            visible: mark.dirty
        }
    }

    ColumnLayout {
        id: refsLayout
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            spacing: 0

            FilterBar {
                id: refFilter
                Layout.fillWidth: true
                placeholderText: qsTr("Filter")
                text: root.query
                onEdited: text => root.query = text
            }

            Item {
                Layout.alignment: Qt.AlignVCenter
                Layout.rightMargin: Theme.spaceSm
                implicitWidth: refreshButton.implicitWidth
                implicitHeight: refreshButton.implicitHeight

                ChromeButton {
                    id: refreshButton
                    kind: "ghost"
                    iconName: "refresh"
                    tip: qsTr("Refresh branches, tags and worktrees")
                    visible: !root.refreshShown
                    enabled: root.gitRepository !== null
                    onClicked: if (root.gitRepository) root.gitRepository.refreshRefs()
                }

                LoadingSpinner {
                    anchors.centerIn: parent
                    active: root.refreshShown
                    visible: root.refreshShown
                }
            }
        }

        EmptyState {
            Layout.fillWidth: true
            active: !root.hasRows
            icon: root.filtering ? "search" : "git-branch"
            title: root.filtering ? qsTr("No matches") : qsTr("No branches yet")
            subtitle: root.filtering ? qsTr("Try another name, or clear the filter.")
                                     : qsTr("They appear after the first commit.")
        }

        DesktopListView {
            id: refsView
            visible: root.hasRows
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: Math.max(Theme.sizeMd * 3,
                                             root.contentTotalHeight + Theme.scrollPad * 2)
            Layout.bottomMargin: Theme.spaceSm
            topMargin: Theme.scrollPad
            bottomMargin: Theme.scrollPad
            clip: true
            reuseItems: true
            scrollBarEndInset: Theme.radiusLg
            model: refsModel

            delegate: Item {
                id: refDelegate
                required property string rowKind
                required property string sectionId
                required property bool topGap
                required property bool expanded
                required property string name
                required property string leafName
                required property string groupName
                required property string objectId
                required property bool current
                required property string upstream
                required property bool hasUpstream
                required property bool upstreamGone
                required property int ahead
                required property int behind
                required property bool hasWorktree
                required property string worktreePath
                required property string worktreeDisplayPath
                required property string worktreeBranch
                required property string worktreeHead
                required property bool worktreeDetached
                required property bool worktreeBare
                required property bool worktreeMain
                required property bool worktreeCurrent
                required property bool worktreeLocked
                required property string worktreeLockReason
                required property bool worktreePrunable
                required property bool worktreeDirty
                required property bool canOpenWorktree

                width: refsView.width
                height: rowKind === "section"
                        ? Theme.sizeSm + (topGap ? Theme.spaceSm : 0)
                        : Theme.sizeMd

                ListView.onPooled: {
                    if (root.tipRow && (root.tipRow === refDelegate || root.tipRow === rowLoader.item))
                        root.tipRow = null
                }

                Loader {
                    id: rowLoader
                    anchors.fill: parent
                    anchors.leftMargin: Theme.scrollPad
                    anchors.rightMargin: Theme.scrollPad
                    sourceComponent: {
                        if (refDelegate.rowKind === "section")
                            return sectionRowComponent
                        if (refDelegate.rowKind === "local")
                            return localRowComponent
                        if (refDelegate.rowKind === "worktree")
                            return worktreeRowComponent
                        if (refDelegate.rowKind === "remoteGroup")
                            return remoteGroupRowComponent
                        if (refDelegate.rowKind === "remote")
                            return remoteRowComponent
                        if (refDelegate.rowKind === "tag")
                            return tagRowComponent
                        return null
                    }
                }

                Component {
                    id: sectionRowComponent
                    Item {
                        RefsSectionHeader {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            text: refDelegate.sectionId === "local" ? qsTr("Local")
                                : refDelegate.sectionId === "worktrees" ? qsTr("Other worktrees")
                                : refDelegate.sectionId === "remote" ? qsTr("Remote")
                                : qsTr("Tags")
                            expanded: refDelegate.expanded
                            onToggled: {
                                if (refDelegate.sectionId === "local")
                                    root.localExpanded = !root.localExpanded
                                else if (refDelegate.sectionId === "worktrees")
                                    root.otherWorktreeExpanded = !root.otherWorktreeExpanded
                                else if (refDelegate.sectionId === "remote")
                                    root.remoteExpanded = !root.remoteExpanded
                                else if (refDelegate.sectionId === "tags")
                                    root.tagExpanded = !root.tagExpanded
                            }
                        }
                    }
                }

                Component {
                    id: localRowComponent
                    ListItem {
                        id: localRefRow
                        readonly property bool tracking: refDelegate.hasUpstream && !refDelegate.upstreamGone
                        selected: refDelegate.current
                        onClicked: mouse => root.localClicked(
                            localRefRow, mouse, refDelegate.name, refDelegate.objectId,
                            refDelegate.hasWorktree, refDelegate.worktreePath,
                            refDelegate.worktreeDisplayPath, refDelegate.worktreeCurrent,
                            refDelegate.worktreePrunable, refDelegate.canOpenWorktree)
                        onHoveredChanged: root.hoverTip(
                            localRefRow, hovered && refDelegate.rowKind === "local",
                            refDelegate.rowKind === "local"
                                ? root.localTip(refDelegate.upstream, refDelegate.hasUpstream,
                                                refDelegate.upstreamGone, refDelegate.ahead,
                                                refDelegate.behind, refDelegate.hasWorktree,
                                                refDelegate.worktreeDisplayPath,
                                                refDelegate.worktreeMain, refDelegate.worktreeLocked,
                                                refDelegate.worktreeLockReason,
                                                refDelegate.worktreePrunable,
                                                refDelegate.worktreeDirty)
                                : "")
                        Component.onDestruction: if (root.tipRow === localRefRow) root.tipRow = null

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.treeDepthStep
                            anchors.rightMargin: Theme.spaceMd
                            spacing: Theme.spaceSm
                            z: Theme.zRaised
                            Icon {
                                Layout.alignment: Qt.AlignVCenter
                                name: "git-branch"
                                size: Theme.iconMd
                                color: localRefRow.selected ? Theme.accent : Theme.muted
                            }
                            UiText {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: refDelegate.name
                                size: "md"
                                emphasis: localRefRow.selected
                                elide: Text.ElideRight
                            }
                            MonoText {
                                Layout.alignment: Qt.AlignVCenter
                                visible: localRefRow.tracking && refDelegate.ahead > 0
                                text: refDelegate.ahead > 0 ? "↑" + refDelegate.ahead : ""
                                px: Theme.uiSm
                                color: Theme.gitAdded
                            }
                            MonoText {
                                Layout.alignment: Qt.AlignVCenter
                                visible: localRefRow.tracking && refDelegate.behind > 0
                                text: refDelegate.behind > 0 ? "↓" + refDelegate.behind : ""
                                px: Theme.uiSm
                                color: Theme.gitModified
                            }
                            Icon {
                                Layout.alignment: Qt.AlignVCenter
                                visible: !localRefRow.tracking
                                name: refDelegate.upstreamGone ? "alert" : "arrow-up"
                                size: Theme.iconSm
                                color: refDelegate.upstreamGone ? Theme.warning : Theme.muted
                            }
                            WorktreeMark {
                                visible: refDelegate.hasWorktree
                                prunable: refDelegate.worktreePrunable
                                current: refDelegate.worktreeCurrent
                                dirty: refDelegate.worktreeDirty
                            }
                        }
                    }
                }

                Component {
                    id: worktreeRowComponent
                    ListItem {
                        id: worktreeRow
                        selected: refDelegate.current
                        onClicked: mouse => root.otherWorktreeClicked(
                            worktreeRow, mouse, refDelegate.objectId, refDelegate.worktreePath,
                            refDelegate.worktreeDisplayPath, refDelegate.worktreeCurrent,
                            refDelegate.worktreePrunable, refDelegate.canOpenWorktree)
                        onHoveredChanged: root.hoverTip(
                            worktreeRow, hovered && refDelegate.rowKind === "worktree",
                            refDelegate.rowKind === "worktree"
                                ? root.worktreeTip(refDelegate.worktreeDisplayPath,
                                                   refDelegate.worktreeMain,
                                                   refDelegate.worktreeLocked,
                                                   refDelegate.worktreeLockReason,
                                                   refDelegate.worktreePrunable,
                                                   refDelegate.worktreeDirty)
                                : "")
                        Component.onDestruction: if (root.tipRow === worktreeRow) root.tipRow = null

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.treeDepthStep
                            anchors.rightMargin: Theme.spaceMd
                            spacing: Theme.spaceSm
                            z: Theme.zRaised
                            Icon {
                                Layout.alignment: Qt.AlignVCenter
                                name: "folder"
                                size: Theme.iconMd
                                color: refDelegate.worktreePrunable ? Theme.danger
                                     : refDelegate.current ? Theme.accent : Theme.muted
                            }
                            UiText {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: refDelegate.name
                                size: "md"
                                emphasis: worktreeRow.selected
                                elide: Text.ElideRight
                            }
                            UiText {
                                Layout.maximumWidth: Math.round(worktreeRow.width / 2)
                                text: root.worktreeBranchLabel(
                                    refDelegate.worktreeBare, refDelegate.worktreeDetached,
                                    refDelegate.worktreeBranch, refDelegate.worktreeHead)
                                size: "sm"
                                tone: "muted"
                                elide: Text.ElideRight
                            }
                            DirtyDot {
                                visible: refDelegate.worktreeDirty
                            }
                        }
                    }
                }

                Component {
                    id: remoteGroupRowComponent
                    TreeGroupHeader {
                        text: refDelegate.groupName.length > 0 ? refDelegate.groupName : qsTr("Remote")
                        iconName: "git-remote"
                        depth: 1
                        expanded: refDelegate.expanded
                        onToggled: root.toggleRemoteGroup(refDelegate.groupName)
                    }
                }

                Component {
                    id: remoteRowComponent
                    ListItem {
                        id: remoteItem
                        onClicked: mouse => root.openRemoteMenu(
                            remoteItem, mouse.x, mouse.y, refDelegate.name, refDelegate.objectId)
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.treeDepthStep * 2
                            spacing: Theme.spaceSm
                            z: Theme.zRaised
                            Icon { name: "git-branch"; size: Theme.iconMd; color: Theme.gitModified }
                            UiText {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: refDelegate.leafName
                                size: "md"
                                elide: Text.ElideRight
                            }
                        }
                    }
                }

                Component {
                    id: tagRowComponent
                    ListItem {
                        id: tagRefRow
                        onClicked: mouse => root.openTagMenu(
                            tagRefRow, mouse.x, mouse.y, refDelegate.name, refDelegate.objectId)
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.treeDepthStep
                            spacing: Theme.spaceSm
                            z: Theme.zRaised
                            Icon { name: "tag"; size: Theme.iconMd; color: Theme.gitRenamed }
                            UiText {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: refDelegate.name
                                size: "md"
                                elide: Text.ElideRight
                            }
                        }
                    }
                }
            }
        }
    }
}
