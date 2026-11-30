import QtQuick
import QtQuick.Layouts
import SpanTui

Item {
    id: root

    property string title: ""
    property string description: ""
    property string hint: ""
    property string hintTone: "muted"
    default property alias content: slot.data

    Layout.fillWidth: true

    // Gate on hint.length: an empty Text still reports one line of implicitHeight.
    readonly property int hintBand:
        Math.max(Theme.spaceLg,
                 hint.length > 0 ? hintText.implicitHeight + 2 : 0) // style-ok: 1px air above/below the hint text

    implicitWidth: row.implicitWidth
    implicitHeight: row.implicitHeight + hintBand

    GridRow {
        id: row
        width: parent.width
        height: implicitHeight
        gutter: Theme.spaceLg

        GridCol {
            hug: true

            Item {
                implicitWidth: Theme.formLabelW
                implicitHeight: labelRow.implicitHeight
                width: parent.width

                RowLayout {
                    id: labelRow
                    width: parent.width
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.spaceSm

                    Item {
                        Layout.preferredWidth: help.implicitWidth
                        Layout.preferredHeight: help.implicitHeight
                        Layout.alignment: Qt.AlignVCenter

                        HelpTooltip {
                            id: help
                            anchors.centerIn: parent
                            text: root.description
                        }
                    }

                    UiText {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.sizeMd
                        text: root.title
                        size: "md"
                        elide: Text.ElideRight
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }

        GridCol {
            id: controlCol
            hug: true

            Item {
                width: parent.width
                implicitWidth: slot.implicitWidth
                implicitHeight: slot.implicitHeight

                RowLayout {
                    id: slot
                    width: parent.width
                    spacing: Theme.spaceMd
                }
            }
        }
    }

    // Fade instead of elide: elided Text shrinks contentWidth and loops min(contentWidth, cap).
    FadeText {
        id: hintText
        visible: root.hint.length > 0
        x: controlCol.x
        anchors.top: row.bottom
        width: controlCol.width
        height: root.hintBand
        text: root.hint
        tone: root.hintTone
        size: "hint"
        fadeColor: Theme.overlaySurface
    }
}
