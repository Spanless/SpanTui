pragma Singleton
import QtQuick

// Qt's CloseOnPressOutside fires on every flagged popup at once; only the top entry
// carries it so one outside click dismisses one layer.
QtObject {
    id: root

    readonly property var top: _stack.length ? _stack[_stack.length - 1] : null
    property var _stack: []

    function push(popup) {
        if (_stack.indexOf(popup) >= 0)
            return
        _stack = _stack.concat(popup)
    }

    function remove(popup) {
        if (_stack.indexOf(popup) < 0)
            return
        _stack = _stack.filter(entry => entry !== popup)
    }
}
