pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Shapes
import SpanTui

Item {
    id: root
    property int sessionListRevision: 0
    property int sessionStateRevision: 0
    readonly property Window hostWindow: Window.window
    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property real topBandHeight: hostWindow && hostWindow.topBarHeight > 0
                                          ? hostWindow.topBarHeight : Theme.paneHeaderH

    function openProjectMenu(source: Item, x: real, y: real, projectPath: string, projectName: string): void {
        ProjectRegistry.refreshFolders()
        OpenTargets.refresh()
        const mainProject = ProjectRegistry.parentProject(projectPath)
        const isWorktree = mainProject.length > 0
        if (!ProjectRegistry.isAvailable(projectPath)) {
            contextMenu.openAt(source, x, y, [
                { text: isWorktree ? qsTr("Remove from list") : qsTr("Remove project"),
                  icon: "trash", danger: true,
                  action: function() {
                      confirmDialog.openFor(qsTr("Remove project"),
                          qsTr("The folder of “%1” no longer exists. Remove it from the list and discard its sessions?").arg(projectName),
                          qsTr("Remove"),
                          function() { WorkspaceController.removeProject(projectPath) })
                  } }
            ])
            return
        }

        const profiles = Shells.launchProfiles
        const defaultShell = profiles.find(profile => profile.profileId === Shells.defaultProfileId)
        const items = [
            { text: qsTr("New terminal"), icon: "terminal",
              programIcon: defaultShell ? defaultShell.icon : "",
              action: function() { WorkspaceController.createSession(projectPath) },
              submenu: profiles.length > 1 ? profiles.map(profile => ({
                  text: profile.name, programIcon: profile.icon,
                  action: function() {
                      WorkspaceController.createSession(projectPath, "", "", profile.profileId)
                  } })) : [] }
        ]

        if (!isWorktree && Tools.gitAvailable && ProjectRegistry.isGitRepository(projectPath)) {
            const worktreeItems = [
                { text: qsTr("New worktree..."), icon: "plus",
                  enabled: !WorkspaceController.worktreeBusy,
                  action: function() {
                      if (root.hostWindow && root.hostWindow.openNewWorktree)
                          root.hostWindow.openNewWorktree(projectPath)
                  } }
            ]
            const unlisted = ProjectRegistry.unlistedWorktrees(projectPath)
            if (unlisted.length > 0)
                worktreeItems.push({ separator: true })
            for (const worktree of unlisted) {
                const path = worktree.path
                worktreeItems.push({
                    text: worktree.branch.length > 0 && worktree.branch !== worktree.name
                          ? qsTr("Show %1 (%2)").arg(worktree.name).arg(worktree.branch)
                          : qsTr("Show %1").arg(worktree.name),
                    icon: "git-branch",
                    action: function() { ProjectRegistry.addProject(path) } })
            }
            items.push({ text: qsTr("Worktrees"), icon: "git-branch", submenu: worktreeItems })
        }

        const openItems = [
            { text: qsTr("File Explorer"), icon: "folder-open",
              programIcon: OpenTargets.fileExplorerIcon,
              action: function() { OpenTargets.showInFileExplorer(projectPath) } }
        ].concat(OpenTargets.editors.map(editor => ({
            text: editor.name, icon: "code", programIcon: editor.executable,
            action: function() { OpenTargets.openFolderWith(editor.executable, projectPath) } })))
        items.push({ separator: true },
                   { text: qsTr("Open in"), icon: "external-link", submenu: openItems },
                   { separator: true })

        if (isWorktree) {
            items.push(
                { text: qsTr("Delete worktree..."), icon: "trash", danger: true,
                  enabled: !WorkspaceController.worktreeBusy,
                  action: function() {
                      confirmDialog.openFor(qsTr("Delete worktree"),
                          qsTr("Delete the worktree “%1”? Its folder is removed with git worktree remove; the branch is kept. All its tiles and sessions must be closed first.").arg(projectName),
                          qsTr("Delete"),
                          function() { WorkspaceController.deleteWorktree(projectPath) })
                  } },
                { text: qsTr("Remove from list"), icon: "x",
                  action: function() { WorkspaceController.removeProject(projectPath) } })
        } else {
            items.push(
                { text: qsTr("Remove project"), icon: "trash", danger: true,
                  action: function() {
                      confirmDialog.openFor(qsTr("Remove project"),
                          qsTr("Remove “%1” and the worktrees listed under it from the list? No files are deleted. All their tiles and sessions must be closed first.").arg(projectName),
                          qsTr("Remove"),
                          function() { WorkspaceController.removeProject(projectPath) })
                  } })
        }
        contextMenu.openAt(source, x, y, items)
    }

    function openSessionMenu(source: Item, x: real, y: real, sessionIndex: int, sessionId: string, sessionName: string): void {
        contextMenu.openAt(source, x, y, [
            { text: qsTr("Rename session"), icon: "pencil",
              action: function() {
                  nameDialog.openFor(qsTr("Rename session"), qsTr("Session name"),
                      qsTr("Rename"),
                      function(name) { SessionModel.renameSession(sessionIndex, name) },
                      sessionName)
              } },
            { separator: true },
            { text: qsTr("Delete session"), icon: "trash", danger: true,
              action: function() {
                  confirmDialog.openFor(qsTr("Delete session"),
                      qsTr("End “%1” and its child processes?").arg(sessionName),
                      qsTr("Delete"),
                      function() { WorkspaceController.removeSession(sessionId) })
              } }
        ])
    }

    function openHostMenu(source: Item, x: real, y: real, hostId: string, hostName: string): void {
        contextMenu.openAt(source, x, y, [
            { text: qsTr("New terminal"), icon: "terminal",
              action: function() { WorkspaceController.createRemoteSession(hostId) } },
            { text: qsTr("Edit host..."), icon: "pencil",
              action: function() { hostDialog.openFor(hostId) } },
            { separator: true },
            { text: qsTr("Remove host"), icon: "trash", danger: true,
              action: function() {
                  confirmDialog.openFor(qsTr("Remove host"),
                      qsTr("Remove “%1”, its saved credentials and its sessions?").arg(hostName),
                      qsTr("Remove"),
                      function() { WorkspaceController.removeRemoteHost(hostId) })
              } }
        ])
    }

    component SectionHeader: Item {
        id: header
        property string title: ""
        property string actionIcon: ""
        property string actionTip: ""
        property bool showAction: true
        signal actionClicked()
        Layout.fillWidth: true
        Layout.preferredHeight: Theme.sizeMd

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.spaceMd
            anchors.rightMargin: Theme.spaceMd
            spacing: Theme.spaceSm

            UiText {
                Layout.fillWidth: true
                text: header.title
                tone: "muted"
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }
            ChromeButton {
                visible: header.showAction && header.actionIcon.length > 0
                size: "sm"
                kind: "ghost"
                iconName: header.actionIcon
                tip: header.actionTip
                onClicked: header.actionClicked()
            }
        }
    }

    component SessionRow: NavRow {
        id: sessionRow
        required property var modelData
        readonly property int sessionIndex: modelData.index
        readonly property string sessionId: modelData.sessionId
        readonly property string sessionName: modelData.name
        readonly property TerminalSession termSession:
            root.sessionStateRevision >= 0 ? TerminalManager.session(sessionRow.sessionId) : null
        readonly property bool isBusy: termSession !== null && termSession.running && termSession.active
        readonly property color statusColor: {
            if (!termSession || !termSession.running)
                return Theme.muted
            return sessionRow.isBusy ? Theme.success : Theme.text
        }
        icon: "terminal"
        contentColor: statusColor
        shimmer: isBusy
        label: (termSession ? termSession.title : "")
               || sessionRow.sessionName || qsTr("Terminal")
        selected: root.sessionStateRevision >= 0 && SessionModel.activeSessionId === sessionRow.sessionId
        onClicked: mouse => {
            if (mouse.button === Qt.RightButton) {
                root.openSessionMenu(sessionRow.mouseArea, mouse.x, mouse.y,
                    sessionIndex, sessionId, sessionName)
                return
            }
            WorkspaceController.showSession(sessionId)
        }
    }

    component ProjectNode: Column {
        id: node
        property string name: ""
        property string path: ""
        property string branch: ""
        property bool expanded: false
        property bool available: true
        property bool worktree: false
        property int nestedCount: 0
        default property alias nested: nestedColumn.data
        readonly property real childIndent: worktree ? Theme.iconMd + Theme.spaceSm : 0
        readonly property var sessions:
            root.sessionListRevision >= 0 ? SessionModel.sessionsForProject(path) : []
        spacing: Theme.spaceSm

        ListItem {
            id: nodeHeader
            width: parent.width
            expandable: true
            cursorShape: Qt.PointingHandCursor
            onToggled: ProjectRegistry.setExpanded(node.path, !node.expanded)
            onClicked: mouse => {
                if (mouse.button === Qt.RightButton)
                    root.openProjectMenu(nodeHeader.mouseArea, mouse.x, mouse.y, node.path, node.name)
            }
            RowLayout {
                id: projectHeaderRow
                readonly property bool showQuickAdd: (nodeHeader.hovered || quickNewTermButton.hovered)
                                                     && node.available
                anchors.fill: parent
                spacing: Theme.spaceSm
                opacity: node.available ? 1 : Theme.opacityDisabled
                Icon {
                    visible: node.worktree
                    name: "tree-corner"
                    size: Theme.iconMd
                    color: Theme.muted
                }
                FileIcon {
                    Layout.preferredWidth: Theme.iconMd
                    Layout.preferredHeight: Theme.iconMd
                    fileName: node.name
                    isDir: true
                    isRoot: true
                    expanded: node.expanded
                    size: Theme.iconMd
                }
                UiText { Layout.fillWidth: true; text: node.name; elide: Text.ElideRight }
                UiText {
                    visible: node.branch.length > 0 && !projectHeaderRow.showQuickAdd
                    Layout.maximumWidth: nodeHeader.width / 2
                    text: node.branch
                    tone: "muted"
                    size: "sm"
                    elide: Text.ElideMiddle
                }
                ChromeButton {
                    id: quickNewTermButton
                    visible: projectHeaderRow.showQuickAdd
                    size: "sm"
                    kind: "ghost"
                    iconName: "plus"
                    tip: qsTr("New terminal")
                    onClicked: WorkspaceController.createSession(node.path)
                }
            }
            HoverTip {
                shown: nodeHeader.hovered && !node.available
                text: qsTr("Folder not found: %1 — right-click to remove it from the list").arg(node.path)
            }
        }

        TreeExpandHost {
            width: parent.width
            expanded: node.expanded
            hasContent: node.sessions.length > 0 || node.nestedCount > 0
            spacing: Theme.spaceSm
            Column {
                id: nestedColumn
                width: parent.width
                spacing: Theme.spaceSm
                visible: node.nestedCount > 0
            }
            Repeater {
                model: node.sessions
                delegate: SessionRow {
                    x: node.childIndent
                    width: node.width - x
                }
            }
        }
    }

    AppContextMenu { id: contextMenu }
    NameDialog { id: nameDialog }
    ConfirmDialog { id: confirmDialog }
    RemoteHostDialog { id: hostDialog }

    Connections {
        target: SessionModel
        function onSessionsChanged(): void { root.sessionListRevision += 1 }
        function onActiveSessionIdChanged(): void { root.sessionStateRevision += 1 }
    }
    Connections {
        target: TerminalManager
        function onSessionStatesChanged(): void { root.sessionStateRevision += 1 }
    }

    Item {
        id: sidebarHeader
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: root.topBandHeight

        UiText {
            visible: !WindowChrome.systemCaptionButtons
            anchors.left: parent.left
            anchors.leftMargin: Theme.spaceMd
            anchors.verticalCenter: parent.verticalCenter
            text: Qt.application.displayName || qsTr("SpanTui")
            tone: "muted"
            emphasis: true
        }
    }

    PixelLine {
        id: sidebarHeaderLine
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: sidebarHeader.bottom
        devicePixelRatio: root.renderDpr
        lineColor: Theme.border
    }

    ColumnLayout {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: sidebarHeaderLine.bottom
        anchors.bottom: parent.bottom
        anchors.margins: Theme.spaceMd
        spacing: Theme.spaceSm

        SectionHeader {
            title: qsTr("Local")
            actionIcon: "folder-plus"
            actionTip: qsTr("Add project folder...")
            onActionClicked: {
                if (root.hostWindow && root.hostWindow.projectFolderDialog)
                    root.hostWindow.projectFolderDialog.open()
            }
        }

        Item {
            readonly property real contentHeight: ProjectRegistry.needsInitialProject
                ? noProjects.implicitHeight : projectList.contentHeight
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: contentHeight
            Layout.maximumHeight: contentHeight

            EmptyState {
                id: noProjects
                anchors.fill: parent
                anchors.rightMargin: Theme.spaceMd
                active: ProjectRegistry.needsInitialProject
                icon: "folder-plus"
                title: qsTr("No projects yet")
                subtitle: qsTr("Add a project folder from the Local header")
            }

            TreeListView {
                id: projectList
                anchors.fill: parent
                anchors.rightMargin: -Theme.spaceMd
                spacing: Theme.spaceSm
                model: ProjectRegistry
                visible: !ProjectRegistry.needsInitialProject

                delegate: Item {
                    id: projectItem
                    required property int index
                    required property string name
                    required property string path
                    required property bool expanded
                    required property bool available
                    required property string branch
                    required property var worktrees
                    width: projectList.width - Theme.spaceMd
                    height: projectNode.implicitHeight

                    ProjectNode {
                        id: projectNode
                        width: parent.width
                        name: projectItem.name
                        path: projectItem.path
                        expanded: projectItem.expanded
                        available: projectItem.available
                        branch: projectItem.branch
                        nestedCount: projectItem.worktrees.length

                        Repeater {
                            model: projectItem.worktrees
                            delegate: ProjectNode {
                                required property var modelData
                                width: projectNode.width
                                worktree: true
                                name: modelData.name
                                path: modelData.path
                                branch: modelData.branch
                                expanded: modelData.expanded
                                available: modelData.available
                            }
                        }
                    }
                }
            }
        }

        PixelLine {
            visible: Tools.sshAvailable
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
            Layout.topMargin: Theme.spaceSm
            Layout.bottomMargin: Theme.spaceSm
            devicePixelRatio: root.renderDpr
            lineColor: Theme.separator
            opacity: Theme.fadeSm
        }

        SectionHeader {
            visible: Tools.sshAvailable
            title: qsTr("Remote")
            showAction: RemoteHosts.count > 0
            actionIcon: "plus"
            actionTip: qsTr("Add SSH host...")
            onActionClicked: hostDialog.openFor("")
        }

        Item {
            visible: Tools.sshAvailable
            Layout.fillWidth: true
            Layout.preferredHeight: RemoteHosts.count === 0
                ? addHostRow.height
                : Math.min(hostList.contentHeight, root.height * 0.4) // style-ok: rail share, not a visual value

            ListItem {
                id: addHostRow
                visible: RemoteHosts.count === 0
                width: parent.width
                cursorShape: Qt.PointingHandCursor
                property real hoverMix: hovered ? 1 : 0
                Behavior on hoverMix { NumberAnimation { duration: Theme.durHover } }
                readonly property color contentInk: Theme.mix(Theme.muted, Theme.text, hoverMix)
                onClicked: mouse => {
                    if (mouse.button === Qt.LeftButton)
                        hostDialog.openFor("")
                }
                RowLayout {
                    anchors.fill: parent
                    spacing: Theme.spaceSm
                    Icon {
                        name: "plus"
                        size: Theme.iconSm
                        color: addHostRow.contentInk
                        hovered: addHostRow.hovered
                        pressed: addHostRow.mouseArea.pressed
                    }
                    UiText {
                        Layout.fillWidth: true
                        text: qsTr("Add an SSH host")
                        color: addHostRow.contentInk
                        elide: Text.ElideRight
                    }
                }
            }

            Shape {
                id: addHostOutline
                visible: addHostRow.visible
                anchors.fill: addHostRow
                anchors.leftMargin: Theme.spaceSm
                anchors.rightMargin: Theme.spaceSm
                anchors.topMargin: addHostRow.hairline
                anchors.bottomMargin: addHostRow.hairline
                antialiasing: true
                preferredRendererType: Shape.CurveRenderer
                vendorExtensionsEnabled: false
                opacity: Theme.fadeMd + (Theme.fadeLg - Theme.fadeMd) * addHostRow.hoverMix

                readonly property real dashStroke: 1
                readonly property real dashLength: 4
                readonly property real dashGap: 3
                readonly property real halfStroke: dashStroke / 2
                readonly property real boxW: Math.max(0, width - dashStroke)
                readonly property real boxH: Math.max(0, height - dashStroke)
                readonly property real boxR: Math.min(Theme.radiusSm, boxW / 2, boxH / 2)

                ShapePath {
                    strokeColor: Theme.mix(Theme.border, Theme.muted, addHostRow.hoverMix)
                    strokeWidth: addHostOutline.dashStroke
                    fillColor: "transparent"
                    strokeStyle: ShapePath.DashLine
                    dashPattern: [addHostOutline.dashLength, addHostOutline.dashGap]
                    PathSvg {
                        path: addHostOutline.boxW > 0 && addHostOutline.boxH > 0
                              ? "M " + (addHostOutline.halfStroke + addHostOutline.boxR) + " " + addHostOutline.halfStroke
                                + " H " + (addHostOutline.halfStroke + addHostOutline.boxW - addHostOutline.boxR)
                                + " A " + addHostOutline.boxR + " " + addHostOutline.boxR + " 0 0 1 "
                                + (addHostOutline.halfStroke + addHostOutline.boxW) + " " + (addHostOutline.halfStroke + addHostOutline.boxR)
                                + " V " + (addHostOutline.halfStroke + addHostOutline.boxH - addHostOutline.boxR)
                                + " A " + addHostOutline.boxR + " " + addHostOutline.boxR + " 0 0 1 "
                                + (addHostOutline.halfStroke + addHostOutline.boxW - addHostOutline.boxR) + " " + (addHostOutline.halfStroke + addHostOutline.boxH)
                                + " H " + (addHostOutline.halfStroke + addHostOutline.boxR)
                                + " A " + addHostOutline.boxR + " " + addHostOutline.boxR + " 0 0 1 "
                                + addHostOutline.halfStroke + " " + (addHostOutline.halfStroke + addHostOutline.boxH - addHostOutline.boxR)
                                + " V " + (addHostOutline.halfStroke + addHostOutline.boxR)
                                + " A " + addHostOutline.boxR + " " + addHostOutline.boxR + " 0 0 1 "
                                + (addHostOutline.halfStroke + addHostOutline.boxR) + " " + addHostOutline.halfStroke + " Z"
                              : ""
                    }
                }
            }

            TreeListView {
                id: hostList
                anchors.fill: parent
                anchors.rightMargin: -Theme.spaceMd
                spacing: Theme.spaceSm
                model: RemoteHosts
                visible: RemoteHosts.count > 0

                delegate: Item {
                    id: hostItem
                    required property string hostId
                    required property string name
                    required property string address
                    required property bool expanded
                    readonly property var sessions:
                        root.sessionListRevision >= 0 ? SessionModel.sessionsForRemoteHost(hostId) : []
                    width: hostList.width - Theme.spaceMd
                    height: hostColumn.implicitHeight

                    Column {
                        id: hostColumn
                        width: parent.width
                        spacing: Theme.spaceSm

                        ListItem {
                            id: hostHeader
                            width: parent.width
                            expandable: true
                            cursorShape: Qt.PointingHandCursor
                            onToggled: RemoteHosts.setExpanded(hostItem.hostId, !hostItem.expanded)
                            onClicked: mouse => {
                                if (mouse.button === Qt.RightButton) {
                                    root.openHostMenu(hostHeader.mouseArea, mouse.x, mouse.y,
                                                      hostItem.hostId, hostItem.name)
                                }
                            }
                            onDoubleClicked: mouse => {
                                if (mouse.button === Qt.LeftButton)
                                    WorkspaceController.createRemoteSession(hostItem.hostId)
                            }
                            RowLayout {
                                anchors.fill: parent
                                spacing: Theme.spaceSm
                                Icon { name: "server"; size: Theme.iconMd; color: Theme.text }
                                UiText {
                                    Layout.fillWidth: true
                                    text: hostItem.name
                                    elide: Text.ElideRight
                                }
                            }
                            HoverTip {
                                shown: hostHeader.hovered
                                text: qsTr("%1 — double-click to open a terminal").arg(hostItem.address)
                            }
                        }

                        TreeExpandHost {
                            width: parent.width
                            expanded: hostItem.expanded
                            hasContent: hostItem.sessions.length > 0
                            spacing: Theme.spaceSm
                            Repeater {
                                model: hostItem.sessions
                                delegate: SessionRow { width: hostItem.width }
                            }
                        }
                    }
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
        }

        ListItem {
            id: taskRow
            visible: TaskProgress.count > 0
            Layout.fillWidth: true
            cursorShape: Qt.PointingHandCursor
            onClicked: {
                if (root.hostWindow && root.hostWindow.openTaskPopup)
                    root.hostWindow.openTaskPopup(taskRow)
            }
            RowLayout {
                anchors.fill: parent
                spacing: Theme.spaceSm
                LoadingSpinner {
                    size: Theme.iconSm
                    active: TaskProgress.primaryOutcome === TaskProgress.Running
                }
                UiText {
                    Layout.fillWidth: true
                    size: "sm"
                    tone: "muted"
                    text: TaskProgress.primaryTitle
                    elide: Text.ElideRight
                }
            }
        }

        PixelLine {
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
            Layout.topMargin: Theme.spaceSm
            devicePixelRatio: root.renderDpr
            lineColor: Theme.separator
            opacity: Theme.fadeSm
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.minimumHeight: Theme.sizeMd
            spacing: Theme.spaceSm

            ListItem {
                id: inboxRow
                cursorShape: Qt.PointingHandCursor
                Layout.fillWidth: false
                Layout.preferredWidth: Math.ceil(inboxContent.implicitWidth) + contentPadX * 2
                onClicked: {
                    if (root.hostWindow && root.hostWindow.openInbox)
                        root.hostWindow.openInbox(inboxRow)
                }

                Row {
                    id: inboxContent
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spaceSm

                    Icon {
                        anchors.verticalCenter: parent.verticalCenter
                        name: "bell"
                        size: inboxRow.contentIcon
                        color: inboxRow.hovered ? Theme.text : Theme.muted
                        Behavior on color { ColorAnimation { duration: Theme.durHover } }
                        hovered: inboxRow.hovered
                        pressed: inboxRow.mouseArea.pressed
                    }
                    UiText {
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Messages")
                        color: Theme.text
                    }
                    Item {
                        readonly property bool show: MessageCenter.unreadCount > 0
                                                     && !MessageCenter.inboxOpen
                        readonly property bool hasError: MessageCenter.unreadErrorCount > 0
                        readonly property string badgeLabel: MessageCenter.unreadCount > 99
                            ? "99+" : String(MessageCenter.unreadCount)
                        readonly property color badgeFill: hasError ? Theme.danger : Theme.accent
                        readonly property color badgeInk: hasError ? Theme.dangerText : Theme.accentText
                        readonly property rect labelInk: badgeMetrics.tightBoundingRect(badgeLabel)
                        readonly property int badgeH: PixelGrid.snapSize(
                            Math.max(13, Math.ceil(labelInk.height) + Theme.spaceSm), root.renderDpr)
                        readonly property int badgePad: PixelGrid.snapSize(
                            badgeLabel.length > 1 ? Theme.spaceSm : 0, root.renderDpr)

                        anchors.verticalCenter: parent.verticalCenter
                        visible: show
                        width: show ? Math.max(badgeH,
                            Math.ceil(labelInk.width) + badgePad * 2) : 0
                        height: badgeH

                        FontMetrics {
                            id: badgeMetrics
                            font: badgeText.font
                        }

                        CrispSurface {
                            anchors.fill: parent
                            devicePixelRatio: root.renderDpr
                            radius: height / 2
                            fillTopColor: parent.badgeFill
                            fillMiddleColor: parent.badgeFill
                            fillBottomColor: parent.badgeFill
                            strokeEnabled: false
                        }
                        RenderText {
                            id: badgeText
                            x: PixelGrid.snap(parent.width / 2
                                - parent.labelInk.x - parent.labelInk.width / 2, root.renderDpr)
                            y: PixelGrid.snap(parent.height / 2 - baselineOffset
                                - parent.labelInk.y - parent.labelInk.height / 2, root.renderDpr)
                            text: parent.badgeLabel
                            color: parent.badgeInk
                            font: Appearance.uiAuxFont(Theme.uiSm, Appearance.fontRevision)
                        }
                    }
                }
            }

            Item {
                Layout.fillWidth: true
            }

            ChromeButton {
                id: updateButton
                size: "md"
                kind: "ghost"
                iconName: AppUpdate.busy ? "" : "update"
                tip: qsTr("Updates")
                onClicked: {
                    if (root.hostWindow && root.hostWindow.requestUpdate)
                        root.hostWindow.requestUpdate()
                }
                LoadingSpinner {
                    anchors.centerIn: parent
                    size: Theme.iconSm
                    active: AppUpdate.busy
                    visible: AppUpdate.busy
                }
                CrispSurface {
                    visible: AppUpdate.updateAvailable && !AppUpdate.busy
                    anchors.top: parent.top
                    anchors.right: parent.right
                    anchors.topMargin: Theme.spaceSm
                    anchors.rightMargin: Theme.spaceSm
                    width: PixelGrid.snapSize(6, root.renderDpr) // style-ok: status dot, as WorkspaceTab
                    height: width
                    devicePixelRatio: root.renderDpr
                    radius: width / 2
                    fillTopColor: Theme.accent
                    fillMiddleColor: fillTopColor
                    fillBottomColor: fillTopColor
                    strokeEnabled: false
                }
            }

            ChromeButton {
                size: "md"
                kind: "ghost"
                iconName: Theme.dark ? "sun" : "moon"
                tip: qsTr("Theme")
                onClicked: Appearance.themeMode = Appearance.effectiveDark ? "light" : "dark"
            }

            ChromeButton {
                size: "md"
                kind: "ghost"
                iconName: "settings"
                tip: qsTr("Settings")
                Layout.rightMargin: Theme.spaceSm
                onClicked: {
                    if (root.hostWindow)
                        root.hostWindow.page = "settings"
                }
            }
        }
    }
}
