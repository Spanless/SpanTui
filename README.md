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

### Windows (MinGW + Qt 6.12)

Prerequisites:
- **Qt 6.12.x** for MinGW 64-bit, including **Qt Shader Tools** and **Qt SVG**
- **MinGW 13.1** (64-bit), **CMake ≥ 3.22**, and **Ninja** (all available in the Qt installer's Tools section)
- **Inno Setup 6** and **Windows SDK** *(only for building the installer)*

The build scripts auto-detect Qt under `<drive>:\Qt` or on `PATH` (`dev.bat doctor` verifies discovery). Otherwise copy `.env.example` to `.env` and set `SPANTUI_QT_SDK_ROOT` (or individual tool paths); see [docs/dev.md](docs/dev.md). Build trees and release packages go to the git-ignored `target\` folder; development data and test scratch stay isolated in `.dev\`.

```cmd
dev.bat build                    :: incremental debug build -> target\build\SpanTui-test.exe
start.bat                        :: build and launch the development build
dev.bat test -R terminal         :: build and run matching tests
dev.bat check                    :: run static checks (style, format, translations, icons, hygiene)
package.bat                      :: build portable zip and Setup installer in target\release\<version>\
dev.bat clean                    :: delete .dev\ (dev data and test scratch)
```

Bundled ConPTY binaries in `src/terminal/vendor/conpty/x64/` can be refreshed from NuGet with `tools/update-conpty.ps1`.

### macOS (Apple Silicon + Qt 6.12)

Prerequisites:
- **Xcode Command Line Tools** (AppleClang), **CMake ≥ 3.22**, **Ninja**
- **Qt 6.12.x** with **Qt Shader Tools** and **Qt SVG**
- Prebuilt `aarch64-macos` `libghostty-vt.a` (build instructions in [docs/legal/libghostty-vt.md](docs/legal/libghostty-vt.md))

```bash
cmake -S . -B target/build -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH=<Qt-prefix> \
  -DSPANTUI_LIBGHOSTTY_VT_LIBRARY=<path/to/libghostty-vt.a>

cmake --build target/build
ctest --test-dir target/build --output-on-failure

# Release .app + zip -> target/release/<version>/macos-arm64/
tools/package-macos.sh --qt <Qt-prefix> --ghostty <path/to/libghostty-vt.a>
```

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
