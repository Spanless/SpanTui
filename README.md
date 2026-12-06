<div align="center">
  <img src="assets/brand/spantui.svg" width="64" height="64" alt="SpanTui" />
  <h1>SpanTui</h1>
  <p><strong>A native Qt terminal multiplexer for Windows and macOS.</strong></p>
  <p>
    <a href="README.zh-CN.md">简体中文</a> ·
    <a href="#features">Features</a> ·
    <a href="#install">Install</a> ·
    <a href="#build-from-source">Build from Source</a> ·
    <a href="#documentation">Docs</a>
  </p>
</div>

---

SpanTui is a native desktop terminal multiplexer built with **Qt 6**, **C++17**, **QML**, and **libghostty-vt** for **Windows (x64)** and **macOS (Apple Silicon)**. It brings local and SSH terminals, freely rearrangeable split panes, lightweight monochrome code editing, and Git diff review into one quiet, fast window—so you stay in flow instead of juggling windows.

## Features

### Native Speed & Modern Terminal Engine
- **Built native, no Electron / WebView**: Qt 6 + C++17 architecture with low memory footprint, responsive scrolling that shifts rendered rows instead of repainting everything, and dedicated terminal-thread input handling.
- **Powered by `libghostty-vt`**: Modern escape-sequence support including OSC 8 hyperlinks, Kitty graphics (`t=d`), Kitty keyboard & paste protocols (mode 5522, including image paste), and synchronized output.
- **Platform-native PTY**: Ships with a bundled ConPTY on Windows and uses a single-thread `kqueue` PTY backend on macOS, with per-run scrollback and an inline CPU / memory telemetry strip.

### Fluid Internal Window Layout
- **Arbitrary split tree**: Split the center stage horizontally or vertically to any depth, and drag pane seams smoothly to rebalance space.
- **Spatial drag-to-split & swap**: Drag any terminal or editor container onto another pane's edges to split left, right, top, or bottom—or drop onto its center to swap positions directly in place.
- **Two ways to launch**: Use the full multi-project workspace, or open the standalone single-terminal mode for quick commands (never added to workspace history; closes its shell cleanly on exit).

### Local & Remote SSH / SFTP
- **Unified sidebar**: Keep multiple local repositories and remote SSH hosts side by side in one workspace.
- **System OpenSSH + SFTP**: Launch remote terminal sessions with your system OpenSSH client and browse, preview, or transfer remote files over SFTP right in the dock.

### Restrained Daily Workflow
- **Monochrome code editor & Markdown preview**: Direct editing, undo/redo, atomic save preserving line endings and UTF-8 BOM, external-change reload prompt, read-only lock, pinned line-number gutter, indent guides, find & go-to-line, Git hunk markers, and Markdown preview.
- **Git graph & full-pane Diff tabs**: Inspect working-tree changes, multi-lane commit history, and inline file diffs in the right dock—or double-click any changed or historical file to open a dedicated side-by-side or unified Diff tab right alongside your editors. Git write operations stay safely in the terminal.
- **Tuned visual & interaction craft**: Carefully calibrated Dark and Light themes, configurable window materials, palette, font presets, cursor style, and terminal refresh rate; Simplified Chinese and English UI.

## Requirements

| Platform | Minimum Version | Architecture |
|---|---|---|
| Windows | Windows 10 1809 (build 17763) or later | x64 *(Windows 11 ARM64 via x64 emulation)* |
| macOS | macOS 14.4 or later | Apple Silicon (`arm64`) |

## Install

Download release packages from the repository's **Releases** page:

- **Windows**: Download `SpanTui-<version>-Setup.exe` (installer) or the portable zip.
  - The installer requires no administrator rights, except on Windows 11 where the default-checked Explorer folder context-menu option asks once to trust SpanTui's self-signed publisher certificate (declining falls back to the classic menu under *Show more options*; unticking skips it).
  - Installed copies update in-app via verified silent installation; portable copies link to the latest release.
- **macOS (Apple Silicon)**: Download `SpanTui-<version>-macos-arm64.zip`, unzip it, and drag `SpanTui.app` into `/Applications`.
  - Releases are ad-hoc signed and not notarized by Apple. On first launch, allow the app in **System Settings → Privacy & Security → Open Anyway**, or run:
    ```bash
    xattr -dr com.apple.quarantine /Applications/SpanTui.app
    ```
  - Updates on macOS are installed manually by replacing `SpanTui.app`.

### Data Directory & Safety

Your project folders stay untouched where they are. SpanTui stores all of its own state (settings, project list, layout restore state, logs, and caches) in a single data directory chosen in this order:

1. `--data-dir <path>` on the command line
2. `data/` next to `SpanTui.exe` on Windows when `portable.txt` sits beside it
3. `%LOCALAPPDATA%\SpanTui` (Windows) or `~/Library/Application Support/SpanTui` (macOS)

Terminal scrollback is kept only for the current run and is never written to disk. Removing a project from SpanTui never deletes files on disk.

## Build from Source

### Windows & macOS (Unified `dev.py` CLI)

Prerequisites:
- **Python 3.10+** (standard library only, zero `pip` dependencies)
- **Qt 6.12.x** with **Qt Shader Tools** and **Qt SVG**
- **CMake ≥ 3.22** and **Ninja**
- **Windows**: **MinGW 13.1** (64-bit); **Inno Setup 6** & **Windows SDK** *(only for building Setup.exe)*
- **macOS (Apple Silicon)**: **Xcode Command Line Tools** (AppleClang); **Zig** *(optional: auto-builds and caches `libghostty-vt.a` in `target/vendor/`, or set `SPANTUI_LIBGHOSTTY_VT_LIBRARY`)*

Everything works with **zero configuration** out of the box (`python dev.py doctor` verifies discovery). Build trees, caches, and dev data stay inside the git-ignored `target/` and `.dev/` folders; copy `.env.example` to `.env` to override paths or tune local build options (see [docs/dev.md](docs/dev.md)).

```bash
python dev.py doctor             # inspect auto-detected toolchain & local speedups
python dev.py build              # incremental debug build -> target/build/
python dev.py run                # build and launch the development build
python dev.py test -R terminal   # build and run matching tests
python dev.py check              # run all static checks (docs, layout, hygiene, style, i18n, icons)
python dev.py package            # build Release package in target/release/<version>/
python dev.py clean              # delete .dev/ (dev data and test scratch)
```

Vendored binaries can be maintained via `python dev.py vendor <conpty|ghostty|ghostty-macos|fonts|cert>`.

## Documentation

Core engineering contracts (in Chinese):
- [Architecture & layering](docs/architecture.md)
- [Security boundaries](docs/security.md)
- [Terminal invariants](docs/terminal.md)
- [Development, testing & release](docs/dev.md)
- [AGENTS.md](AGENTS.md) — repository rules for AI coding assistants

## Contributing

Issues and pull requests are welcome—please read [CONTRIBUTING.md](CONTRIBUTING.md) first. Report security vulnerabilities privately as described in [SECURITY.md](SECURITY.md).

## License

SpanTui is released under the [MIT License](LICENSE). Bundled third-party components retain their respective licenses—including Qt (LGPL-3.0), `libghostty-vt` and ConPTY (MIT), and fonts derived from Geist, Figtree, and Nerd Fonts. See [third-party notices](docs/legal/third-party-notices.md).
