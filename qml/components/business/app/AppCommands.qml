import QtQuick
import SpanTui

QtObject {
    id: root

    required property var window

    readonly property var ids: ["app.newTerminal", "app.openFolder", "app.closeTile", "app.settings",
                                "app.toggleSidebar", "app.toggleSidePanel", "app.fullScreen"]

    function run(id: string): void {
        switch (id) {
        case "app.newTerminal":
            WorkspaceController.createSessionInBoundScope()
            break
        case "app.openFolder":
            root.window.projectFolderDialog.open()
            break
        case "app.closeTile":
            if (WorkspaceLayout.focusedTileId.length > 0)
                WorkspaceController.requestCloseTile(WorkspaceLayout.focusedTileId)
            break
        case "app.settings":
            root.window.page = "settings"
            break
        case "app.toggleSidebar":
            WorkspaceController.toggleSidePanel("left")
            break
        case "app.toggleSidePanel":
            WorkspaceController.toggleSidePanel("right")
            break
        case "app.fullScreen":
            if (root.window.visibility === Window.FullScreen)
                root.window.showNormal()
            else
                root.window.showFullScreen()
            break
        }
    }

    function edit(command: string): bool {
        const methods = {
            "save": ["saveDocument"],
            "copy": ["copySelection", "copy"],
            "cut": ["cut"],
            "paste": ["pasteClipboard", "paste"],
            "selectAll": ["selectAll"],
            "undo": ["undo"],
            "redo": ["redo"]
        }[command] || []
        for (let item = root.window.activeFocusItem; item; item = item.parent) {
            for (const name of methods) {
                if (typeof item[name] === "function") {
                    item[name]()
                    return true
                }
            }
        }
        return false
    }
}
