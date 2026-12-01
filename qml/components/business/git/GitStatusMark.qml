import QtQuick
import SpanTui

UiText {
    property string status: ""
    readonly property string letter: {
        if (status.length === 0 || status === "ignored") return ""
        if (status === "conflict") return "!"
        if (status === "added") return "A"
        if (status === "deleted") return "D"
        if (status === "renamed") return "R"
        if (status === "copied") return "C"
        return "M"
    }

    text: letter
    visible: letter.length > 0
    color: Theme.gitStatusColor(status)
    size: "sm"
}
