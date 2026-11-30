import QtQuick

Item {
    id: root

    default property alias content: root.data
    property int span: 24
    property bool hug: false

    onSpanChanged: if (parent && parent.relayout)
                       parent.relayout()
    onHugChanged: if (parent && parent.relayout)
                      parent.relayout()
    onVisibleChanged: if (parent && parent.relayout)
                          parent.relayout()
    onImplicitWidthChanged: if (hug && parent && parent.relayout)
                                parent.relayout()
    onImplicitHeightChanged: if (parent && parent.relayout)
                                 parent.relayout()

    implicitWidth: {
        if (!hug)
            return 0
        var w = 0
        for (var i = 0; i < children.length; ++i) {
            var c = children[i]
            if (c && c.visible !== false)
                w = Math.max(w, c.implicitWidth || 0)
        }
        return w
    }
    implicitHeight: {
        var h = 0
        for (var i = 0; i < children.length; ++i) {
            var c = children[i]
            if (c && c.visible !== false)
                h = Math.max(h, c.implicitHeight || 0)
        }
        return h
    }

    // Never bind cell height to GridRow: row centers cells via y to prevent height loops.
    height: implicitHeight
}
