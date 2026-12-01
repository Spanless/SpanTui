import QtQuick
import QtQuick.Controls
import SpanTui

Flickable {
    id: control
    property real wheelLineExtent: Theme.sizeSm
    property real scrollBarEndInset: Theme.scrollPad

    acceptedButtons: ScrollPolicy.acceptedButtons
    boundsBehavior: ScrollPolicy.boundsBehavior
    boundsMovement: ScrollPolicy.boundsMovement

    DesktopWheelHandler {
        parent: control
        viewport: control
        lineExtent: control.wheelLineExtent
        wheelScrollLines: Appearance.wheelScrollLines
    }

    ScrollBar.vertical: SlimScrollBar {
        id: vBar
        endInset: control.scrollBarEndInset
        endReserve: hBar.visible ? hBar.height : 0
    }
    ScrollBar.horizontal: SlimScrollBar {
        id: hBar
        endInset: control.scrollBarEndInset
        endReserve: vBar.visible ? vBar.width : 0
    }
}
