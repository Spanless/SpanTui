import QtQuick
import SpanTui

Item {
    id: root

    property bool active: true
    property string icon: ""
    property color iconColor: Theme.muted
    property string title: ""
    property string subtitle: ""
    property string actionText: ""
    property string actionIcon: ""

    signal actionTriggered()

    property real entrance: 1
    readonly property real staggerShift: 0.15
    readonly property real staggerSpan: 0.55
    readonly property real iconRestScale: 0.88

    function blockEnter(i) {
        const t = Math.max(0, Math.min(1, (entrance - i * staggerShift) / staggerSpan))
        return 1 - Math.pow(1 - t, 3)
    }

    function _playEntrance() {
        if (!active || Appearance.reduceMotion) {
            entranceAnim.stop()
            entrance = 1
            return
        }
        entranceAnim.restart()
    }

    onActiveChanged: _playEntrance()
    Component.onCompleted: _playEntrance()

    NumberAnimation {
        id: entranceAnim
        target: root
        property: "entrance"
        from: 0
        to: 1
        duration: Theme.durSlow
    }

    visible: active
    opacity: active ? Theme.fadeLg : 0
    Behavior on opacity {
        enabled: !Appearance.reduceMotion
        NumberAnimation { duration: Theme.durMid; easing.type: Easing.OutCubic }
    }

    implicitHeight: content.implicitHeight + Theme.spaceLg * 2

    Column {
        id: content
        anchors.centerIn: parent
        width: Math.min(parent.width - Theme.spaceLg * 2, Theme.emptyContentW)
        spacing: Theme.spaceMd

        Icon {
            anchors.horizontalCenter: parent.horizontalCenter
            visible: root.icon.length > 0
            name: root.icon
            size: Theme.iconLg
            color: root.iconColor
            opacity: Theme.fadeMd * root.blockEnter(0)
            scale: root.iconRestScale + (1 - root.iconRestScale) * root.blockEnter(0)
            transform: Translate { y: (1 - root.blockEnter(0)) * Theme.spaceSm }
        }

        UiText {
            width: parent.width
            visible: root.title.length > 0
            horizontalAlignment: Text.AlignHCenter
            text: root.title
            size: "lg"
            wrapMode: Text.WordWrap
            opacity: root.blockEnter(1)
            transform: Translate { y: (1 - root.blockEnter(1)) * Theme.spaceSm }
        }

        UiText {
            width: parent.width
            visible: root.subtitle.length > 0
            horizontalAlignment: Text.AlignHCenter
            text: root.subtitle
            size: "sm"
            tone: "muted"
            wrapMode: Text.WordWrap
            opacity: root.blockEnter(2)
            transform: Translate { y: (1 - root.blockEnter(2)) * Theme.spaceSm }
        }

        Item {
            anchors.horizontalCenter: parent.horizontalCenter
            visible: root.actionText.length > 0
            width: actionButton.width
            height: actionButton.height
            opacity: root.blockEnter(3)
            transform: Translate { y: (1 - root.blockEnter(3)) * Theme.spaceSm }

            ChromeButton {
                id: actionButton
                iconName: root.actionIcon
                text: root.actionText
                onClicked: root.actionTriggered()
            }
        }
    }
}
