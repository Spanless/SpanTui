pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import SpanTui

Item {
    id: root

    property int value: 0
    property int minimumValue: 0
    property int maximumValue: 100
    readonly property int valueW: 52
    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)

    signal valueEdited(int value)

    implicitHeight: Theme.sizeMd
    implicitWidth: Theme.fieldMd

    onValueChanged: if (!valueEdit.activeFocus)
                        valueEdit.text = String(value)
    Component.onCompleted: valueEdit.text = String(value)

    function clamp(n) {
        return Math.max(minimumValue, Math.min(maximumValue, n))
    }

    function stepBy(delta) {
        const next = clamp(value + delta)
        if (next !== value)
            valueEdited(next)
    }

    CrispSurface {
        anchors.fill: parent
        devicePixelRatio: root.renderDpr
        radius: Theme.radiusMd
        elevation: "sunken"
        focusRing: valueEdit.activeFocus
    }

    RowLayout {
        id: row
        anchors.fill: parent
        spacing: 0

        StepperCell {
            Layout.fillHeight: true
            Layout.preferredWidth: root.implicitHeight
            iconName: "minus"
            tip: qsTr("Decrease")
            enabled: root.value > root.minimumValue
            onClicked: root.stepBy(-1)
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumWidth: root.valueW

            // No Binding on text: it would overwrite typed input before commit reads it.
            TextInput {
                id: valueEdit
                anchors.fill: parent
                anchors.leftMargin: Theme.spaceSm
                anchors.rightMargin: Theme.spaceSm
                horizontalAlignment: TextInput.AlignHCenter
                verticalAlignment: TextInput.AlignVCenter
                renderType: Text.QtRendering
                color: Theme.text
                selectionColor: Theme.textSelection
                selectedTextColor: Theme.text
                selectByMouse: true
                clip: true
                font: Appearance.uiFont(Theme.uiMd, Appearance.fontRevision)

                function commitValue() {
                    const n = parseInt(text, 10)
                    if (isNaN(n)) {
                        text = String(root.value)
                        return
                    }
                    const clamped = root.clamp(n)
                    text = String(clamped)
                    if (clamped !== root.value)
                        root.valueEdited(clamped)
                }

                onActiveFocusChanged: {
                    if (activeFocus) {
                        selectAll()
                    } else {
                        commitValue()
                    }
                }
                Keys.onReturnPressed: commitValue()
                Keys.onEnterPressed: commitValue()
                Keys.onEscapePressed: text = String(root.value)

                HoverHandler { cursorShape: Qt.IBeamCursor }
            }
        }

        StepperCell {
            Layout.fillHeight: true
            Layout.preferredWidth: root.implicitHeight
            iconName: "plus"
            tip: qsTr("Increase")
            enabled: root.value < root.maximumValue
            onClicked: root.stepBy(1)
        }
    }

    component StepperCell: Item {
        id: cell
        property string iconName: ""
        property string tip: ""
        readonly property bool engaged: enabled && (cellMouse.containsMouse
                                                    || cellMouse.pressed)
        signal clicked()

        opacity: enabled ? 1 : Theme.opacityDisabled

        CrispSurface {
            anchors.fill: parent
            anchors.margins: Theme.thumbInset
            devicePixelRatio: root.renderDpr
            radius: Theme.radiusSm
            fillEnabled: cell.enabled && cellMouse.pressed
            fillTopColor: Theme.pressedOnInset
        }

        Icon {
            anchors.centerIn: parent
            name: cell.iconName
            size: Theme.iconSm
            color: cell.engaged ? Theme.text : Theme.muted
            Behavior on color { ColorAnimation { duration: Theme.durHover } }
        }

        MouseArea {
            id: cellMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: cell.clicked()
        }

        HoverTip {
            shown: cellMouse.containsMouse
            text: cell.tip
        }
    }
}
