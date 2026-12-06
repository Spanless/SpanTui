import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SpanTui

Item {
    id: root

    property bool valid: true
    property int matchCount: 0
    property int currentIndex: 0
    property bool truncated: false
    property bool matchOptionsVisible: true
    property int debounceMs: 100
    readonly property alias text: searchField.text
    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)

    signal queryChanged(string text, bool caseSensitive, bool wholeWord, bool regex)
    signal nextRequested(bool backwards)
    signal closeRequested()

    function focusSearch(seed: string): void {
        if (seed.length > 0)
            searchField.text = seed
        searchField.forceActiveFocus()
        searchField.selectAll()
    }

    function emitQuery(): void {
        queryDebounce.stop()
        root.queryChanged(searchField.text, matchOptions.isChecked("case"),
                          matchOptions.isChecked("word"), matchOptions.isChecked("regex"))
    }

    function requestNext(backwards: bool): void {
        if (queryDebounce.running)
            root.emitQuery()
        root.nextRequested(backwards)
    }

    function requestClose(): void {
        queryDebounce.stop()
        root.closeRequested()
    }

    Timer {
        id: queryDebounce
        interval: root.debounceMs
        repeat: false
        onTriggered: root.emitQuery()
    }

    implicitHeight: PixelGrid.snapSize(Theme.sizeMd + Theme.spaceSm * 2, renderDpr)

    PopupSurface {
        anchors.fill: parent
        devicePixelRatio: root.renderDpr
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: Theme.spaceSm
        spacing: Theme.spaceSm

        UiField {
            id: searchField
            Layout.fillWidth: true
            Layout.minimumWidth: 88 // style-ok: search field minimum
            invalid: !root.valid
            leadingIcon: "search"
            placeholderText: qsTr("Find")
            onTextChanged: {
                if (searchField.text.length === 0)
                    root.emitQuery()
                else
                    queryDebounce.restart()
            }
            Keys.onReturnPressed: event => root.requestNext(
                                      (event.modifiers & Qt.ShiftModifier) !== 0)
            Keys.onEnterPressed: event => root.requestNext(
                                     (event.modifiers & Qt.ShiftModifier) !== 0)
            Keys.onEscapePressed: root.requestClose()
        }

        SegmentedControl {
            id: matchOptions
            visible: root.matchOptionsVisible
            size: "sm"
            multiSelect: true
            model: [
                { key: "case", iconName: "match-case", tip: qsTr("Match case") },
                { key: "word", iconName: "match-word", tip: qsTr("Whole word") },
                { key: "regex", iconName: "match-regex", tip: qsTr("Regular expression") }
            ]
            onToggled: root.emitQuery()
        }
        UiText {
            text: root.currentIndex > 0
                  ? qsTr("%1/%2").arg(root.currentIndex)
                                 .arg(root.matchCount + (root.truncated ? "+" : ""))
                  : root.matchCount + (root.truncated ? "+" : "")
            size: "sm"
            tone: "muted"
        }
        ChromeButton {
            size: "sm"
            iconName: "chevron-down"
            rotation: 180
            kind: "ghost"
            enabled: root.matchCount > 0
            tip: qsTr("Previous match")
            onClicked: root.requestNext(true)
        }
        ChromeButton {
            size: "sm"
            iconName: "chevron-down"
            kind: "ghost"
            enabled: root.matchCount > 0
            tip: qsTr("Next match")
            onClicked: root.requestNext(false)
        }
        ChromeButton {
            size: "sm"
            iconName: "x"
            kind: "ghost"
            tip: qsTr("Close")
            onClicked: root.requestClose()
        }
    }
}
