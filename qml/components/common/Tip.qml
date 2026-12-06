pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SpanTui

ToolTip {
    id: control

    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)

    property bool wrap: false
    property real maxTextWidth: 0
    property real minTextWidth: 0
    property int textVPad: Theme.spaceSm
    property real textLineHeight: 1.0

    x: parent ? (parent.width - width) / 2 : 0
    y: parent ? parent.height + 6 : 0

    delay: Theme.tipDelay
    timeout: Theme.tipTimeout
    margins: Theme.spaceMd
    padding: 0

    contentItem: Loader {
        active: control.visible
        sourceComponent: Component {
            Item {
                implicitWidth: tipText.width
                implicitHeight: tipText.height

                UiText {
                    id: tipText
                    text: control.text
                    size: "sm"
                    wrapMode: control.wrap ? Text.WordWrap : Text.NoWrap
                    width: {
                        if (!control.wrap)
                            return implicitWidth
                        const cap = control.maxTextWidth > 0 ? control.maxTextWidth : implicitWidth
                        const desired = Math.min(cap, Math.max(control.minTextWidth, implicitWidth))
                        const overlay = control.Overlay.overlay
                        const maxAllowed = overlay ? Math.max(0, overlay.width - control.margins * 2) : 0
                        return maxAllowed > 0 ? Math.min(desired, maxAllowed) : desired
                    }
                    lineHeight: control.textLineHeight
                    leftPadding: Theme.spaceMd
                    rightPadding: Theme.spaceMd
                    topPadding: control.textVPad
                    bottomPadding: control.textVPad
                }
            }
        }
    }

    background: Loader {
        active: control.visible
        sourceComponent: Component {
            PopupSurface {
                devicePixelRatio: control.renderDpr
                radius: Theme.radiusSm
            }
        }
    }

    enter: PopupEnter {}
    exit: PopupExit {}
}
