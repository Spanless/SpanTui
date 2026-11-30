import QtQuick
import QtQuick.Controls
import SpanTui

AppPopup {
    id: root

    property var actions: []
    property Item _targetRow: null
    property Item _submenuRow: null
    property Item _pendingRow: null
    property var _pendingAction: null
    property bool _dismissingSubmenu: false

    function openAt(sourceItem, localX, localY, menuActions) {
        _closeSubmenu()
        actions = menuActions
        placeAt(sourceItem, localX, localY)
    }

    function _hasSubmenu(action) {
        // Not Array.isArray: nested model arrays arrive as QML sequence wrappers.
        return !!action && !!action.submenu && action.submenu.length > 0
    }

    function _openSubmenu(action, row) {
        hoverIntent.stop()
        if (submenu.opened && _submenuRow === row)
            return
        _dismissingSubmenu = false
        _submenuRow = row
        submenu.actions = Array.from(action.submenu)
        const overlay = Overlay.overlay
        const gap = root.padding
        const rightX = row.width + root.padding + gap
        const fitsRight = row.mapToItem(overlay, rightX, 0).x + submenu.implicitWidth
                          <= overlay.width - submenu.edgeMargin
        submenu.placeAt(row, fitsRight ? rightX : -(root.padding + gap + submenu.implicitWidth),
                        -submenu.padding)
    }

    function _closeSubmenu() {
        hoverIntent.stop()
        _pendingRow = null
        _pendingAction = null
        if (!submenu.visible)
            return
        _dismissingSubmenu = true
        submenu.close()
    }

    function _markTarget(item) {
        _clearTarget()
        let node = item
        while (node) {
            // Bracket lookup: intermediate ancestors may not declare menuTarget.
            if (node["menuTarget"] !== undefined) {
                node.menuTarget = true
                _targetRow = node
                return
            }
            node = node.parent
        }
    }

    function _clearTarget() {
        if (_targetRow)
            _targetRow.menuTarget = false
        _targetRow = null
    }

    onOpening: source => _markTarget(source)
    onPopupClosed: {
        _closeSubmenu()
        _clearTarget()
    }

    padding: Theme.spaceSm

    contentItem: ActionList {
        actions: root.actions
        revealed: root.visible
        onTriggered: (action, row) => {
            if (root._hasSubmenu(action) && !action.action) {
                root._openSubmenu(action, row)
                return
            }
            root.close()
            if (action && action.action)
                action.action()
        }
        onRowHovered: (action, row) => {
            if (row === root._submenuRow && submenu.opened) {
                hoverIntent.stop()
                return
            }
            root._pendingAction = action
            root._pendingRow = row
            hoverIntent.restart()
        }

        HoverHandler { id: menuHover }
    }

    readonly property Timer hoverIntentTimer: Timer {
        id: hoverIntent
        interval: Theme.durMid
        onTriggered: {
            const action = root._pendingAction
            const row = root._pendingRow
            if (root._hasSubmenu(action) && row)
                root._openSubmenu(action, row)
            else
                root._closeSubmenu()
        }
    }

    readonly property AppPopup submenuPopup: AppPopup {
        id: submenu

        property var actions: []

        padding: Theme.spaceSm

        onPopupClosed: {
            const dismissed = root._dismissingSubmenu
            root._dismissingSubmenu = false
            root._submenuRow = null
            if (!dismissed && !menuHover.hovered)
                root.close()
        }

        contentItem: ActionList {
            actions: submenu.actions
            revealed: submenu.visible
            onRowHovered: hoverIntent.stop()
            onTriggered: action => {
                root._closeSubmenu()
                root.close()
                if (action && action.action)
                    action.action()
            }
        }
    }
}
