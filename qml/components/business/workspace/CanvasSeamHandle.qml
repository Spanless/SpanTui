import QtQuick
import SpanTui

ResizeHandle {
    visualMode: ResizeHandle.GutterCenter
    restColor: Theme.withAlpha(hoverColor, 0)
    railVisible: true
}
