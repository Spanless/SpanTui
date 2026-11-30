import QtQuick
import SpanTui

Transition {
    enabled: !Appearance.reduceMotion
    ParallelAnimation {
        NumberAnimation { property: "opacity"; to: 0; duration: Theme.durFast; easing.type: Easing.OutCubic }
        NumberAnimation { property: "scale"; to: 0.97; duration: Theme.durFast; easing.type: Easing.OutCubic }
    }
}
