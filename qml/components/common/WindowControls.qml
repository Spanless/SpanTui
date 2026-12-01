import QtQuick
import QtQuick.Layouts
import SpanTui

// Keep HTCLIENT (no HTMAXBUTTON) so Win11 Snap Layouts flyout does not steal maximize.
Row {
    id: root
    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    height: Theme.sizeMd
    spacing: PixelGrid.snapSize(2, renderDpr)

    readonly property bool hovered: minimizeButton.hovered
                                    || maximizeButton.hovered
                                    || closeButton.hovered

    ChromeButton {
        id: minimizeButton
        size: "md"
        kind: "ghost"
        iconName: "chrome-minimize"
        onClicked: WindowChrome.minimize()
    }

    ChromeButton {
        id: maximizeButton
        size: "md"
        kind: "ghost"
        iconName: WindowChrome.maximized ? "chrome-restore" : "chrome-maximize"
        onClicked: WindowChrome.toggleMaximize()
    }

    ChromeButton {
        id: closeButton
        size: "md"
        kind: "close"
        iconName: "x"
        onClicked: WindowChrome.requestClose()
    }

    Component.onCompleted: {
        WindowChrome.addInteractiveItem(minimizeButton)
        WindowChrome.addInteractiveItem(maximizeButton)
        WindowChrome.addInteractiveItem(closeButton)
    }
}
