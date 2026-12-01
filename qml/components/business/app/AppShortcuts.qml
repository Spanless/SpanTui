import QtQml
import QtQuick
import SpanTui

Instantiator {
    id: root

    required property AppCommands commands

    model: root.commands.ids
    delegate: Shortcut {
        id: shortcut
        required property string modelData
        sequence: {
            const _ = Shortcuts.revision
            return Shortcuts.sequence(shortcut.modelData)
        }
        enabled: sequence.length > 0
        onActivated: root.commands.run(shortcut.modelData)
    }
}
