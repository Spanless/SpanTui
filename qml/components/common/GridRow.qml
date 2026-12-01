import QtQuick
import SpanTui

// Named GridRow (not Row) to avoid shadowing QtQuick.Row in import SpanTui.
Item {
    id: root

    default property alias content: root.data
    property int gutter: Theme.spaceMd
    property int columns: 24

    implicitHeight: {
        var h = 0
        for (var i = 0; i < children.length; ++i) {
            var c = children[i]
            if (c && c.visible !== false)
                h = Math.max(h, c.implicitHeight || 0)
        }
        return h
    }

    function relayout() {
        var cells = []
        var hugTotal = 0
        for (var i = 0; i < children.length; ++i) {
            var c = children[i]
            if (c && c.visible !== false) {
                cells.push(c)
                if (c.hug)
                    hugTotal += c.implicitWidth
            }
        }
        if (cells.length === 0)
            return
        var avail = Math.max(0, width - (cells.length - 1) * gutter - hugTotal)
        var x = 0
        for (var j = 0; j < cells.length; ++j) {
            var cell = cells[j]
            var w = cell.hug ? cell.implicitWidth
                             : Math.max(0, Math.round(
                                    avail * (cell.span !== undefined
                                             ? cell.span : columns)
                                    / columns))
            cell.x = Math.round(x)
            cell.y = Math.max(0, Math.round((height - cell.implicitHeight) / 2))
            cell.width = w
            x = cell.x + w + gutter
        }
    }

    onWidthChanged: relayout()
    onHeightChanged: relayout()
    onChildrenChanged: relayout()
    Component.onCompleted: relayout()
}
