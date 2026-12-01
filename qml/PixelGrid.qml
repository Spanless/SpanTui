pragma Singleton

import QtQuick

// Caller supplies DPR: a process-global DPR breaks when moving across monitors.
QtObject {
    function safeDpr(value) {
        return Math.max(1, Number.isFinite(value) ? value : 1)
    }

    function hairline(dpr) {
        return 1 / safeDpr(dpr)
    }

    function snap(value, dpr) {
        const scale = safeDpr(dpr)
        return Math.round(value * scale) / scale
    }

    function snapSize(value, dpr) {
        return Math.max(0, snap(value, dpr))
    }
}
