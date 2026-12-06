import QtQuick
import SpanTui

Item {
    id: root

    property bool selected: false
    property bool expandable: false
    property bool menuTarget: false
    // Toggle on press: MouseArea drops the second click of a rapid double-click.
    property bool toggleOnPress: true
    property color categoryColor: "transparent"
    property int acceptedButtons: Qt.LeftButton | Qt.RightButton
    property bool hoverEnabled: true
    property int cursorShape: Qt.ArrowCursor
    readonly property bool hovered: mouse.containsMouse
    readonly property real renderDpr: PixelGrid.safeDpr(Screen.devicePixelRatio)
    readonly property real hairline: PixelGrid.hairline(renderDpr)
    property alias mouseArea: mouse

    readonly property var hostView: ListView.view
    property int rowHeight: (hostView && hostView.itemHeight) || Theme.sizeMd
    readonly property int contentPadX: (hostView && hostView.itemPadX) || Theme.spaceMd
    readonly property int contentGap: Theme.spaceSm
    readonly property int contentIcon: Theme.iconMd

    signal clicked(var mouse)
    signal doubleClicked(var mouse)
    signal pressed(var mouse)
    signal toggled()

    height: rowHeight
    implicitHeight: rowHeight

    CrispSurface {
        id: rowSurface
        anchors.fill: parent
        anchors.leftMargin: Theme.spaceSm
        anchors.rightMargin: Theme.spaceSm
        anchors.topMargin: root.hairline
        anchors.bottomMargin: root.hairline
        devicePixelRatio: root.renderDpr
        radius: Theme.radiusSm
        fillEnabled: mouse.pressed || root.selected || root.hovered
                     || root.categoryColor.a > 0
        fillTopColor: {
            if (!fillEnabled)
                return "transparent"
            if (mouse.pressed)
                return root.selected ? Theme.selectionPressed : Theme.pressed
            if (root.selected)
                return root.hovered ? Theme.selectionHover : Theme.selection
            if (root.hovered)
                return Theme.hover
            return Theme.mix(Theme.surfaceRaised, root.categoryColor, 0.4)
        }
        fillMiddleColor: fillTopColor
        fillBottomColor: fillTopColor
        strokeEnabled: root.menuTarget
        strokeColor: Theme.accent
        strokeWidthPx: Math.max(1, Math.round(root.renderDpr))
        shadowEnabled: false
        opacity: rowSurface.fillEnabled || root.menuTarget ? 1 : 0
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        acceptedButtons: root.acceptedButtons
        hoverEnabled: root.hoverEnabled
        cursorShape: root.cursorShape
        onPressed: mouse => {
            root.pressed(mouse)
            if (root.expandable && root.toggleOnPress
                && mouse.button === Qt.LeftButton) {
                root.toggled()
            }
        }
        onClicked: mouse => root.clicked(mouse)
        onDoubleClicked: mouse => root.doubleClicked(mouse)
    }

    // Declared after MouseArea so child handlers (e.g. TreeChevron) stay above it.
    default property alias content: body.data
    Item {
        id: body
        anchors.fill: parent
        anchors.leftMargin: root.contentPadX
        anchors.rightMargin: root.contentPadX
    }

}
