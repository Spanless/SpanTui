pragma Translator: "AppComboBox"

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SpanTui

ColumnLayout {
    id: panel

    required property Item combo
    readonly property int rowCount: list.count

    spacing: 0

    DesktopListView {
        id: list
        visible: list.count > 0
        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(list.count, panel.combo.maximumVisibleRows)
                                * Theme.sizeMd
        clip: true
        model: panel.combo.filteredModel
        delegate: panel.combo.delegate
        currentIndex: panel.combo.highlightedIndex
        boundsBehavior: Flickable.StopAtBounds
        snapMode: ListView.SnapToItem
        highlightMoveDuration: 0
        cacheBuffer: 0
        scrollBarEndInset: Theme.radiusLg
    }

    UiText {
        visible: list.count === 0
        Layout.fillWidth: true
        Layout.rightMargin: Theme.spaceSm
        Layout.preferredHeight: Theme.sizeMd
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        text: qsTr("No matches")
        tone: "muted"
        size: "sm"
    }
}
