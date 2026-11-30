import QtQuick
import SpanTui

RenderText {
    property int px: Theme.editorFontSize
    font: Appearance.editorFont(px, Appearance.fontRevision)
}
