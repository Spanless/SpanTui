pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import SpanTui

AppPopup {
    id: root

    property string activeSection: "general"
    property bool _visitedGeneral: false
    property bool _visitedInterface: false
    property bool _visitedTerminal: false
    property bool _visitedColors: false
    property bool _visitedShortcuts: false
    property bool _visitedRemote: false
    property bool _visitedEnvironment: false
    property bool _visitedDeveloper: false
    readonly property bool colorEditorOpen: Boolean(colorSchemesLoader.item && colorSchemesLoader.item.editorOpen)

    readonly property int sheetW: 800
    readonly property int sheetH: 720
    readonly property int contentW: 860

    function _latchSection(key: string): void {
        if (key === "general")
            _visitedGeneral = true
        else if (key === "interface")
            _visitedInterface = true
        else if (key === "terminal")
            _visitedTerminal = true
        else if (key === "colors")
            _visitedColors = true
        else if (key === "shortcuts")
            _visitedShortcuts = true
        else if (key === "remote")
            _visitedRemote = true
        else if (key === "environment")
            _visitedEnvironment = true
        else if (key === "developer")
            _visitedDeveloper = true
    }

    anchors.centerIn: Overlay.overlay
    width: Overlay.overlay
           ? Math.min(sheetW, Overlay.overlay.width - Theme.spaceLg * 2)
           : sheetW
    height: Overlay.overlay
            ? Math.min(sheetH, Overlay.overlay.height - Theme.spaceLg * 2)
            : sheetH
    padding: Theme.spaceLg
    modal: true
    dimmed: true
    closeOnEscape: !root.colorEditorOpen

    Shortcut {
        sequence: "Escape"
        enabled: root.colorEditorOpen
        onActivated: if (colorSchemesLoader.item) colorSchemesLoader.item.closeEditor()
    }

    Component.onCompleted: _latchSection(activeSection)
    onActiveSectionChanged: {
        sectionView.contentItem.contentY = 0
        _latchSection(activeSection)
    }
    onColorEditorOpenChanged: sectionView.contentItem.contentY = 0

    contentItem: ColumnLayout {
        spacing: Theme.spaceLg

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceMd

            Column {
                Layout.fillWidth: true
                spacing: Theme.spaceSm

                UiText {
                    width: parent.width
                    text: qsTr("Settings")
                    size: "lg"
                    elide: Text.ElideRight
                }

                UiText {
                    width: parent.width
                    text: root.colorEditorOpen
                          ? qsTr("Color scheme editor")
                          : root.activeSection === "colors"
                            ? qsTr("Workspace and terminal color schemes")
                            : root.activeSection === "interface"
                              ? qsTr("Typography, text clarity, and font sizing")
                              : root.activeSection === "terminal"
                                ? qsTr("Terminal display, cursor, and execution")
                                : root.activeSection === "shortcuts"
                                  ? qsTr("Keyboard shortcuts for terminal, files, and Git")
                                  : root.activeSection === "remote"
                                    ? qsTr("SSH prompts and Tailscale devices")
                                    : root.activeSection === "environment"
                                      ? qsTr("External tools SpanTui depends on")
                                      : root.activeSection === "developer"
                                        ? qsTr("Developer tools such as updates from local builds")
                                        : qsTr("Display language, appearance, and system preferences")
                    tone: "muted"
                    size: "sm"
                    elide: Text.ElideRight
                }
            }

            ChromeButton {
                kind: "ghost"
                iconName: "x"
                tip: root.colorEditorOpen ? qsTr("Back to settings")
                                          : qsTr("Close settings")
                onClicked: {
                    if (root.colorEditorOpen && colorSchemesLoader.item)
                        colorSchemesLoader.item.closeEditor()
                    else
                        root.close()
                }
            }
        }

        PixelLine {
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
            lineColor: Theme.border
            opacity: Theme.fadeMd
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            Item {
                Layout.preferredWidth: PixelGrid.snapSize(Theme.sizeLg * 5,
                                                        root.renderDpr)
                Layout.fillHeight: true
                visible: !root.colorEditorOpen

                DesktopListView {
                    id: sectionList
                    anchors.fill: parent
                    anchors.rightMargin: Theme.spaceMd
                    clip: true
                    spacing: Theme.spaceSm
                    model: [
                        { key: "general",   icon: "sliders",   text: qsTr("General") },
                        { key: "interface", icon: "layout",    text: qsTr("Interface") },
                        { key: "terminal",  icon: "terminal",  text: qsTr("Terminal") },
                        { key: "colors",    icon: "palette",   text: qsTr("Colors") },
                        { key: "shortcuts", icon: "keyboard",  text: qsTr("Shortcuts") },
                        { key: "remote",    icon: "server",    text: qsTr("Remote") },
                        { key: "environment", icon: "cpu",     text: qsTr("Environment") },
                        { key: "developer", icon: "code",      text: qsTr("Developer") }
                    ]
                    delegate: NavRow {
                        required property var modelData
                        width: ListView.view.width
                        icon: modelData.icon
                        label: modelData.text
                        selected: modelData.key === root.activeSection
                        onClicked: root.activeSection = modelData.key
                    }
                }
            }

            PixelLine {
                Layout.fillHeight: true
                Layout.preferredWidth: implicitWidth
                vertical: true
                lineColor: Theme.border
                visible: !root.colorEditorOpen
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.leftMargin: root.colorEditorOpen ? 0 : Theme.spaceLg

                DesktopScrollView {
                    id: sectionView
                    anchors.fill: parent
                    anchors.rightMargin: -Theme.spaceLg
                    clip: true
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                    ColumnLayout {
                        width: Math.min(sectionView.availableWidth - Theme.spaceLg,
                                        root.contentW)
                        spacing: Theme.spaceLg

                        Loader {
                            id: colorSchemesLoader
                            Layout.fillWidth: true
                            visible: root.activeSection === "colors"
                            active: root._visitedColors
                            sourceComponent: Component { TerminalColorSchemeSettings {} }
                        }

                        Loader {
                            Layout.fillWidth: true
                            visible: root.activeSection === "general"
                            active: root._visitedGeneral
                            sourceComponent: Component { GeneralSettingsSection {} }
                        }

                        Loader {
                            Layout.fillWidth: true
                            visible: root.activeSection === "interface"
                            active: root._visitedInterface
                            sourceComponent: Component { InterfaceSettingsSection {} }
                        }

                        Loader {
                            Layout.fillWidth: true
                            visible: root.activeSection === "terminal"
                            active: root._visitedTerminal
                            sourceComponent: Component { TerminalSettingsSection {} }
                        }

                        Loader {
                            Layout.fillWidth: true
                            visible: root.activeSection === "shortcuts"
                            active: root._visitedShortcuts
                            sourceComponent: Component { ShortcutSettingsSection {} }
                        }

                        Loader {
                            Layout.fillWidth: true
                            visible: root.activeSection === "remote"
                            active: root._visitedRemote
                            sourceComponent: Component {
                                RemoteSettingsSection {
                                    onCloseRequested: root.close()
                                }
                            }
                        }

                        Loader {
                            Layout.fillWidth: true
                            visible: root.activeSection === "environment"
                            active: root._visitedEnvironment
                            sourceComponent: Component { EnvironmentSettingsSection {} }
                        }

                        Loader {
                            Layout.fillWidth: true
                            visible: root.activeSection === "developer"
                            active: root._visitedDeveloper
                            sourceComponent: Component { DeveloperSettingsSection {} }
                        }
                    }
                }
            }
        }
    }
}
