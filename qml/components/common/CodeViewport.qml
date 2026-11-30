pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SpanTui

Item {
    id: root

    property string mode: "editor"
    property EditorController controller: null
    property var diffLines: []
    property string openPath: ""
    property bool interactiveLines: false
    property string emptyText: qsTr("No textual changes")
    property int emptyHeight: Theme.sizeLg + Theme.spaceMd
    property int maxImplicitHeight: 0
    property int tabWidth: 4
    property color underlayColor: Theme.surfaceBase

    readonly property alias viewportItem: canvas
    readonly property int visualRowCount: canvas.visualRowCount
    readonly property bool hasSelection: canvas.hasSelection
    readonly property real lineHeight: canvas.lineHeight
    readonly property bool viewportActiveFocus: canvas.activeFocus

    signal lineActivated(string path, int line, int column)
    signal contextMenuRequested(real x, real y)

    function focusViewport(): void {
        canvas.forceActiveFocus()
    }
    function positionAtLine(line: int): void {
        canvas.positionAtLine(line)
    }
    function ensureCursorVisible(): void {
        canvas.ensureCursorVisible()
    }
    function undo(): void {
        canvas.undo()
    }
    function redo(): void {
        canvas.redo()
    }
    function cut(): void {
        canvas.cut()
    }
    function copySelection(): void {
        canvas.copySelection()
    }
    function pasteClipboard(): void {
        canvas.pasteClipboard()
    }
    function selectAll(): void {
        canvas.selectAll()
    }

    implicitHeight: canvas.implicitHeight
    clip: true

    CodeViewportItem {
        id: canvas
        anchors.fill: parent
        mode: root.mode
        controller: root.controller
        diffLines: root.diffLines
        openPath: root.openPath
        interactiveLines: root.interactiveLines
        codeFont: Appearance.editorFont(Theme.editorFontSize, Appearance.fontRevision)
        lineHeightMultiplier: Appearance.editorLineHeight
        tabWidth: root.tabWidth
        maxImplicitHeight: root.maxImplicitHeight
        emptyHeight: root.emptyHeight
        reduceMotion: Appearance.reduceMotion
        underlayColor: root.underlayColor
        textColor: Theme.text
        gutterTextColor: Theme.editorGutterText
        gutterActiveTextColor: Theme.text
        borderColor: Theme.border
        currentLineColor: Theme.editorCurrentLine
        selectionColor: Theme.textSelection
        cursorColor: Theme.terminalCursor
        searchMatchColor: Theme.terminalSearchMatch
        searchCurrentColor: Theme.terminalSearchCurrent
        gitAddedColor: Theme.gitAdded
        gitModifiedColor: Theme.gitModified
        gitDeletedColor: Theme.gitDeleted
        diffAddTintColor: Theme.diffTint(root.underlayColor, "add")
        diffDeleteTintColor: Theme.diffTint(root.underlayColor, "delete")

        onLineActivated: (path, line, column) => root.lineActivated(path, line, column)
        onContextMenuRequested: (x, y) => root.contextMenuRequested(x, y)

        DesktopWheelHandler {
            parent: canvas
            viewport: canvas
            lineExtent: canvas.lineHeight
            wheelScrollLines: Appearance.wheelScrollLines
        }
    }

    UiText {
        anchors.centerIn: parent
        visible: canvas.visualRowCount === 0 && root.emptyText.length > 0
        text: root.emptyText
        tone: "muted"
    }

    SlimScrollBar {
        id: vBar
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        orientation: Qt.Vertical
        viewport: canvas
        endInset: Theme.scrollPad
        endReserve: hBar.visible ? hBar.height : 0
        size: canvas.contentHeight > 0 ? Math.min(1, canvas.height / canvas.contentHeight) : 1

        Binding {
            target: vBar
            property: "position"
            value: canvas.contentHeight > 0
                   ? Math.max(0, Math.min(1 - vBar.size, canvas.contentY / canvas.contentHeight))
                   : 0
            when: !vBar.pressed
        }
        onPositionChanged: {
            if (pressed && canvas.contentHeight > 0)
                canvas.contentY = position * canvas.contentHeight
        }
    }

    SlimScrollBar {
        id: hBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        orientation: Qt.Horizontal
        viewport: canvas
        leftPadding: Math.max(Theme.scrollPad, canvas.pinnedLeftInset + Theme.scrollPad)
        endInset: Theme.scrollPad
        endReserve: vBar.visible ? vBar.width : 0
        size: canvas.contentWidth > 0 ? Math.min(1, canvas.width / canvas.contentWidth) : 1

        Binding {
            target: hBar
            property: "position"
            value: canvas.contentWidth > 0
                   ? Math.max(0, Math.min(1 - hBar.size, canvas.contentX / canvas.contentWidth))
                   : 0
            when: !hBar.pressed
        }
        onPositionChanged: {
            if (pressed && canvas.contentWidth > 0)
                canvas.contentX = position * canvas.contentWidth
        }
    }
}
