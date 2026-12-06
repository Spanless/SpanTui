import QtQuick
import QtQuick.Controls
import SpanTui

// Do not clip: PopupSurface draws its shadow and anti-aliased rim outside bounds.
AnchorPanel {
    id: root
    required property GitRepository repository

    readonly property real maxHeight: Math.min(
        Theme.dialogMd, parent ? parent.height - Theme.spaceLg * 2 : Theme.dialogMd)

    width: PixelGrid.snapSize(Theme.dialogMd, renderDpr)
    height: PixelGrid.snapSize(Math.min(refsTree.implicitHeight, maxHeight), renderDpr)
    padding: 0
    autoSizeToContent: false

    onOpening: {
        refsTree.clearFilterAndFocus()
        refsTree.ensureFresh()
        Qt.callLater(function() { refsTree.clearFilterAndFocus() })
        if (root.repository)
            root.repository.probeWorktreeChanges()
    }

    contentItem: Item {
        GitRefsTree {
            id: refsTree
            repository: root.repository
            anchors.fill: parent
            onDismissRequested: root.close()
        }
    }
}
