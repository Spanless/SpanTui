pragma ComponentBehavior: Bound

import QtQuick
import SpanTui

Window {
    id: root
    width: sheet.implicitWidth + root.margin * 2
    height: sheet.implicitHeight + root.margin * 2
    visible: false
    flags: Qt.Window | Qt.FramelessWindowHint
    color: Theme.surfaceInset

    property bool darkMode: true
    onDarkModeChanged: Theme.dark = darkMode
    Component.onCompleted: Theme.dark = darkMode

    // Fixture geometry (style-ok: gallery probe sizes).
    readonly property int margin: 24
    readonly property int paneWidth: 560
    readonly property int narrowWidth: 300
    readonly property int bodyHeight: 40
    readonly property string findShortcut: Qt.platform.os === "osx" ? "⌘F" : "Ctrl+F"
    readonly property string saveShortcut: Qt.platform.os === "osx" ? "⌘S" : "Ctrl+S"

    component Caption: UiText {
        size: "sm"
        tone: "muted"
    }

    component Pane: Item {
        id: pane
        property Component row
        property bool terminal: false
        width: root.paneWidth
        implicitHeight: paneColumn.implicitHeight

        Rectangle {
            anchors.fill: parent
            color: Theme.surfaceRaised
        }

        Column {
            id: paneColumn
            width: parent.width

            PaneHeader {
                width: parent.width
                height: Theme.paneHeaderH
                leading: Loader {
                    anchors.fill: parent
                    sourceComponent: pane.row
                }

                ChromeButton {
                    size: "sm"
                    kind: "ghost"
                    iconName: "x"
                }
            }
            PixelLine {
                width: parent.width
                height: implicitHeight
                lineColor: Theme.border
            }
            Rectangle {
                width: parent.width
                height: root.bodyHeight
                color: pane.terminal ? Theme.terminalBackdrop : Theme.surfaceBase
            }
        }
    }

    component Cell: Column {
        property alias caption: captionText.text
        default property alias content: paneHost.data
        spacing: Theme.spaceSm

        Caption { id: captionText }
        Item {
            id: paneHost
            width: childrenRect.width
            height: childrenRect.height
        }
    }

    component EditorFixture: EditorHeaderRow {
        id: fixture
        property var rows: []
        readonly property var activeRow: activeIndex >= 0 && activeIndex < rows.length
                                         ? rows[activeIndex] : null
        documents: fixtureModel
        count: fixtureModel.count
        activeIndex: 0
        focused: true
        activeMarkdown: activeRow !== null && activeRow.path.endsWith(".md")
        activeModified: activeRow !== null && activeRow.modified === true
        activeIsDiff: activeRow !== null && activeRow.isDiff === true
        findShortcut: root.findShortcut
        saveShortcut: root.saveShortcut

        ListModel { id: fixtureModel }
        Component.onCompleted: {
            for (const row of fixture.rows) {
                fixtureModel.append({
                    path: row.path,
                    name: row.path.split("/").pop(),
                    missing: row.missing === true,
                    modified: row.modified === true,
                    externalConflict: row.conflict === true,
                    gitStatus: row.git || "",
                    isDiff: row.isDiff === true,
                    diffScope: row.diffScope || "",
                    diffCommit: row.diffCommit || "",
                    diffFilePath: row.diffFilePath || "",
                    diffOldPath: row.diffOldPath || ""
                })
            }
        }
    }

    component TerminalFixture: TerminalHeaderRow {
        title: "Terminal 1"
        running: true
        branchAvailable: true
        branchName: "main"
    }

    Column {
        id: sheet
        x: root.margin
        y: root.margin
        spacing: Theme.spaceLg * 2

        Cell {
            caption: "Stacked: terminal above editor (editor focused)"
            Column {
                Pane {
                    width: root.paneWidth * 2 + Theme.spaceLg * 2
                    terminal: true
                    row: Component { TerminalFixture {} }
                }
                Pane {
                    width: root.paneWidth * 2 + Theme.spaceLg * 2
                    row: Component {
                        EditorFixture {
                            focused: true
                            rows: [{ path: "go.mod" }]
                        }
                    }
                }
            }
        }

        Cell {
            caption: "Stacked: terminal above editor with three tabs"
            Column {
                Pane {
                    width: root.paneWidth * 2 + Theme.spaceLg * 2
                    terminal: true
                    row: Component { TerminalFixture {} }
                }
                Pane {
                    width: root.paneWidth * 2 + Theme.spaceLg * 2
                    row: Component {
                        EditorFixture {
                            activeIndex: 1
                            rows: [{ path: "main.go" },
                                   { path: "internal/server/handler.go", modified: true },
                                   { path: "go.mod" }]
                        }
                    }
                }
            }
        }

        Caption { text: "Terminal header" }
        Grid {
            columns: 2
            columnSpacing: Theme.spaceLg * 2
            rowSpacing: Theme.spaceLg

            Cell {
                caption: "Exited, unfocused"
                Pane {
                    terminal: true
                    row: Component { TerminalFixture { running: false } }
                }
            }
            Cell {
                caption: "Running, focused, diff stat"
                Pane {
                    terminal: true
                    row: Component {
                        TerminalFixture {
                            focused: true
                            diffAdditions: 12
                            diffDeletions: 3
                        }
                    }
                }
            }
            Cell {
                caption: "Busy (shimmer)"
                Pane {
                    terminal: true
                    row: Component { TerminalFixture { busy: true } }
                }
            }
            Cell {
                caption: "Detached HEAD, branch menu open"
                Pane {
                    terminal: true
                    row: Component {
                        TerminalFixture {
                            branchName: ""
                            branchMenuOpen: true
                        }
                    }
                }
            }
            Cell {
                caption: "No repository"
                Pane {
                    terminal: true
                    row: Component { TerminalFixture { branchAvailable: false } }
                }
            }
            Cell {
                caption: "Narrow, long branch"
                Pane {
                    width: root.narrowWidth
                    terminal: true
                    row: Component {
                        TerminalFixture {
                            branchName: "feature/pane-header-state-gallery"
                            diffAdditions: 128
                            diffDeletions: 40
                        }
                    }
                }
            }
        }

        Caption { text: "Editor header" }
        Grid {
            columns: 2
            columnSpacing: Theme.spaceLg * 2
            rowSpacing: Theme.spaceLg

            Cell {
                caption: "Empty, unfocused"
                Pane { row: Component { EditorFixture { focused: false } } }
            }
            Cell {
                caption: "Empty, focused"
                Pane { row: Component { EditorFixture { focused: true } } }
            }
            Cell {
                caption: "Single tab"
                Pane { row: Component { EditorFixture { rows: [{ path: "go.mod" }] } } }
            }
            Cell {
                caption: "Three tabs, middle active"
                Pane {
                    row: Component {
                        EditorFixture {
                            activeIndex: 1
                            rows: [{ path: "main.go" },
                                   { path: "internal/server/handler.go" },
                                   { path: "go.mod" }]
                        }
                    }
                }
            }
            Cell {
                caption: "Modified: active and inactive"
                Pane {
                    row: Component {
                        EditorFixture {
                            rows: [{ path: "main.go", modified: true },
                                   { path: "go.sum", modified: true },
                                   { path: "go.mod" }]
                        }
                    }
                }
            }
            Cell {
                caption: "Missing on disk, external conflict"
                Pane {
                    row: Component {
                        EditorFixture {
                            activeIndex: 1
                            rows: [{ path: "deleted.go", missing: true },
                                   { path: "config.yaml", conflict: true },
                                   { path: "go.mod" }]
                        }
                    }
                }
            }
            Cell {
                caption: "Git: added, modified, renamed, ignored"
                Pane {
                    row: Component {
                        EditorFixture {
                            activeIndex: 3
                            rows: [{ path: "new.go", git: "added" },
                                   { path: "main.go", git: "modified" },
                                   { path: "moved.go", git: "renamed" },
                                   { path: "node_modules/x/package.json", git: "ignored" }]
                        }
                    }
                }
            }
            Cell {
                caption: "Git: deleted, conflict; unsaved, disk clash"
                Pane {
                    row: Component {
                        EditorFixture {
                            activeIndex: 2
                            rows: [{ path: "old.go", missing: true, git: "deleted" },
                                   { path: "merge.go", git: "conflict" },
                                   { path: "draft.go", git: "added", modified: true },
                                   { path: "notes.txt", modified: true, conflict: true }]
                        }
                    }
                }
            }
            Cell {
                caption: "Markdown preview"
                Pane { row: Component { EditorFixture { rows: [{ path: "notes/README.md" }] } } }
            }
            Cell {
                caption: "Markdown source"
                Pane {
                    row: Component {
                        EditorFixture {
                            editingMarkdown: true
                            rows: [{ path: "notes/README.md" }]
                        }
                    }
                }
            }
            Cell {
                caption: "Long file name"
                Pane {
                    row: Component {
                        EditorFixture {
                            rows: [{ path: "deploy/application.production.override.yaml" }, { path: "go.mod" }]
                        }
                    }
                }
            }
            Cell {
                caption: "Two tabs, pane unfocused"
                Pane {
                    row: Component {
                        EditorFixture {
                            focused: false
                            rows: [{ path: "main.go" }, { path: "go.mod" }]
                        }
                    }
                }
            }
            Cell {
                caption: "Overflow, last tab active"
                Pane {
                    width: root.narrowWidth
                    row: Component {
                        EditorFixture {
                            activeIndex: 5
                            rows: [{ path: "main.go" }, { path: "go.mod" }, { path: "go.sum" },
                                   { path: "README.md" }, { path: "Makefile" }, { path: "server.go" }]
                        }
                    }
                }
            }
        }
    }
}
