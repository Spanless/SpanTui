import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SpanTui

Item {
    id: root

    property bool searchVisible: false
    property bool gotoVisible: false
    property bool searchValid: true
    property int matchCount: 0
    property int currentIndex: 0
    property int lineCount: 1
    property int cursorLine: 1
    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property bool barOpen: searchVisible || gotoVisible

    signal queryChanged(string text, bool caseSensitive, bool wholeWord, bool regex)
    signal nextRequested(bool backwards)
    signal goToLineRequested(int line)
    signal closeRequested()

    function focusSearch(seed: string): void {
        findBar.focusSearch(seed)
    }

    function emitQuery(): void {
        findBar.emitQuery()
    }

    function focusGoto(): void {
        gotoField.text = String(root.cursorLine)
        gotoField.forceActiveFocus()
        gotoField.selectAll()
    }

    function submitGoto(): void {
        const line = parseInt(gotoField.text, 10)
        if (!Number.isFinite(line) || line < 1)
            return
        root.goToLineRequested(Math.min(line, Math.max(1, root.lineCount)))
    }

    height: barOpen ? findBar.implicitHeight : 0
    visible: height > 0

    FindBar {
        id: findBar
        anchors.fill: parent
        visible: root.searchVisible
        valid: root.searchValid
        matchCount: root.matchCount
        currentIndex: root.currentIndex
        onQueryChanged: (text, caseSensitive, wholeWord, regex) =>
                        root.queryChanged(text, caseSensitive, wholeWord, regex)
        onNextRequested: backwards => root.nextRequested(backwards)
        onCloseRequested: root.closeRequested()
    }

    Item {
        anchors.fill: parent
        visible: root.gotoVisible && !root.searchVisible

        PopupSurface {
            anchors.fill: parent
            devicePixelRatio: root.renderDpr
        }

        RowLayout {
            anchors.fill: parent
            anchors.margins: Theme.spaceSm
            spacing: Theme.spaceSm

            UiField {
                id: gotoField
                Layout.fillWidth: true
                placeholderText: qsTr("Line (1–%1)").arg(Math.max(1, root.lineCount))
                validator: IntValidator { bottom: 1; top: Math.max(1, root.lineCount) }
                Keys.onReturnPressed: root.submitGoto()
                Keys.onEnterPressed: root.submitGoto()
                Keys.onEscapePressed: root.closeRequested()
            }
            ChromeButton {
                size: "sm"
                iconName: "x"
                kind: "ghost"
                tip: qsTr("Close")
                onClicked: root.closeRequested()
            }
        }
    }
}
