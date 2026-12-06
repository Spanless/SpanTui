pragma Translator: "WorkspaceCanvas"
pragma ComponentBehavior: Bound

import QtQuick
import SpanTui

Item {
    id: root

    required property Item canvas
    required property TileDragController dragController
    property bool interactionAnimationsEnabled: true
    property real devicePixelRatio: 1

    readonly property bool dragging: dragController.active
    readonly property bool valid: dragController.hasDrop
    readonly property bool animate: interactionAnimationsEnabled && !Appearance.reduceMotion
    property string heldTileId: ""
    readonly property var tile: heldTileId.length > 0 ? WorkspaceLayout.tileById(heldTileId) : null
    readonly property string tileKind: tile && tile.kind ? String(tile.kind) : ""
    readonly property string tileProjectPath: tile && tile.projectPath ? String(tile.projectPath) : ""
    readonly property string tileSessionId: tile && tile.sessionId ? String(tile.sessionId) : ""
    readonly property ProjectContext projectContext: tileKind === "editor" && tileProjectPath.length > 0
                                                     ? WorkspaceController.projectContext(tileProjectPath) : null
    readonly property DocumentManager editorDocs: projectContext
                                                  ? projectContext.existingEditorDocuments(heldTileId) : null

    readonly property real pointerGap: Theme.spaceMd + Theme.thumbInset
    readonly property real edgeGap: Theme.spaceMd
    readonly property real chipHeight: Theme.sizeMd + Theme.spaceSm
    readonly property real padX: Theme.spaceMd + Theme.thumbInset
    readonly property real maxTitleWidth: Theme.dialogSm / 2
    readonly property real maxSubtitleWidth: Theme.dialogSm / 3

    function folderBasename(path: string): string {
        if (!path)
            return ""
        const parts = path.replace(/\\/g, "/").split("/")
        for (let i = parts.length - 1; i >= 0; --i) {
            if (parts[i].length > 0)
                return parts[i]
        }
        return path
    }

    readonly property string paneIcon: {
        if (tileKind === "terminal")
            return "terminal"
        if (tileKind === "editor") {
            if (editorDocs && editorDocs.activeIsDiff)
                return "diff-split"
            return editorDocs && editorDocs.activeIndex >= 0 ? "file" : "code"
        }
        return "layout"
    }

    readonly property string paneTitle: {
        if (tileKind === "terminal") {
            return TerminalManager.sessionTitle(tileSessionId)
                || SessionModel.nameForSessionId(tileSessionId)
                || qsTr("Terminal")
        }
        if (tileKind === "editor")
            return editorDocs && editorDocs.activeName.length > 0 ? editorDocs.activeName : qsTr("Editor")
        return qsTr("Pane")
    }

    readonly property string paneSubtitle: {
        if (tileKind === "editor" && editorDocs && editorDocs.activeIsDiff
                && editorDocs.activeDiffScope === "commit" && editorDocs.activeDiffCommit.length > 0) {
            return editorDocs.activeDiffCommit.substring(0, 7)
        }
        if (tileProjectPath.startsWith("remote:"))
            return RemoteHosts.hostName(tileProjectPath.substring(7))
        return folderBasename(tileProjectPath)
    }

    Connections {
        target: root.dragController
        function onSourceTileIdChanged(): void {
            if (root.dragController.sourceTileId.length > 0)
                root.heldTileId = root.dragController.sourceTileId
        }
    }

    width: Math.ceil(chipRow.implicitWidth + padX * 2)
    height: chipHeight
    x: Math.max(edgeGap, Math.min(canvas.width - width - edgeGap, dragController.pointer.x + pointerGap))
    y: Math.max(edgeGap, Math.min(canvas.height - height - edgeGap, dragController.pointer.y + pointerGap))
    transformOrigin: Item.TopLeft
    opacity: !dragging ? 0 : valid ? 1 : Theme.fadeLg
    scale: dragging ? 1 : Theme.pressScale
    visible: opacity > 0

    Behavior on opacity {
        enabled: root.animate
        NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
    }
    Behavior on scale {
        enabled: root.animate
        NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
    }

    CrispSurface {
        anchors.fill: parent
        devicePixelRatio: root.devicePixelRatio
        radius: Theme.radiusMd
        elevation: "floating"
        strokeColor: root.valid ? Theme.dropTargetStroke : Theme.border
    }

    // Measure via TextMetrics: elided Text reports its elided width as implicitWidth.
    TextMetrics { id: titleMetrics; font: titleLabel.font; text: titleLabel.text }
    TextMetrics { id: subtitleMetrics; font: subtitleLabel.font; text: subtitleLabel.text }

    Row {
        id: chipRow
        anchors.centerIn: parent
        spacing: Theme.spaceMd

        Icon {
            anchors.verticalCenter: parent.verticalCenter
            name: root.paneIcon
            size: Theme.iconSm
            color: root.valid ? Theme.accent : Theme.muted
        }

        UiText {
            id: titleLabel
            anchors.verticalCenter: parent.verticalCenter
            text: root.paneTitle
            size: "md"
            emphasis: true
            elide: Text.ElideRight
            width: Math.min(Math.ceil(titleMetrics.advanceWidth) + 1, root.maxTitleWidth)
        }

        UiText {
            id: subtitleLabel
            visible: root.paneSubtitle.length > 0
            anchors.verticalCenter: parent.verticalCenter
            text: root.paneSubtitle
            size: "sm"
            tone: "muted"
            elide: Text.ElideRight
            width: Math.min(Math.ceil(subtitleMetrics.advanceWidth) + 1, root.maxSubtitleWidth)
        }
    }
}
