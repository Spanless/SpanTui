# SpanTui 开发入口

仅列硬性约束与反膨胀铁律；领域不变量见 `docs/`。文档与实现冲突时如实上报冲突与证据，不自行拍板。

## 一、安全底线与流程

1. **保护工作树**：动手前 `git status --short`；既有未提交改动属于维护者，禁止 `git reset --hard`、`git clean -fd`、`git checkout --`。
2. **最小完整改动**：修改须有缺陷复现、失败测试或明确不变量依据；替换实现时迁移全部调用方并删除旧路径，不留并行空壳。
3. **告警不隐藏**：非空 `QtWarningMsg`/`QtCriticalMsg` 全部经排队投递进入 `MessageCenter`，不过滤、不去重；噪声在产生源修复。
4. **输出隔离**：临时/排查产出只写已忽略的 `.dev/`（运行自动附 `--data-dir .dev/data`）或 `target/`，不写系统 TEMP、`%APPDATA%` 或新建根目录条目（`python dev.py check --only repo` 检查）。
5. **Git 写操作需授权**：暂存、提交、推送、建删分支、变基、打标签、发布均需维护者明确指示；`dev`/`master` 只经 PR 合入。
6. **验证节奏**：改动中只跑静态检查 `python dev.py check --changed`（须输出 `CHECK_OK`）；收尾经 `python dev.py` 做一次增量构建 `python dev.py build` + 受影响回归 `python dev.py test -R <目标>`（排错用 `--function <函数>`），不直接调 `cmake --build`/`ctest`；窗口视觉验收、依赖安装、`python dev.py package`、提交均交维护者确认。

## 二、项目硬约定

- **分层与状态**：六层单向依赖，第 1–4 层不依赖 `src/application/` 与 QML；状态单一所有，跨模块命令走 `WorkspaceController`，异步结果校验 generation/epoch；平台差异用中立头 + `windows/`/`macos/` pimpl（[架构约束](docs/architecture.md)）。
- **常量与持久化**：契约常量收敛到最低共享层的 `<模块>_constants.h`，文件内调优值置于顶部匿名命名空间；数据库结构只经 `WorkspaceDatabaseMigration` 变更。
- **UI 与国际化**：组件三层 `business → common → base`（business 不直接实例化 base），弹层走 `AppPopup`、行走 `ListItem`/`NavRow`、文本走 `UiText`/`MonoText`/`TerminalText`，视觉值走 Theme token；用户文案用 `qsTr()`/`tr()`，同轮手工补 `translations/SpanTui_zh_CN.ts`（C++ `<context>` 须为含命名空间的 moc 全名）。
- **并行与安全**：并行任务用 `python dev.py worktree add <分支>`；安全与终端高风险契约见 [安全边界](docs/security.md)、[终端不变量](docs/terminal.md)。

## 三、极简留存铁律（防反弹硬门禁）

以下由 `python dev.py check`（`tools/devtool/checks/`）机械拦截，违者门禁直接失败：

1. **文档预算红线**：`docs/` 除 `docs/legal/` 外禁止新建子目录；非法律文档上限 **6 篇**、单篇 **≤ 90 行**、总计 **≤ 320 行**。只记跨模块契约、安全边界与高风险回退陷阱；禁止写代码导游、变更流水与检查清单。
2. **注释红线**：`src/`（不含 `vendor/`）与 `qml/` 禁止 `// ----`/`// ====` 分隔条、禁止 `TODO`/`FIXME`/`HACK`/`XXX`、禁止 **≥ 6 行**连续注释块、禁止悬空 `docs/*.md` 引用；首方总注释比 **≤ 2.5%**、头文件 **≤ 5.0%**。只留 1–3 行代码本身无法表达的并发/生命周期/OS 陷阱。
3. **测试准入与 CI 形态红线**：写测试前须回答“坏了用户遇到什么 bug”，只测公开行为与真实副作用，禁止源码扫描、像素比对与 `QTest::qSleep`。全库仅 `SpanTui` 允许调用 `spantui_add_font_resources(`；禁止 `*_benchmark` 目标；仅 `application_tests` 允许链接 `SpanApplication`；QtTest CTest 目标总数 **≤ 16**；`tests/` 禁止 `QTEST_MAIN(`（统一无头 `QTEST_GUILESS_MAIN`/`QTEST_APPLESS_MAIN` 或 `runSuites`）。

## 四、文档索引（仅此 4 篇）

- [docs/architecture.md](docs/architecture.md) — 六层依赖、QML 编译、平台 pimpl、Job 与析构顺序、macOS 架构差异
- [docs/security.md](docs/security.md) — 路径约束、外部进程/Git、SSRF、本地管道、凭据与零敏感日志
- [docs/terminal.md](docs/terminal.md) — 终端线程/字体隔离、ConPTY/resize 顺序、输入协议与安全边界
- [docs/dev.md](docs/dev.md) — 工具链、环境变量、`dev.py`、工作树、测试隔离、发布与签名证书
