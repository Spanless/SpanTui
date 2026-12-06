pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SpanTui

Button {
    id: control

    property string kind: "secondary"
    property string iconName: ""
    property string tip: ""
    property string size: "md"
    readonly property bool compact: size === "sm"
    property real iconSize: compact ? Theme.iconSm : Theme.iconMd

    property real maxWidth: 0
    property real minLabelWidth: Theme.sizeLg * 2
    readonly property bool labelShown: {
        if (text.length === 0)
            return false
        if (maxWidth <= 0 || iconName.length === 0)
            return true
        const room = maxWidth - labelPad * 2 - iconSpan
        return room >= Math.min(labelText.implicitWidth, minLabelWidth)
    }
    readonly property bool iconOnly: iconName.length > 0 && !labelShown
    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property real controlSize: PixelGrid.snapSize(
                                                compact ? Theme.sizeSm
                                                        : Theme.sizeMd,
                                                renderDpr)
    readonly property bool engaged: enabled && (hovered || down)
    readonly property bool raised: kind === "primary" || kind === "secondary"
                                   || kind === "danger"

    property color surfaceColor: {
        if (kind === "primary") {
            if (down)
                return Theme.accentPressed
            if (hovered)
                return Theme.accentHover
            return Theme.accent
        }
        if (kind === "secondary" || kind === "danger")
            return down ? Theme.raisedFillPressed
                        : hovered ? Theme.raisedFillHover : Theme.raisedFill
        if (kind === "selected")
            return down ? Theme.pressedOnInset : Theme.surfaceInset
        if (kind === "close") {
            if (down)
                return Theme.dangerPressed
            if (hovered)
                return Theme.danger
            return Theme.withAlpha(Theme.danger, 0)
        }
        if (down)
            return Theme.pressed
        if (hovered)
            return Theme.hover
        return Theme.withAlpha(Theme.hover, 0)
    }
    Behavior on surfaceColor { ColorAnimation { duration: Theme.durHover } }
    property real engagedMix: engaged ? 1 : 0
    Behavior on engagedMix { NumberAnimation { duration: Theme.durHover } }
    readonly property color restTopColor: kind === "primary" ? Theme.accentTop
                                          : kind === "secondary" || kind === "danger"
                                            ? Theme.raisedFillTop
                                          : surfaceColor
    readonly property color surfaceTopColor:
        engagedMix <= 0 ? restTopColor
        : engagedMix >= 1 ? surfaceColor
        : Theme.mix(restTopColor, surfaceColor, engagedMix)
    readonly property bool surfaceFillEnabled: surfaceColor.a > 0

    property color fg: {
        if (kind === "primary")
            return Theme.accentText
        if (kind === "danger")
            return Theme.danger
        if (kind === "close")
            return hovered || down ? Theme.dangerText : Theme.muted
        if (kind === "secondary" || kind === "selected")
            return Theme.text
        return engaged ? Theme.text : Theme.muted
    }
    Behavior on fg { ColorAnimation { duration: Theme.durHover } }

    implicitHeight: controlSize
    readonly property real labelPad: compact ? Theme.spaceMd : Theme.spaceMd + Theme.spaceSm
    readonly property real iconSpan: iconName.length > 0 ? iconSize + labelRow.spacing : 0
    readonly property real naturalWidth: text.length === 0
                                         ? controlSize
                                         : Math.max(controlSize, Math.ceil(iconSpan + labelText.implicitWidth)
                                                                 + labelPad * 2)
    implicitWidth: iconOnly ? controlSize
                            : Math.max(controlSize, Math.ceil(labelRow.implicitWidth) + labelPad * 2)

    height: controlSize
    width: iconOnly ? controlSize : implicitWidth

    Layout.fillWidth: false
    Layout.fillHeight: false
    Layout.preferredWidth: width
    Layout.preferredHeight: controlSize
    Layout.maximumWidth: iconOnly ? controlSize : 100000
    Layout.maximumHeight: controlSize
    Layout.minimumWidth: iconOnly ? controlSize : implicitWidth
    Layout.minimumHeight: controlSize
    Layout.alignment: Qt.AlignVCenter

    padding: 0
    leftPadding: 0
    rightPadding: 0
    topPadding: 0
    bottomPadding: 0
    focusPolicy: Qt.TabFocus

    opacity: control.enabled ? 1 : Theme.opacityDisabled
    Behavior on opacity { NumberAnimation { duration: Theme.durFast; easing.type: Easing.OutCubic } }

    scale: down && kind !== "close" ? Theme.pressScale : 1
    Behavior on scale {
        enabled: !Appearance.reduceMotion
        NumberAnimation {
            duration: control.down ? Theme.durFast : Theme.durMid
            easing.type: control.down ? Easing.OutCubic : Easing.OutBack
            easing.overshoot: 2.4
        }
    }

    Accessible.role: Accessible.Button
    Accessible.name: {
        if (control.tip.length > 0)
            return control.tip
        if (control.text.length > 0)
            return control.text
        if (control.iconName.length > 0)
            return control.iconName
        return qsTr("Button")
    }
    Accessible.onPressAction: control.clicked()

    contentItem: Item {
        Row {
            id: labelRow
            anchors.centerIn: parent
            spacing: Theme.spaceMd

            Icon {
                visible: control.iconName.length > 0
                anchors.verticalCenter: parent.verticalCenter
                name: control.iconName
                size: control.iconSize
                color: control.fg
                hovered: control.hovered
                pressed: control.down
                active: control.kind === "selected" || control.checked
                tinted: control.kind !== "primary" && control.kind !== "close"
            }

            UiText {
                id: labelText
                visible: control.labelShown
                anchors.verticalCenter: parent.verticalCenter
                width: control.maxWidth > 0
                       ? Math.max(0, Math.min(implicitWidth,
                                              control.maxWidth - control.labelPad * 2 - control.iconSpan))
                       : implicitWidth
                elide: Text.ElideRight
                text: control.text
                color: control.fg
                emphasis: control.kind === "primary" || control.kind === "selected"
                size: "md"
            }
        }
    }

    background: CrispSurface {
        devicePixelRatio: control.renderDpr
        radius: Theme.radiusSm
        elevation: control.raised ? "raised" : "none"
        focusRing: control.visualFocus
        strokeColor: control.visualFocus ? Theme.accent : Theme.buttonRim
        fillEnabled: control.surfaceFillEnabled
        fillTopColor: control.surfaceTopColor
        fillMiddleColor: control.surfaceColor
        fillBottomColor: control.surfaceColor
    }

    HoverTip {
        shown: control.hovered
        text: control.tip
    }
}
