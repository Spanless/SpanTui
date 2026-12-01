import QtQuick
import SpanTui

AppPopup {
    id: root

    default property alias panelBody: bodySlot.data

    padding: Theme.spaceMd

    contentItem: Item {
        id: bodySlot
        implicitWidth: childrenRect.width
        implicitHeight: childrenRect.height
    }
}
