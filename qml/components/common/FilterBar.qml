import QtQuick
import QtQuick.Layouts
import SpanTui

Item {
    id: root

    property alias field: inner
    property alias text: inner.text
    property alias placeholderText: inner.placeholderText

    signal edited(string text)
    signal accepted()

    implicitHeight: inner.implicitHeight + Theme.spaceMd * 2

    UiField {
        id: inner
        anchors.fill: parent
        anchors.leftMargin: Theme.spaceSm
        anchors.rightMargin: Theme.spaceSm
        anchors.topMargin: Theme.spaceMd
        anchors.bottomMargin: Theme.spaceMd
        size: "md"
        leadingIcon: "search"
        onTextChanged: root.edited(text)
        onAccepted: root.accepted()
    }
}
