import QtQuick
import QtQuick.Controls
import SpanTui

ScrollView {
    id: control
    property real wheelLineExtent: Theme.sizeSm
    property real scrollBarEndInset: Theme.scrollPad

    wheelEnabled: false

    padding: Theme.scrollPad

    Binding {
        target: control.contentItem
        property: "acceptedButtons"
        value: ScrollPolicy.acceptedButtons
        when: control.contentItem !== null
    }
    Binding {
        target: control.contentItem
        property: "boundsBehavior"
        value: ScrollPolicy.boundsBehavior
        when: control.contentItem !== null
    }
    Binding {
        target: control.contentItem
        property: "boundsMovement"
        value: ScrollPolicy.boundsMovement
        when: control.contentItem !== null
    }

    DesktopWheelHandler {
        parent: control
        viewport: control.contentItem
        lineExtent: control.wheelLineExtent
        wheelScrollLines: Appearance.wheelScrollLines
    }

    ScrollBar.vertical: SlimScrollBar {
        id: vBar
        parent: control
        viewport: control.contentItem
        x: control.mirrored ? 0 : control.width - width
        height: control.height
        endInset: control.scrollBarEndInset
        endReserve: hBar.visible ? hBar.height : 0
    }
    ScrollBar.horizontal: SlimScrollBar {
        id: hBar
        parent: control
        viewport: control.contentItem
        y: control.height - height
        width: control.width
        endInset: control.scrollBarEndInset
        endReserve: vBar.visible ? vBar.width : 0
    }
}
