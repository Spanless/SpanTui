import QtQuick
import QtQuick.Layouts
import SpanTui

Item {
    id: root

    property string title: ""
    property string titleTone: "default"
    property real leadingInset: 0
    property real trailingInset: 0
    readonly property alias interactiveContent: headerRow

    property bool dragEnabled: false
    readonly property bool dragging: dragHandler.active
    readonly property bool hovered: headerMouse.containsMouse
    readonly property real dragStartDistance: Theme.spaceSm + Theme.thumbInset

    property alias leading: leadingHost.data
    default property alias actions: actionHost.data

    signal pressed()
    signal dragStarted(point scenePos, point pressScenePos)
    signal dragMoved(point scenePos)
    signal dragReleased(point scenePos)
    signal dragCanceled()

    implicitHeight: Theme.paneHeaderH

    Component.onDestruction: dragHandler.cancelGesture()

    MouseArea {
        id: headerMouse
        anchors.fill: parent
        z: Theme.zBelow
        hoverEnabled: true
        onPressed: root.pressed()
    }

    // On the header itself (not a child) so it passively watches presses that tabs and buttons accept,
    // and takes the pointer over once it travels past the threshold.
    DragHandler {
        id: dragHandler
        property bool live: false

        function cancelGesture(): void {
            if (!live)
                return
            live = false
            root.dragCanceled()
        }

        target: null
        enabled: root.dragEnabled
        acceptedButtons: Qt.LeftButton
        dragThreshold: root.dragStartDistance
        cursorShape: Qt.ClosedHandCursor

        onActiveChanged: {
            if (active) {
                live = true
                root.dragStarted(centroid.scenePosition, centroid.scenePressPosition)
            } else if (live) {
                Qt.callLater(() => {
                    if (!dragHandler.active)
                        dragHandler.cancelGesture()
                })
            }
        }
        onCentroidChanged: {
            if (active && live)
                root.dragMoved(centroid.scenePosition)
        }
        onGrabChanged: (transition, point) => {
            if (!live || (transition !== PointerDevice.UngrabExclusive
                          && transition !== PointerDevice.CancelGrabExclusive))
                return
            if (transition === PointerDevice.UngrabExclusive && point.state === EventPoint.Released) {
                live = false
                root.dragReleased(point.scenePosition)
            } else {
                cancelGesture()
            }
        }
    }

    RowLayout {
        id: headerRow
        anchors.fill: parent
        anchors.leftMargin: Theme.spaceMd + root.leadingInset
        anchors.rightMargin: Theme.spaceMd + root.trailingInset
        spacing: Theme.spaceSm

        Item {
            id: leadingHost
            Layout.fillWidth: true
            Layout.fillHeight: true

            UiText {
                anchors.fill: parent
                visible: root.title.length > 0
                text: root.title
                size: "md"
                tone: root.titleTone
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }
        }

        Row {
            id: actionHost
            spacing: Theme.spaceSm
            Layout.alignment: Qt.AlignVCenter
        }
    }
}
