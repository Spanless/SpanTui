pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SpanTui

RowLayout {
    id: root

    property var documents: null
    property int count: 0
    property int activeIndex: -1
    property bool activeMarkdown: false
    property bool activeModified: false
    property bool activeIsDiff: false
    property bool activeDiffCanOpenFile: false
    property string diffMode: "split"
    property bool focused: false
    property bool editingMarkdown: false
    property string findShortcut: ""
    property string saveShortcut: ""

    signal documentActivated(int index)
    signal documentCloseRequested(int index)
    signal closeOthersRequested(int index)
    signal closeAllRequested()
    signal editingMarkdownToggled()
    signal findRequested()
    signal saveRequested()
    signal diffModePicked(string mode)
    signal openDiffFileRequested()

    spacing: Theme.spaceSm

    readonly property bool hasDocuments: count > 0
    readonly property bool codeControlsShown: hasDocuments && !activeIsDiff && (!activeMarkdown || editingMarkdown)
    readonly property real tabInset: Theme.spaceMd
    readonly property real minDragGap: Theme.sizeLg
    readonly property real edgeFadeWidth: Theme.spaceLg
    readonly property real actionsWidth: (actionGroup.implicitWidth > 0 ? (spacing + actionGroup.implicitWidth) : 0)
        + (editorDivider.visible ? (spacing + editorDivider.implicitWidth + Theme.spaceSm * 2) : 0)
    readonly property real availableTabsWidth: Math.max(
        Theme.sizeLg * 2,
        width + tabInset - actionsWidth - spacing - minDragGap)

    function ensureActiveTabVisible(): void {
        if (tabFlick.width <= 0 || activeIndex < 0 || activeIndex >= documentTabs.count)
            return
        const tab = documentTabs.itemAt(activeIndex)
        if (!tab)
            return
        const left = tab.x
        const right = left + tab.width
        if (left < tabFlick.contentX)
            tabFlick.contentX = Math.max(0, left)
        else if (right > tabFlick.contentX + tabFlick.width)
            tabFlick.contentX = Math.max(0, right - tabFlick.width)
    }

    Timer {
        id: tabScrollTimer
        interval: 0
        repeat: false
        onTriggered: root.ensureActiveTabVisible()
    }

    onActiveIndexChanged: tabScrollTimer.restart()
    onCountChanged: tabScrollTimer.restart()
    onWidthChanged: tabScrollTimer.restart()
    Component.onCompleted: tabScrollTimer.restart()

    Icon {
        visible: !root.hasDocuments
        name: "code"
        size: Theme.iconSm
        color: root.focused ? Theme.accent : Theme.muted
    }
    UiText {
        visible: !root.hasDocuments
        Layout.fillWidth: !root.hasDocuments
        size: "md"
        tone: root.focused ? "default" : "muted"
        text: qsTr("Editor")
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
    }

    Flickable {
        id: tabFlick
        visible: root.hasDocuments
        Layout.leftMargin: -root.tabInset
        Layout.fillHeight: true
        Layout.preferredWidth: Math.min(tabRow.width, root.availableTabsWidth)
        Layout.maximumWidth: root.availableTabsWidth
        contentWidth: tabRow.width
        contentHeight: height
        boundsBehavior: Flickable.StopAtBounds
        interactive: contentWidth > width
        clip: true
        // Re-scroll on size changes: Row places new tabs on polish, after count/active signals.
        onWidthChanged: tabScrollTimer.restart()
        onContentWidthChanged: tabScrollTimer.restart()

        WheelHandler {
            enabled: tabFlick.contentWidth > tabFlick.width
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: event => {
                const maxX = Math.max(0, tabFlick.contentWidth - tabFlick.width)
                if (maxX <= 0)
                    return
                const stepUnit = 120
                const raw = event.pixelDelta.x !== 0 ? -event.pixelDelta.x
                          : event.angleDelta.x !== 0 ? -(event.angleDelta.x / stepUnit) * Theme.sizeLg
                          : -(event.angleDelta.y / stepUnit) * Theme.sizeLg
                tabFlick.contentX = Math.max(0, Math.min(maxX, tabFlick.contentX + raw))
                event.accepted = true
            }
        }

        Row {
            id: tabRow
            height: tabFlick.height
            spacing: 0

            Repeater {
                id: documentTabs
                model: root.documents
                delegate: WorkspaceTab {
                    id: documentTab
                    required property int index
                    required property string path
                    required property string name
                    required missing
                    required externalConflict
                    required gitStatus
                    required isDiff
                    required property bool modified
                    required property string diffScope
                    required property string diffCommit
                    required property string diffFilePath
                    required property string diffOldPath
                    height: tabRow.height
                    text: name
                    diffBadge: !documentTab.isDiff ? ""
                             : documentTab.diffScope === "commit" ? documentTab.diffCommit.substring(0, 7)
                             : qsTr("Diff")
                    diffBadgeMonospace: documentTab.isDiff && documentTab.diffScope === "commit"
                    tip: {
                        if (!documentTab.isDiff)
                            return path
                        const target = documentTab.diffOldPath.length > 0
                                       && documentTab.diffOldPath !== documentTab.diffFilePath
                                     ? documentTab.diffOldPath + " → " + documentTab.diffFilePath
                                     : documentTab.diffFilePath
                        return documentTab.diffScope === "commit"
                               ? target + " · " + documentTab.diffCommit.substring(0, 7)
                               : target + " · " + qsTr("Working tree")
                    }
                    unsaved: documentTab.modified
                    active: documentTab.index === root.activeIndex
                    paneFocused: root.focused
                    onActivated: root.documentActivated(documentTab.index)
                    onCloseRequested: root.documentCloseRequested(documentTab.index)
                    onContextMenuRequested: (source, mx, my) => {
                        const idx = documentTab.index
                        tabContextMenu.openAt(source, mx, my, [
                            { text: qsTr("Close"), icon: "x",
                              action: function() { root.documentCloseRequested(idx) } },
                            { text: qsTr("Close Others"), enabled: root.count > 1,
                              action: function() { root.closeOthersRequested(idx) } },
                            { text: qsTr("Close All"), enabled: root.count > 1,
                              action: function() { root.closeAllRequested() } }
                        ])
                    }
                }
            }
        }

        Rectangle {
            parent: tabFlick
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: root.edgeFadeWidth
            visible: tabFlick.contentX > 0.5
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0.0; color: Theme.surfaceRaised }
                GradientStop { position: 1.0; color: Theme.withAlpha(Theme.surfaceRaised, 0) }
            }
        }
        Rectangle {
            parent: tabFlick
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: root.edgeFadeWidth
            visible: tabFlick.contentX + tabFlick.width < tabFlick.contentWidth - 0.5
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0.0; color: Theme.withAlpha(Theme.surfaceRaised, 0) }
                GradientStop { position: 1.0; color: Theme.surfaceRaised }
            }
        }
    }

    Item {
        visible: root.hasDocuments
        Layout.fillWidth: true
        Layout.fillHeight: true
    }

    Row {
        id: actionGroup
        visible: root.hasDocuments
        Layout.alignment: Qt.AlignVCenter
        spacing: Theme.spaceSm

        SegmentedControl {
            visible: root.activeIsDiff
            anchors.verticalCenter: parent.verticalCenter
            size: "sm"
            model: [
                { key: "unified", iconName: "diff-unified", tip: qsTr("Unified diff") },
                { key: "split", iconName: "diff-split", tip: qsTr("Side-by-side diff") }
            ]
            current: root.diffMode
            onPicked: key => root.diffModePicked(String(key))
        }
        ChromeButton {
            visible: root.activeIsDiff && root.activeDiffCanOpenFile
            size: "sm"
            kind: "ghost"
            iconName: "file"
            tip: qsTr("Open file")
            onClicked: root.openDiffFileRequested()
        }
        ChromeButton {
            visible: !root.activeIsDiff && root.activeMarkdown
            size: "sm"
            kind: root.editingMarkdown ? "selected" : "ghost"
            iconName: root.editingMarkdown ? "file" : "code"
            tip: root.editingMarkdown ? qsTr("Preview Markdown") : qsTr("Edit Markdown source")
            onClicked: root.editingMarkdownToggled()
        }
        ChromeButton {
            visible: root.codeControlsShown
            size: "sm"
            kind: "ghost"
            iconName: "search"
            tip: qsTr("Find (%1)").arg(root.findShortcut)
            onClicked: root.findRequested()
        }
        ChromeButton {
            visible: !root.activeIsDiff && root.activeModified
            size: "sm"
            kind: "secondary"
            iconName: "check"
            text: qsTr("Save")
            tip: qsTr("Save (%1)").arg(root.saveShortcut)
            onClicked: root.saveRequested()
        }
    }

    PixelLine {
        id: editorDivider
        vertical: true
        Layout.alignment: Qt.AlignVCenter
        Layout.leftMargin: Theme.spaceSm
        Layout.rightMargin: Theme.spaceSm
        Layout.preferredWidth: implicitWidth
        Layout.preferredHeight: Theme.iconSm
        visible: root.hasDocuments
    }

    AppContextMenu { id: tabContextMenu }
}
