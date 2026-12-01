pragma ComponentBehavior: Bound

import QtQuick
import SpanTui

Item {
    id: root

    property var actions: []
    property real rowWidth: 210
    property bool revealed: true
    readonly property int staggerRows: 8
    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)

    signal triggered(var action, Item row)
    signal rowHovered(var action, Item row)

    readonly property real separatorHeight: Theme.spaceMd
                                            + PixelGrid.hairline(renderDpr)
    // Arithmetic implicitHeight: positioner relayout runs on polish, so same-turn
    // AppPopup._applyAutoSize would measure fresh delegates stacked at y=0.
    readonly property real contentHeight: {
        let total = 0
        for (let i = 0; i < actions.length; ++i)
            total += (actions[i] && actions[i].separator === true)
                     ? separatorHeight : Theme.sizeMd
        return total + Math.max(0, actions.length - 1) * Theme.spaceSm
    }

    implicitWidth: rowWidth
    implicitHeight: contentHeight
    width: implicitWidth
    height: implicitHeight

    Column {
        id: column
        width: parent.width
        spacing: Theme.spaceSm

        Repeater {
            model: root.actions

            delegate: Item {
                id: actionRow

                required property var modelData
                required property int index
                property real enter: 1
                readonly property bool separator: modelData.separator === true
                readonly property bool itemEnabled: modelData.enabled === undefined || modelData.enabled
                readonly property bool danger: modelData.danger === true
                // Not Array.isArray: nested model arrays arrive as QML sequence wrappers.
                readonly property bool hasSubmenu: !!modelData.submenu
                                                   && modelData.submenu.length > 0
                readonly property bool onFill: itemMouse.containsMouse
                                               || itemMouse.pressed
                property real fillMix: onFill ? 1 : 0
                Behavior on fillMix { NumberAnimation { duration: Theme.durHover } }
                readonly property color labelColor: danger ? Theme.danger : Theme.text
                readonly property color glyphColor:
                    Theme.mix(danger ? Theme.danger : Theme.muted, labelColor, fillMix)

                width: root.rowWidth
                height: separator ? root.separatorHeight : Theme.sizeMd

                PixelLine {
                    visible: actionRow.separator
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Theme.spaceMd
                    anchors.rightMargin: Theme.spaceMd
                    height: implicitHeight
                    lineColor: Theme.separator
                    opacity: Theme.fadeMd * actionRow.enter
                }

                CrispSurface {
                    visible: !actionRow.separator
                    anchors.fill: parent
                    devicePixelRatio: root.renderDpr
                    radius: Theme.radiusSm
                    fillEnabled: actionRow.onFill
                    fillTopColor: itemMouse.pressed
                                  ? (actionRow.danger ? Theme.dangerOnOverlayPressed
                                                      : Theme.accentOnOverlayPressed)
                                  : (actionRow.danger ? Theme.dangerOnOverlay
                                                      : Theme.accentOnOverlay)
                    fillMiddleColor: fillTopColor
                    fillBottomColor: fillTopColor
                    strokeEnabled: false
                    shadowEnabled: false
                    opacity: actionRow.onFill ? 1 : 0
                }

                Row {
                    visible: !actionRow.separator
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spaceMd
                    anchors.rightMargin: Theme.spaceMd
                                         + (actionRow.hasSubmenu ? Theme.iconSm + Theme.spaceSm : 0)
                    spacing: Theme.spaceSm
                    opacity: (actionRow.itemEnabled ? 1 : Theme.opacityDisabled)
                             * actionRow.enter
                    transform: Translate { y: (1 - actionRow.enter) * Theme.spaceSm }

                    ProgramIcon {
                        visible: path.length > 0
                        anchors.verticalCenter: parent.verticalCenter
                        path: actionRow.modelData.programIcon || ""
                        size: Theme.iconMd
                    }

                    Icon {
                        visible: !(actionRow.modelData.programIcon)
                        anchors.verticalCenter: parent.verticalCenter
                        name: actionRow.modelData.icon || ""
                        size: Theme.iconMd
                        color: actionRow.glyphColor
                        hovered: actionRow.onFill
                        pressed: itemMouse.pressed
                    }

                    UiText {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - x
                        text: actionRow.modelData.text || ""
                        color: actionRow.labelColor
                        size: "md"
                        elide: Text.ElideRight
                    }
                }

                Icon {
                    visible: actionRow.hasSubmenu
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.spaceMd
                    anchors.verticalCenter: parent.verticalCenter
                    name: "chevron-right"
                    size: Theme.iconSm
                    color: Theme.mix(Theme.muted, actionRow.labelColor, actionRow.fillMix)
                    opacity: (actionRow.itemEnabled ? 1 : Theme.opacityDisabled)
                             * actionRow.enter
                }

                MouseArea {
                    id: itemMouse
                    visible: !actionRow.separator
                    anchors.fill: parent
                    enabled: actionRow.itemEnabled
                    hoverEnabled: true
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: root.triggered(actionRow.modelData, actionRow)
                    onContainsMouseChanged: if (containsMouse)
                                                root.rowHovered(actionRow.modelData, actionRow)
                }

                Connections {
                    target: root
                    function onRevealedChanged() {
                        if (root.revealed && !Appearance.reduceMotion)
                            entrance.restart()
                        else if (!root.revealed) {
                            entrance.stop()
                            actionRow.enter = 1
                        }
                    }
                }

                SequentialAnimation {
                    id: entrance
                    PropertyAction { target: actionRow; property: "enter"; value: 0 }
                    PauseAnimation { duration: Math.min(actionRow.index, root.staggerRows) * Theme.durStagger }
                    NumberAnimation {
                        target: actionRow
                        property: "enter"
                        to: 1
                        duration: Theme.durMid
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: Theme.easeEmphasized
                    }
                }
            }
        }
    }
}
