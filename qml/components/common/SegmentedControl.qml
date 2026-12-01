pragma ComponentBehavior: Bound

import QtQuick
import SpanTui

Item {
    id: root

    property var model: []
    property var current
    property bool multiSelect: false
    property var checkedKeys: []
    property string size: "md"
    property string tone: "sunken"
    property real iconCellWidth: 0
    signal picked(var key)
    signal toggled(var key, bool checked)

    readonly property real trackPad: Theme.thumbInset
    readonly property int count: model.length
    readonly property bool subtle: tone === "subtle"
    readonly property real rowSpacing: subtle ? trackPad : 0
    readonly property real segmentW: count > 0
        ? (width - trackPad * 2 - rowSpacing * Math.max(0, count - 1)) / count : 0
    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property bool reduceMotion: Appearance.reduceMotion

    implicitHeight: size === "sm" ? Theme.sizeSm : Theme.sizeMd
    implicitWidth: segmentRow.implicitWidth + trackPad * 2

    function entryOf(d) {
        return (d !== null && typeof d === "object" && d.key !== undefined)
               ? d : { "key": d }
    }
    function indexOf(key) {
        for (let i = 0; i < model.length; ++i) {
            if (entryOf(model[i]).key === key)
                return i
        }
        return -1
    }
    function isChecked(key) {
        return checkedKeys.indexOf(key) >= 0
    }
    readonly property int currentIndex: indexOf(current)

    CrispSurface {
        anchors.fill: parent
        devicePixelRatio: root.renderDpr
        radius: Theme.radiusMd
        elevation: root.subtle ? "none" : "sunken"
        fillTopColor: root.subtle ? Theme.mix(Theme.surfaceRaised, Theme.surfaceInset, 0.45)
                                  : Theme.surfaceInset
        fillMiddleColor: fillTopColor
        fillBottomColor: fillTopColor
    }

    // Depend on segments.count: itemAt() is null until Repeater finishes populating.
    readonly property var currentCell: (root.currentIndex >= 0
                                        && segments.count > root.currentIndex)
                                       ? segments.itemAt(root.currentIndex)
                                       : null
    property bool indicatorArmed: false
    Component.onCompleted: Qt.callLater(function() { root.indicatorArmed = true })

    CrispSurface {
        id: indicator
        visible: !root.multiSelect && root.currentCell !== null
        x: root.currentCell ? root.trackPad + root.currentCell.x : root.trackPad
        y: root.trackPad
        width: root.currentCell ? root.currentCell.width : root.segmentW
        height: Math.max(0, parent.height - root.trackPad * 2)
        devicePixelRatio: root.renderDpr
        radius: Theme.radiusSm
        elevation: root.subtle ? "none" : "raised"
        fillTopColor: root.subtle
                      ? (Theme.dark ? Theme.mix(Theme.surfaceInset, Theme.raisedFill, 0.18)
                                    : Theme.surfaceInset)
                      : Theme.raisedFillTop
        fillMiddleColor: root.subtle ? fillTopColor : Theme.raisedFill
        fillBottomColor: fillMiddleColor

        Behavior on x {
            enabled: !root.reduceMotion && root.indicatorArmed
            NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
        }
        Behavior on width {
            enabled: !root.reduceMotion && root.indicatorArmed
            NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic }
        }
    }

    Row {
        id: segmentRow
        anchors.fill: parent
        anchors.leftMargin: root.trackPad
        anchors.rightMargin: root.trackPad
        spacing: root.rowSpacing

        Repeater {
            id: segments
            model: root.model
            delegate: Item {
                id: segment
                clip: true
                required property var modelData
                required property int index
                readonly property var entry: root.entryOf(modelData)
                readonly property string tip: entry.tip !== undefined ? entry.tip : ""
                readonly property bool iconOnly: entry.iconName !== undefined
                                                 && entry.iconName.length > 0
                                                 && entry.text === undefined
                readonly property bool on: root.multiSelect
                                           ? root.isChecked(entry.key)
                                           : root.current === entry.key
                property color labelColor:
                    on || segmentMouse.containsMouse ? Theme.text : Theme.muted
                Behavior on labelColor { ColorAnimation { duration: Theme.durHover } }

                readonly property real iconW: root.iconCellWidth > 0 ? root.iconCellWidth : height
                width: iconOnly ? iconW : root.segmentW
                height: parent.height
                implicitWidth: iconOnly
                               ? (root.iconCellWidth > 0 ? root.iconCellWidth : root.implicitHeight)
                               : segmentContent.implicitWidth + Theme.spaceMd * 2

                Accessible.role: Accessible.Button
                Accessible.name: segment.entry.text !== undefined
                                 ? segment.entry.text
                                 : (segment.tip.length > 0 ? segment.tip
                                                           : String(segment.entry.key))
                Accessible.onPressAction: segment.activate()

                function activate() {
                    if (root.multiSelect) {
                        var keys = root.checkedKeys.slice()
                        var at = keys.indexOf(entry.key)
                        if (at >= 0) keys.splice(at, 1); else keys.push(entry.key)
                        root.checkedKeys = keys
                        root.toggled(entry.key, at < 0)
                    } else {
                        root.picked(entry.key)
                    }
                }

                CrispSurface {
                    anchors.fill: parent
                    anchors.topMargin: root.trackPad
                    anchors.bottomMargin: root.trackPad
                    anchors.leftMargin: root.trackPad / 2
                    anchors.rightMargin: root.trackPad / 2
                    visible: !segment.on && segmentMouse.pressed
                    devicePixelRatio: root.renderDpr
                    radius: Theme.radiusSm
                    fillTopColor: Theme.pressedOnInset
                    fillMiddleColor: fillTopColor
                    fillBottomColor: fillTopColor
                    strokeEnabled: false
                    shadowEnabled: false
                }

                CrispSurface {
                    anchors.fill: parent
                    anchors.topMargin: root.trackPad
                    anchors.bottomMargin: root.trackPad
                    anchors.leftMargin: root.trackPad / 2
                    anchors.rightMargin: root.trackPad / 2
                    visible: root.multiSelect && segment.on
                    devicePixelRatio: root.renderDpr
                    radius: Theme.radiusSm
                    elevation: "raised"
                    fillTopColor: segmentMouse.pressed ? Theme.raisedFillPressed
                                                       : Theme.raisedFillTop
                    fillMiddleColor: segmentMouse.pressed ? Theme.raisedFillPressed
                                                          : Theme.raisedFill
                }

                Row {
                    id: segmentContent
                    anchors.centerIn: parent
                    spacing: Theme.spaceSm

                    Icon {
                        id: leadIcon
                        visible: segment.entry.iconName !== undefined
                                 && segment.entry.iconName.length > 0
                        anchors.verticalCenter: parent.verticalCenter
                        name: visible ? segment.entry.iconName : ""
                        size: Theme.iconSm
                        color: segment.labelColor
                        hovered: segmentMouse.containsMouse
                        pressed: segmentMouse.pressed
                        active: segment.on
                    }
                    UiText {
                        anchors.verticalCenter: parent.verticalCenter
                        visible: !segment.iconOnly
                        text: visible
                              ? (segment.entry.text !== undefined
                                 ? segment.entry.text
                                 : String(segment.entry.key))
                              : ""
                        size: "md"
                        emphasis: segment.on
                        color: segment.labelColor
                        elide: Text.ElideRight
                        width: Math.min(implicitWidth, Math.max(0,
                                   segment.width - Theme.spaceMd * 2
                                   - (leadIcon.visible
                                      ? leadIcon.width + segmentContent.spacing
                                      : 0)))
                    }
                }

                MouseArea {
                    id: segmentMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: segment.activate()
                }

                Tip {
                    text: segment.tip
                    visible: segment.tip.length > 0 && segmentMouse.containsMouse
                }
            }
        }
    }
}
