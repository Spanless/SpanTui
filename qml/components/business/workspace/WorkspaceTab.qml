pragma ComponentBehavior: Bound

import QtQuick
import SpanTui

Item {
    id: root

    property string text: ""
    property string tip: ""
    property bool active: false
    property bool paneFocused: false
    property bool missing: false
    property string gitStatus: ""
    property bool isDiff: false
    property string diffBadge: ""
    property bool diffBadgeMonospace: false
    property bool unsaved: false
    property bool externalConflict: false
    property bool closeEnabled: true
    property bool middleClickCloses: true
    property string closeTip: qsTr("Close")

    signal activated()
    signal closeRequested()
    signal contextMenuRequested(var source, real x, real y)

    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property real inset: Theme.spaceMd
    readonly property real slotSize: Theme.iconSm
    readonly property real closeIconSize: Theme.iconSm - Theme.spaceSm
    readonly property real statusDotSize: PixelGrid.snapSize(Theme.spaceSm + 2, renderDpr)
    readonly property real maxLabelWidth: Theme.dialogSm / 2
    readonly property real labelWidth: Math.min(Math.ceil(label.implicitWidth), maxLabelWidth)
    readonly property bool badgeShown: isDiff && diffBadge.length > 0
    readonly property real badgeWidth: badgeShown
        ? (diffBadgeMonospace ? Math.ceil(diffMonoBadge.implicitWidth) : Math.ceil(diffUiBadge.implicitWidth))
        : 0
    readonly property bool dotShown: unsaved || externalConflict
    readonly property bool trailingSlot: closeEnabled || dotShown

    readonly property bool hovered: tabMouse.containsMouse || closeMouse.containsMouse
    readonly property bool closeShown: closeEnabled
                                       && (hovered || activeFocus || (active && !dotShown))
    readonly property bool tinted: missing || gitStatus.length > 0
    readonly property color inkColor: missing ? Theme.gitDeleted
                                    : tinted ? Theme.gitStatusColor(gitStatus)
                                    : active || hovered ? Theme.text : Theme.muted
    readonly property bool struckOut: missing || gitStatus === "deleted"

    implicitWidth: inset + Theme.iconSm + Theme.spaceSm + labelWidth
                   + (badgeShown ? Theme.spaceSm + badgeWidth : 0)
                   + (statusMark.visible ? Theme.spaceSm + statusMark.implicitWidth : 0)
                   + (trailingSlot ? Theme.spaceSm + slotSize : 0) + inset
    width: implicitWidth
    activeFocusOnTab: true

    Keys.onReturnPressed: root.activated()
    Keys.onEnterPressed: root.activated()
    Keys.onSpacePressed: root.activated()

    property color fillColor: root.active
                              ? (root.paneFocused ? Theme.surfaceBase
                                                  : Theme.mix(Theme.surfaceRaised, Theme.surfaceBase, 0.65))
                            : tabMouse.pressed ? Theme.pressed
                            : root.hovered ? Theme.hover
                            : Theme.withAlpha(Theme.hover, 0)
    Behavior on fillColor { ColorAnimation { duration: Theme.durHover } }

    Rectangle {
        anchors.fill: parent
        color: root.fillColor
    }

    CrispSurface {
        anchors.fill: parent
        visible: root.activeFocus
        devicePixelRatio: root.renderDpr
        radius: 0
        elevation: "none"
        fillEnabled: false
        strokeEnabled: true
        strokeColor: Theme.accent
        focusRing: true
    }

    Item {
        id: typeIcon
        x: root.inset
        anchors.verticalCenter: parent.verticalCenter
        width: Theme.iconSm
        height: Theme.iconSm

        FileIcon {
            anchors.centerIn: parent
            visible: !root.isDiff
            fileName: root.text
            size: Theme.iconSm
            color: root.inkColor
        }

        Icon {
            anchors.centerIn: parent
            visible: root.isDiff
            name: "diff-split"
            size: Theme.iconSm
            color: root.inkColor
        }
    }

    UiText {
        id: label
        anchors.left: typeIcon.right
        anchors.leftMargin: Theme.spaceSm
        anchors.verticalCenter: parent.verticalCenter
        width: root.labelWidth
        size: "md"
        text: root.text
        color: root.inkColor
        emphasis: root.active && root.paneFocused
        Behavior on color { ColorAnimation { duration: Theme.durHover } }
        font.strikeout: root.struckOut
        elide: Text.ElideMiddle
        maximumLineCount: 1
        wrapMode: Text.NoWrap
    }

    MonoText {
        id: diffMonoBadge
        visible: root.badgeShown && root.diffBadgeMonospace
        anchors.left: label.right
        anchors.leftMargin: Theme.spaceSm
        anchors.verticalCenter: parent.verticalCenter
        text: root.diffBadge
        px: Theme.uiSm
        color: Theme.muted
    }

    UiText {
        id: diffUiBadge
        visible: root.badgeShown && !root.diffBadgeMonospace
        anchors.left: label.right
        anchors.leftMargin: Theme.spaceSm
        anchors.verticalCenter: parent.verticalCenter
        text: root.diffBadge
        size: "sm"
        tone: "muted"
    }

    GitStatusMark {
        id: statusMark
        anchors.left: label.right
        anchors.leftMargin: Theme.spaceSm
        anchors.verticalCenter: parent.verticalCenter
        status: root.isDiff ? "" : root.gitStatus
    }

    Item {
        id: trailing
        visible: root.trailingSlot
        anchors.left: diffMonoBadge.visible ? diffMonoBadge.right
                    : diffUiBadge.visible ? diffUiBadge.right
                    : statusMark.visible ? statusMark.right
                    : label.right
        anchors.leftMargin: Theme.spaceSm
        anchors.verticalCenter: parent.verticalCenter
        width: root.slotSize
        height: root.slotSize

        CrispSurface {
            anchors.centerIn: parent
            visible: root.dotShown && !root.closeShown
            width: root.statusDotSize
            height: root.statusDotSize
            devicePixelRatio: root.renderDpr
            radius: height / 2
            fillTopColor: root.externalConflict ? Theme.warning : Theme.text
            fillMiddleColor: fillTopColor
            fillBottomColor: fillTopColor
            strokeEnabled: false
        }

        CrispSurface {
            anchors.fill: parent
            visible: root.closeShown && closeMouse.containsMouse
            devicePixelRatio: root.renderDpr
            radius: Theme.radiusSm
            elevation: "none"
            fillTopColor: closeMouse.pressed ? Theme.pressed : Theme.hover
            fillMiddleColor: fillTopColor
            fillBottomColor: fillTopColor
            strokeEnabled: false
        }

        Icon {
            anchors.centerIn: parent
            visible: root.closeShown
            name: "x"
            size: root.closeIconSize
            color: closeMouse.containsMouse ? Theme.text : Theme.muted
        }
    }

    PixelLine {
        vertical: true
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: implicitWidth
        devicePixelRatio: root.renderDpr
        lineColor: Theme.border
    }

    MouseArea {
        id: tabMouse
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
        cursorShape: Qt.PointingHandCursor
        onClicked: mouse => {
            if (mouse.button === Qt.MiddleButton && root.middleClickCloses) {
                root.closeRequested()
                return
            }
            if (mouse.button === Qt.RightButton) {
                root.contextMenuRequested(root, mouse.x, mouse.y)
                return
            }
            root.activated()
        }
    }

    MouseArea {
        id: closeMouse
        x: trailing.x
        y: trailing.y
        width: trailing.width
        height: trailing.height
        enabled: root.closeShown
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton
        cursorShape: Qt.PointingHandCursor
        onClicked: root.closeRequested()
    }

    Tip {
        visible: root.closeShown && closeMouse.containsMouse
        text: root.closeTip
    }
    Tip {
        visible: root.tip.length > 0 && tabMouse.containsMouse && !closeMouse.containsMouse
        text: root.tip
    }
}
