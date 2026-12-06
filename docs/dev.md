# 开发、测试与发布

## 1. 工具链与零配置约定

双端统一由根目录 [dev.py](../dev.py)（Python 3.10+ 纯标准库，`tools/devtool/` 策略模式分治 Windows/macOS）驱动。**零配置即可开发**：装好基础依赖后无需建 `.env`，构建树、缓存、制品与数据默认留在工作区 `target/` 与 `.dev/`；零额外依赖的本地提速默认全开（本地 Debug 跳过 QML C++ 预编译、`-g1` 精简调试信息、自动启用已安装的 `ld.lld` 与 `sccache`、图标哈希短路），发版打包与 CI 始终强制开启完整 QML AOT。

- **Windows（x64）**：Win10 1809+、Qt 6.12.x MinGW 64-bit（含 Shader Tools、SVG）、MinGW 13.1、CMake ≥ 3.22、Ninja、Python 3.10+；打包另需 Inno Setup 6、Windows SDK。
- **macOS（Apple Silicon，ad-hoc 签名、不公证）**：Qt 6.12（同 `tools/toolchain-versions.json`）+ AppleClang + Ninja + Python 3.10+；未设 `SPANTUI_LIBGHOSTTY_VT_LIBRARY` 且本机有 `zig` 时自动编译并缓存 `libghostty-vt.a`（见 [libghostty-vt](legal/libghostty-vt.md)）。打包走自研精准依赖闭包部署（替代慢速 `macdeployqt`），部署目标取 `QtCore` 的最低 macOS。

个人偏好与路径覆盖写入已忽略的 `.env`（完整项与注释见 [.env.example](../.env.example)，进程环境优先，应用本体不读）：

| 变量组 | 代表项 |
|---|---|
| 工具链路径 | `SPANTUI_QT_SDK_ROOT` / `SPANTUI_QT_ROOT` / `SPANTUI_MINGW_BIN` / `SPANTUI_CMAKE` / `SPANTUI_NINJA_DIR` / `SPANTUI_LIBGHOSTTY_VT_LIBRARY` |
| 本地调优 | `SPANTUI_DEFAULT_CONFIG` / `SPANTUI_LINKER`（`auto\|lld\|default`）/ `SPANTUI_DEBUG_INFO`（`auto\|ON\|MINIMAL\|OFF`）/ `SPANTUI_QML_CACHEGEN`（`auto\|ON\|OFF`）/ `SPANTUI_JOBS` / `SPANTUI_BUILD_PROFILE` |
| 缓存与目录 | `SPANTUI_SCCACHE`（`auto\|external\|off`）/ `SPANTUI_SCCACHE_DIR` / `SPANTUI_BUILD_ROOT` / `SPANTUI_ARTIFACT_ROOT` / `SPANTUI_WORKTREE_ROOT` / `SPANTUI_DATA_DIR` |
| 打包与签名 | `SPANTUI_SIGNING_MODE` / `SPANTUI_ISCC` / `SPANTUI_MSIX_CERT_THUMBPRINT` |

## 2. `dev.py` 速查与工作树

始终经 `python dev.py` 构建与测试（不直接调 `cmake --build`/`ctest`）：

```bash
python dev.py doctor                                 # 校验工具链与生效调优项（DOCTOR_OK|DOCTOR_FAIL）
python dev.py build [--profile] [--all]              # 增量构建主程序 SpanTui-test
python dev.py test -R <正则> [--function <函数> --repeat N] [--label core] [--list]
python dev.py run [--smoke] [--headless] [--no-build]
python dev.py check [--changed|--staged|--fix|--version]  # 单进程静态门禁（CHECK_OK）
python dev.py ci [--core] [--profile]                # 本地复现 CI（双端对称）
python dev.py package [--quick] | release [--dry-run] | stress | vendor <conpty|ghostty|cert|fonts> | clean
python dev.py worktree add <分支> | list | remove <分支> | prune
```

- **并行工作树**：每任务一个 `worktree`，隔离构建树、`.dev/` 与 `.git/.../spantui-dev.lock` 文件锁，共享主检出 `.env`、制品与仓库专用 sccache。禁止在 CMake 编译定义中写入源码/构建路径（`check --only repo` 拦截，否则 sccache 跨工作树错用路径）。

## 3. 目录布局与数据根

- **`target/`**（已忽略）：默认构建树 `target/build/`、sccache `target/sccache/`、macOS 缓存 `target/vendor/`、打包制品 `target/release/<ver>/<platform>/`。
- **`.dev/`**（已忽略）：`data/` 开发数据根、`tmp/tests/<测试名>/` 测试隔离、`tools/` 辅助缓存；`python dev.py clean` 清空整个 `.dev/`。
- **运行时数据根（`ProductPaths` 优先级）**：`--data-dir <绝对路径>` > exe 旁 `portable.txt`（`<exe>/data`）> `%LOCALAPPDATA%\SpanTui`（Win）/ `~/Library/Application Support/SpanTui`（macOS）。

## 4. 测试隔离规范

- **一律无头/隔离**：GUI 测试用 `OFFSCREEN`（`QT_QPA_PLATFORM=offscreen`），不弹桌面窗口；`spantui_set_test_environment` 将 `TEMP`/`APPDATA`/`LOCALAPPDATA`（macOS：`TMPDIR`/`HOME`）隔离到 `.dev/tmp/tests/<测试名>/`，并清除 `GIT_DIR`/`GIT_WORK_TREE`/`GIT_INDEX_FILE` 防 git 钩子污染检出。
- **夹具约束**：Git 只用临时目录本地 bare 仓库；`pty_echo_child` 用 UTF-16 控制台 API 且每次回复整块 flush，发送输入前须同时等待 `running()` 与就绪标记；测试只断言公开接口与真实副作用，禁止源码文本扫描、像素比对、`QTest::qSleep` 与测试目标嵌入字体 QRC。

## 5. 发布与签名证书

1. 分支与 CI：`feat/*` → `dev`（squash PR），`dev` → `master`（merge PR）；禁止直推 `dev`/`master`。Ubuntu `lint` 15s 跑静态门禁与工具链单测；`windows`/`macos` 并行跑 `dev.py ci`；打包演练仅在命中打包敏感路径/`dev`→`master`/手动触发时执行；合并 `master` 后双端并行打包，由 Ubuntu `release` 聚合发布 `vX.Y.Z`。
2. 版本唯一来源为 `CMakeLists.txt` 的 `project(SpanTui VERSION X.Y.Z)`，发版前同步 `assets/brand/*.manifest`（`X.Y.Z.0`）与 `CHANGELOG.md`（非空 `## [X.Y.Z]` 且清空 `[Unreleased]`），`python dev.py check --version` 校验。
3. 一次性准备并发布 `CN=Span` 自签名证书（备份目录必须在仓库外，需管理员权限 `gh auth login`）：
   `python dev.py vendor cert --backup-dir <仓库外目录> --publish`（写入 GitHub `release` 环境机密 `SHELL_SIGNING_PFX`、`SHELL_SIGNING_PFX_PASSWORD`）。
4. 本地演练：`python dev.py release --dry-run`（输出 `DRY_RUN_OK`）。
