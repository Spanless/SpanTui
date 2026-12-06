import QtQuick
import QtQuick.Controls
import SpanTui

ApplicationWindow {
    id: window

    width: 960  // style-ok: window default geometry
    height: 620  // style-ok: window default geometry
    minimumWidth: 480  // style-ok: window default geometry
    minimumHeight: 300  // style-ok: window default geometry
    visible: true
    title: (Qt.application.displayName
            ? (Qt.application.displayName + " Terminal")
            : qsTr("SpanTui Terminal"))
    color: Theme.surfaceBase
    font: Appearance.uiFont(Appearance.uiFontSize, Appearance.fontRevision)

    function syncAnimationPolicy(): void {
        Theme.animateColors = window.visible && !Appearance.reduceMotion
                              && !(WindowTransition && WindowTransition.active)
    }

    onVisibleChanged: syncAnimationPolicy()

    Connections {
        target: Appearance
        function onReduceMotionChanged(): void { window.syncAnimationPolicy() }
    }

    Connections {
        target: WindowTransition
        function onPhaseChanged(): void { window.syncAnimationPolicy() }
    }

    TerminalSurface {
        id: surface
        anchors.fill: parent
        color: Theme.terminalBackdrop
        backgroundEnabled: true
        contentLifecycle: WindowTransition && WindowTransition.active ? 1 : 0
    }

    Component.onCompleted: {
        window.syncAnimationPolicy()
        surface.focusTerminal()
    }
}
