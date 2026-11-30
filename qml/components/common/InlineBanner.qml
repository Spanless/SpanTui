import QtQuick
import QtQuick.Layouts
import SpanTui

CrispSurface {
    id: root

    property bool active: false
    property string tone: "danger"
    property string text: ""
    property bool showIcon: true
    property string textSize: "md"
    property bool inset: false
    property bool dismissible: false
    property string actionText: ""
    property string secondaryActionText: ""

    signal dismissed()
    signal actionTriggered()
    signal secondaryActionTriggered()

    readonly property color fillColor: tone === "warning"
        ? Theme.warningSoft
        : tone === "info" ? Theme.accentSoft : Theme.dangerSoft
    readonly property string textTone: tone === "info" ? "accent" : tone
    readonly property bool reduceMotion: Appearance.reduceMotion

    implicitHeight: active ? Theme.sizeMd : 0
    clip: true
    visible: opacity > 0
    opacity: active ? 1 : 0
    radius: inset ? Theme.radiusMd : 0
    devicePixelRatio: PixelGrid.safeDpr(Screen.devicePixelRatio)
    fillTopColor: fillColor
    fillMiddleColor: fillColor
    fillBottomColor: fillColor
    strokeEnabled: false
    Layout.leftMargin: inset ? Theme.spaceMd : 0
    Layout.rightMargin: inset ? Theme.spaceMd : 0

    Behavior on implicitHeight {
        enabled: !root.reduceMotion
        NumberAnimation { duration: Theme.durMid; easing.type: Easing.OutCubic }
    }
    Behavior on opacity {
        enabled: !root.reduceMotion
        NumberAnimation { duration: Theme.durMid }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.spaceMd
        anchors.rightMargin: Theme.spaceSm
        spacing: Theme.spaceMd

        StatusIcon {
            visible: root.showIcon
            kind: root.tone === "danger" ? "error" : root.tone
            size: Theme.iconSm
        }
        UiText {
            Layout.fillWidth: true
            text: root.text
            size: root.textSize
            tone: root.textTone
            elide: Text.ElideRight
        }
        ChromeButton {
            visible: root.secondaryActionText.length > 0
            text: root.secondaryActionText
            kind: "ghost"
            size: "sm"
            onClicked: root.secondaryActionTriggered()
        }
        ChromeButton {
            visible: root.actionText.length > 0
            text: root.actionText
            size: "sm"
            onClicked: root.actionTriggered()
        }
        ChromeButton {
            visible: root.dismissible
            kind: "ghost"
            iconName: "x"
            size: "sm"
            tip: qsTr("Dismiss")
            onClicked: root.dismissed()
        }
    }
}
