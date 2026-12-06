pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import SpanTui

ApplicationWindow {
    id: window

    width: 1320  // style-ok: window default geometry
    height: 820  // style-ok: window default geometry
    minimumWidth: 980  // style-ok: window default geometry
    minimumHeight: 640  // style-ok: window default geometry
    flags: Qt.Window | Qt.FramelessWindowHint
    topPadding: 0
    visible: false
    title: Qt.application.displayName || qsTr("SpanTui")
    color: Theme.surfaceBase
    font: Appearance.uiFont(Appearance.uiFontSize, Appearance.fontRevision)

    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property real topBarHeight: titleBar.height
    readonly property real topLeftInset: sideToggles.leftDocked ? 0 : (sideToggles.x + sideToggles.width)
    readonly property real topRightInset: windowControls.visible ? (windowControls.width + Theme.spaceMd) : 0
    readonly property bool interactionAnimationsEnabled:
        window.visible && window.active && !Appearance.reduceMotion
        && !(WindowTransition && WindowTransition.active)
    readonly property bool panelResizeActive:
        WindowTransition ? WindowTransition.active : false

    property alias projectFolderDialog: projectFolderDialog

    property string page: "workspace"
    property string shotRightPage: ""
    onShotRightPageChanged: {
        if (shotRightPage.length > 0) {
            WorkspaceLayout.setSideCollapsed("right", false)
            WorkspaceLayout.setRightPage(shotRightPage)
        }
    }

    function openInbox(item: Item): void {
        messagePopupLoader.active = true
        if (messagePopupLoader.item)
            messagePopupLoader.item.openBelow(item)
    }
    function openTaskPopup(item: Item): void {
        taskPopupLoader.active = true
        if (taskPopupLoader.item)
            taskPopupLoader.item.openBelow(item)
    }
    function openWorktreeDialog(projectPath: string): void {
        worktreeDialogLoader.active = true
        if (worktreeDialogLoader.item)
            worktreeDialogLoader.item.openFor(projectPath)
    }
    function openNewWorktree(projectPath: string): void {
        if (WorkspaceSettings.worktreeRoot.length === 0) {
            worktreeRootDialogLoader.active = true
            if (worktreeRootDialogLoader.item)
                worktreeRootDialogLoader.item.openFor(projectPath)
        } else {
            openWorktreeDialog(projectPath)
        }
    }
    function openUpdateProgress(): void {
        updateProgressDialogLoader.active = true
        if (updateProgressDialogLoader.item)
            updateProgressDialogLoader.item.open()
    }

    function syncAppearanceTheme(): void {
        WindowChrome.setDarkFrame(Appearance.effectiveDark)
    }

    function syncAnimationPolicy(): void {
        Theme.animateColors = window.visible && !Appearance.reduceMotion
                              && !(WindowTransition && WindowTransition.active)
    }

    onVisibleChanged: syncAnimationPolicy()

    function confirmUpdate(): void {
        if (AppUpdate.busy || !AppUpdate.updateAvailable)
            return
        updateConfirmDialogLoader.active = true
        const dialog = updateConfirmDialogLoader.item
        if (!dialog)
            return
        const from = AppUpdate.currentVersion || qsTr("current")
        const to = AppUpdate.availableVersion || qsTr("newer build")
        if (!AppUpdate.canInstall) {
            dialog.openFor(
                qsTr("Download the update?"),
                qsTr("A new version is available.\n\n%1  →  %2\n\n%3")
                    .arg(from).arg(to).arg(AppUpdate.cannotInstallReason),
                qsTr("Open download page"),
                function() { Qt.openUrlExternally(AppUpdate.downloadPageUrl) })
        } else if (AppUpdate.localSourceEnabled) {
            dialog.openFor(
                qsTr("Install local update?"),
                qsTr("A newer local package is available.\n\n%1  →  %2\n\nInstaller:\n%3\n\nSpanTui will copy and verify the installer, then close; the installer shows its progress and restarts SpanTui.")
                    .arg(from).arg(to).arg(AppUpdate.sourceLocation),
                qsTr("Update & restart"),
                function() { AppUpdate.applyAndRestart() })
        } else {
            dialog.openFor(
                qsTr("Install stable release?"),
                qsTr("A new stable release is available on GitHub.\n\n%1  →  %2\n\nRelease:\n%3\n\nSpanTui will download and verify the installer, then close; the installer shows its progress and restarts SpanTui.")
                    .arg(from).arg(to).arg(AppUpdate.sourceLocation),
                qsTr("Update & restart"),
                function() { AppUpdate.applyAndRestart() })
        }
    }

    function requestUpdate(): void {
        if (AppUpdate.applying) {
            window.openUpdateProgress()
            return
        }
        if (!AppUpdate.canCheck) {
            MessageCenter.post("info", qsTr("Choose the local build folder in Settings > Developer first."))
            window.page = "settings"
            return
        }
        if (AppUpdate.updateAvailable) {
            window.confirmUpdate()
            return
        }
        AppUpdate.checkNow(false)
    }

    AppCommands {
        id: appCommands
        window: window
    }
    Loader {
        active: Shortcuts.nativeMenuBar
        sourceComponent: MacMenuBar {
            commands: appCommands
        }
    }
    Loader {
        active: !Shortcuts.nativeMenuBar
        sourceComponent: AppShortcuts {
            commands: appCommands
        }
    }

    QtObject {
        id: projectFolderDialog
        function open(): void {
            projectFolderDialogLoader.active = true
            if (projectFolderDialogLoader.item)
                projectFolderDialogLoader.item.open()
        }
    }
    Loader {
        id: projectFolderDialogLoader
        active: false
        sourceComponent: Component {
            FolderDialog {
                id: folderDialog
                title: qsTr("Choose a project folder")
                onAccepted: ProjectRegistry.addProjectUrl(folderDialog.selectedFolder)
            }
        }
    }

    Connections {
        target: Appearance
        function onReduceMotionChanged(): void { window.syncAnimationPolicy() }
        function onAppearanceChanged(): void { window.syncAppearanceTheme() }
    }

    Connections {
        target: WindowTransition
        function onPhaseChanged(): void { window.syncAnimationPolicy() }
    }

    Component.onCompleted: {
        Theme.animateColors = false
        syncAppearanceTheme()
        syncAnimationPolicy()
        WindowChrome.setTitleBarHeight(titleBar.height)
        WindowChrome.addInteractiveItem(sideToggles)
        if (RemoteHosts.pendingPrompt && RemoteHosts.pendingPrompt.requestId)
            sshPromptDialogLoader.active = true
    }

    Item {
        id: titleBar
        z: Theme.zChrome
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        readonly property rect captionRect: WindowChrome.captionButtonsRect
        readonly property bool hasSystemCaption: captionRect.width > 0
        readonly property bool captionShown: hasSystemCaption && window.visibility !== Window.FullScreen
        height: PixelGrid.snapSize(
            Math.max(Theme.paneHeaderH,
                     hasSystemCaption ? 2 * (captionRect.y + captionRect.height / 2)
                                      : Theme.titlebarH),
            window.renderDpr)

        onHeightChanged: WindowChrome.setTitleBarHeight(height)

        SidebarToggles {
            id: sideToggles
            readonly property real captionEnd: titleBar.captionShown
                ? titleBar.captionRect.x + titleBar.captionRect.width : 0
            readonly property real minX: captionEnd > 0 ? captionEnd + Theme.spaceMd : Theme.spaceMd
            readonly property bool leftDocked: WorkspaceLayout.leftWidth > 0 && !WorkspaceLayout.leftFloating
            x: leftDocked
               ? Math.max(minX, WorkspaceLayout.leftWidth - width - Theme.spaceMd)
               : minX
            anchors.verticalCenter: parent.verticalCenter
            size: titleBar.height >= Theme.sizeMd ? "md" : "sm"
        }

        WindowControls {
            id: windowControls
            visible: !WindowChrome.systemCaptionButtons
            anchors.right: parent.right
            anchors.rightMargin: Theme.spaceMd
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    WorkspaceCanvas {
        id: workspaceCanvas
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        z: Theme.zWorkspace
        interactionAnimationsEnabled: window.interactionAnimationsEnabled
    }

    Loader {
        id: settingsPageLoader
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: titleBar.bottom
        anchors.bottom: parent.bottom
        active: window.page === "settings"
        sourceComponent: settingsPageComponent
        onLoaded: item.open()
    }
    Component {
        id: settingsPageComponent
        Settings {
            onPopupClosed: window.page = "workspace"
        }
    }

    Loader {
        id: messagePopupLoader
        active: false
        sourceComponent: Component {
            MessageCenterPopup {
                alignRight: false
                anchorFlip: true
            }
        }
    }
    Loader {
        id: taskPopupLoader
        active: false
        sourceComponent: Component {
            TaskProgressPopup {
                alignRight: false
                anchorFlip: true
            }
        }
    }
    Loader {
        id: updateConfirmDialogLoader
        active: false
        sourceComponent: Component {
            ConfirmDialog {
                danger: false
                z: Theme.zModal
            }
        }
    }
    Loader {
        id: updateProgressDialogLoader
        active: false
        sourceComponent: Component {
            UpdateProgressDialog {
                z: Theme.zModal
            }
        }
    }
    // Hosted at window scope: a sidebar tile can close while a Git command is in flight.
    Loader {
        id: worktreeRootDialogLoader
        active: false
        sourceComponent: Component {
            WorktreeRootDialog {
                z: Theme.zModal
                onChosen: projectPath => window.openWorktreeDialog(projectPath)
            }
        }
    }
    Loader {
        id: worktreeDialogLoader
        active: false
        sourceComponent: Component {
            WorktreeDialog {
                z: Theme.zModal
            }
        }
    }
    Loader {
        id: worktreeForceDialogLoader
        active: false
        sourceComponent: Component {
            ConfirmDialog {
                z: Theme.zModal
            }
        }
    }
    Loader {
        id: sshPromptDialogLoader
        active: false
        sourceComponent: Component {
            SshPromptDialog {
                z: Theme.zModal
            }
        }
    }
    MessageToastStack {
        z: Theme.zToast
        anchors.right: parent.right
        anchors.top: titleBar.bottom
        anchors.rightMargin: Theme.spaceMd
        anchors.topMargin: Theme.spaceMd
        width: Math.min(implicitWidth, Math.max(0, parent.width - Theme.spaceMd * 2))
    }

    Connections {
        target: AppUpdate
        function onVisibleCheckFinished(available: bool, message: string): void {
            if (available)
                window.confirmUpdate()
            else if (message.length > 0)
                MessageCenter.post("info", message)
        }
        function onApplyStarted(): void { window.openUpdateProgress() }
    }

    Connections {
        target: WorkspaceController
        function onWorktreeDeleteFailed(projectPath: string, error: string): void {
            worktreeForceDialogLoader.active = true
            if (worktreeForceDialogLoader.item) {
                worktreeForceDialogLoader.item.openFor(qsTr("Force delete worktree?"),
                    qsTr("Git did not delete the worktree:\n\n%1\n\nDelete it anyway? Its uncommitted changes and untracked files are lost.").arg(error),
                    qsTr("Force delete"),
                    function() { WorkspaceController.deleteWorktree(projectPath, true) })
            }
        }
    }

    Connections {
        target: TaskProgress
        function onCountChanged(): void {
            if (TaskProgress.count === 0 && taskPopupLoader.item && taskPopupLoader.item.opened)
                taskPopupLoader.item.close()
        }
    }

    Connections {
        target: RemoteHosts
        function onPendingPromptChanged(): void {
            if (RemoteHosts.pendingPrompt && RemoteHosts.pendingPrompt.requestId)
                sshPromptDialogLoader.active = true
        }
    }

}
