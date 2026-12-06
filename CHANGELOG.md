# Changelog

All notable changes to SpanTui are recorded here. Versions follow [Semantic Versioning](https://semver.org/); the version number lives in `CMakeLists.txt` (`project(SpanTui VERSION ...)`) and releases are tagged `v<version>`.

## [Unreleased]

## [0.1.3]

- macOS (Apple Silicon, macOS 14.4 or later) is now released alongside Windows as `SpanTui-0.1.3-macos-arm64.zip`: ad-hoc signed and not notarized, so the first launch has to be allowed in System Settings > Privacy & Security. It updates by hand.
- Workspace layout: arbitrary nested binary splits with drag-to-split on pane edges and center drag-to-swap between tiles.
- Git diff tabs: double-clicking a file in Changes or Commit History opens a dedicated read-only split or unified diff tab inside an editor container alongside editable file tabs.
- Rendering and UI responsiveness: terminals, code/diff viewports, and the Git commit graph share one GPU distance-field text and mesh pipeline; Git history, commit diffs, and refs moved to native incremental models; idle background VSync and timer spin are eliminated when minimized or hidden.
- Reliability and security: isolated cross-thread font and SVG handling, hardened large-file async load/save and Markdown HTML URL validation, and trimmed Windows and macOS release packages.

## [0.1.2]

- Edit files in the code view: typing, cut, copy and paste, undo and redo, and save (Ctrl+S, ⌘S on macOS); the file's tab marks unsaved changes, and saving keeps the line endings and UTF-8 BOM it was opened with. A file changed on disk while it has unsaved edits offers to reload it or keep your changes instead of overwriting either.
- Editor and terminal panes share one header style.
- Terminals use far less memory per screen cell, scroll by moving rows already drawn instead of redrawing them, and handle input on the terminal's own thread; copying a selection no longer waits on that thread.
- The file tree watches whole projects without a folder limit and no longer checks files on the UI thread; Git history loads without temporary files or polling.
- Hang reports (`hang-latest.log`) include the UI thread's call stack.
- macOS: Control and Command clicks and scrolls reach terminal programs as the keys pressed; remote SSH terminal commands are split by POSIX rules; Git worktree paths resolve correctly. Every change is now built and tested on macOS (Apple Silicon) in CI; releases remain Windows-only.

## [0.1.1]

- Paste images into terminals: a program that takes Kitty paste events (mode 5522) receives the image itself; otherwise a local session saves the image and pastes its path. Pasted text also goes to such programs as a paste event, and each paste keeps its place among the keys typed around it.
- Font presets in Settings > Interface: System (Segoe UI, Cascadia Mono or Consolas, Microsoft YaHei UI), Span (the bundled fonts) or Custom; font sizes stay per area, and all font settings now live on the Interface page.
- Workspace layout: the title bar, sidebar, pane headers and right dock share one top row; Files, Changes and History switch in the right dock's header; the sidebar footer is a single compact row.
- Fixed: an intermittent crash when resource monitoring stopped.
- macOS (Apple Silicon) builds from source; releases remain Windows-only.

## [0.1.0]

First public release, for Windows 10 1809 or later (x64), as an installer (`SpanTui-0.1.0-Setup.exe`) and a portable zip.

- Workspace with multiple local projects and their file trees.
- Read-only code and text viewer with find, go to line, line numbers, Git hunk markers and Markdown preview.
- Git status, commit history graph, branches, and side-by-side or unified diffs; write operations stay in the terminal.
- Multiple ConPTY terminals in split panes, with scrollback for the current run and modern escape-sequence support powered by libghostty-vt (OSC 8 links, Kitty images and keyboard protocol, synchronized output); a ConPTY is bundled.
- SSH remote hosts: browse remote files over SFTP and open remote terminals with the system OpenSSH client.
- Light and dark themes; window material, colors, fonts, cursor and terminal refresh rate are configurable.
- Explorer folder context-menu entry and a standalone single-terminal mode.
- In-app updates: an installed copy downloads the setup of the latest stable release, checks its digest and installs it with only a progress window; portable copies are pointed to the download page.
- Interface in Simplified Chinese (the default) and English.
- All data lives under one folder: `%LOCALAPPDATA%\SpanTui`, the `data` folder of a portable copy, or the folder given with `--data-dir`.
