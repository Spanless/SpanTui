import QtQuick
import SpanTui

Transition {
    enabled: !Appearance.reduceMotion
    ParallelAnimation {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.durFast; easing.type: Easing.OutCubic }
        NumberAnimation { property: "scale"; from: 0.94; to: 1; duration: Theme.durMid; easing.type: Easing.BezierSpline; easing.bezierCurve: Theme.easeEmphasized }
    }
}
