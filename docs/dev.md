# 开发、测试与发布

## 1. 工具链与环境变量

Windows 需 Win10 1809+ x64、Qt 6.12.x MinGW 64-bit（含 Shader Tools、SVG）、MinGW 13.1、CMake ≥ 3.22、Ninja、PowerShell 5.1；可选 clang-format（版本见 `tools/toolchain-versions.json`）、Inno Setup 6、Windows SDK。配置写入仓库根 `.env`（模板 `.env.example`，进程环境优先，应用不读）：

| 变量 | 用途 |
|---|---|
| `SPANTUI_QT_SDK_ROOT` | Qt 安装根（默认自动探测 `<盘符>:\Qt` 与 `PATH`） |
| `SPANTUI_QT_ROOT` / `SPANTUI_CMAKE` / `SPANTUI_MINGW_BIN` / `SPANTUI_NINJA_DIR` | 逐项覆盖工具路径 |
| `SPANTUI_BUILD_ROOT` / `SPANTUI_ARTIFACT_ROOT` / `SPANTUI_WORKTREE_ROOT` | 重定向构建树、制品与工作树目录 |
| `SPANTUI_LINKER` / `SPANTUI_DEBUG_INFO` / `SPANTUI_SCCACHE` / `SPANTUI_SCCACHE_DIR` | 链接器（如 `lld`）、`-g0` 开关、外部/目录 sccache |
| `SPANTUI_ISCC` / `SPANTUI_MSIX_CERT_THUMBPRINT` | Inno Setup 路径、多证书时指定 `CN=Span` 指纹 |

- **macOS（Apple Silicon，ad-hoc 签名、不公证）**：Qt 6.12（版本同 `tools/toolchain-versions.json`）+ AppleClang + Ninja；配置时必须传 `-DSPANTUI_LIBGHOSTTY_VT_LIBRARY=<aarch64-macos libghostty-vt.a>`（见 [libghostty-vt](legal/libghostty-vt.md)）。CI `macos` 任务（必需检查）以 Debug 构建并跑全量测试，静态检查只在 `windows` 任务跑；推送 dev/master 时另跑 `tools/package-macos.sh`（部署目标取 QtCore 的最低 macOS，未设则只能在构建机同版本及以上运行），产出 `SpanTui-<ver>-macos-arm64.zip` 构件。

## 2. `dev.bat` 速查与工作树

始终经 `dev.bat` 构建与测试（不直接调 `cmake --build`/`ctest`）：

```cmd
dev.bat doctor                                 :: 校验工具链（DOCTOR_OK|DOCTOR_FAIL）
dev.bat build                                  :: 增量构建主程序 SpanTui-test.exe
dev.bat test -R <正则> [--function <函数> --repeat N] [--label core] [--list]
dev.bat run --smoke                            :: 无头冒烟（自动带 --data-dir .dev\data）
dev.bat check                                  :: 静态检查门禁
dev.bat ci [--core]                            :: 本地复现 CI
dev.bat package | release [--dry-run] | diag | clean
dev.bat worktree add <分支> | list | remove <分支> | prune
```

- **并行工作树**：每任务一个 `worktree`，隔离构建树、`.dev/` 与互斥量，共享主检出 `.env`、制品与仓库专用 sccache。禁止在 CMake 编译定义中写入源码/构建路径（`check-layout` 拦截，否则 sccache 跨工作树错用路径）。

## 3. 目录布局与数据根

- **`target/`**（已忽略）：默认构建树 `target/build/`、sccache `target/sccache/`、打包制品 `target/release/<ver>/windows-x64/`（其上级为本地更新源）。
- **`.dev/`**（已忽略）：`data/` 开发数据根、`tmp/tests/<测试名>/` 测试隔离、`tools/` 辅助工具、`debug/` 排查输出；`dev.bat clean` 清空整个 `.dev/`。
- **运行时数据根（`ProductPaths` 优先级）**：`--data-dir <绝对路径>` > exe 旁 `portable.txt`（`<exe>/data`）> `%LOCALAPPDATA%\SpanTui`（Win）/ `~/Library/Application Support/SpanTui`（macOS）。

## 4. 测试隔离规范

- **一律无头/隔离**：GUI 测试用 `OFFSCREEN`（`QT_QPA_PLATFORM=offscreen`），不弹桌面窗口；`spantui_set_test_environment` 将 `TEMP`/`APPDATA`/`LOCALAPPDATA`（macOS：`TMPDIR`/`HOME`）隔离到 `.dev/tmp/tests/<测试名>/`，并清除 `GIT_DIR`/`GIT_WORK_TREE`/`GIT_INDEX_FILE` 防 git 钩子污染检出。
- **夹具约束**：Git 只用临时目录本地 bare 仓库；`pty_echo_child` 用 UTF-16 控制台 API 且每次回复整块 flush，发送输入前须同时等待 `running()` 与就绪标记；测试只断言公开接口与真实副作用，禁止源码文本扫描、像素比对、`QTest::qSleep` 与测试目标嵌入字体 QRC。

## 5. 发布与签名证书

1. 分支规则：`feat/*` → `dev`（squash PR），`dev` → `master`（merge PR，合并后 CI `release` 自动跑 `dev.bat release --asset <macOS zip>`，两平台进同一草稿再发布）；禁止直推 `dev`/`master`。
2. 版本唯一来源为 `CMakeLists.txt` 的 `project(SpanTui VERSION X.Y.Z)`，发版前同步 `assets/brand/*.manifest`（`X.Y.Z.0`）与 `CHANGELOG.md`（非空 `## [X.Y.Z]` 且清空 `[Unreleased]`），`tools/check-version.ps1` 校验。
3. 一次性准备并发布 `CN=Span` 自签名证书（备份目录必须在仓库外，需管理员权限 `gh auth login`）：
   `tools\create-shell-signing-certificate.ps1 -BackupDir <仓库外目录> -Publish`（写入 GitHub `release` 环境机密 `SHELL_SIGNING_PFX`、`SHELL_SIGNING_PFX_PASSWORD`）。
4. 本地演练：`dev.bat release --dry-run`（输出 `DRY_RUN_OK`）。
