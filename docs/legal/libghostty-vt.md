# libghostty-vt 来源与校验

SpanTui 终端核心预编译集成的第三方终端模拟库（不打源码补丁，行为以上游为准）。

- **上游仓库**：[ghostty-org/ghostty](https://github.com/ghostty-org/ghostty)（`include/ghostty/vt.h` C API）
- **固定 Commit SHA**：`ae0dc1b7136c2baddc3e067663aa041cd555cfda`
- **构建工具**：Zig 0.17.0，`-Doptimize=ReleaseFast`，目标 `x86_64-windows-gnu`
- **开源许可证**：MIT License（正文位于 `src/terminal/vendor/libghostty-vt/LICENSE`）

| 产物 | 仓库路径 | SHA-256 |
| --- | --- | --- |
| Windows 静态库 | `src/terminal/vendor/libghostty-vt/lib/libghostty-vt.a` | `CCF2649B4F17B9ADAC04B943EBB5F6A10A71B94FD9C864A3BA3FA32A0A10A139` |

- **macOS 构建**：同一 commit 以 Zig `-Demit-lib-vt -Demit-xcframework=false -Dtarget=aarch64-macos -Doptimize=ReleaseFast` 编译（不提交；运行 `python3 dev.py vendor ghostty-macos` 或直接 `python3 dev.py build` 自动按 commit 缓存），也可通过 `SPANTUI_LIBGHOSTTY_VT_LIBRARY=<路径>` 覆盖，头文件沿用仓库 `include/`。
- **封装边界**：仅 `src/terminal/core/ghostty_engine.*` 包含 `ghostty/vt.h`。
- **更新**：运行 `python dev.py vendor ghostty --commit <sha> --zig <zig.exe>`，随后同步本页 commit、Zig 版本与 SHA-256（`python dev.py check --only repo` 校验哈希）。
