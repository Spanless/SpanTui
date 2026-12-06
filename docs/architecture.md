# 架构约束

Qt 6（C++17 / QML）工作区与终端，支持 Windows（x64）与 macOS（Apple Silicon）。

## 1. 六层单向依赖

```text
6 QML 表现层   qml/（Main、business → common → base、Theme）
5 应用接线层   src/application/（runtime/、Preferences、WorkspaceController、MessageCenter、TaskProgress 等）
4 领域服务     workspace、documents、git、update、monitoring、remote（只依赖 1–2 层）
3 终端核心     src/terminal/（TerminalSession、CoreWorker、GhosttyEngine、平台终端、渲染）
2 平台与图形   src/platform/（WindowChrome、ProcessContainment 等）、src/graphics/（共享 GPU SDF 字形图集、多语言回退与 Unicode 工具）
1 基础设施     src/core/（ProductPaths、ProductIdentity、OperationOutcome、WorkspaceDatabaseMigration）
```

- 每个 `src/<域>/` 是独立静态库，只依赖更下层，同层互不依赖；第 1–4 层不得依赖 `src/application/` 或 QML 类型。
- 跨模块命令经 `WorkspaceController` 路由；每个状态只有一个所有者；异步结果校验 generation/epoch 并丢弃陈旧响应。
- QML 是纯展示层，不操作文件、进程、解析器或数据库；common/base 的 UI 偏好只读 `Appearance` 单例；窗口一律 `QQuickWindow::QtTextRendering`；`SpanGraphics` 中的 `QRawFont` 缓存仅在创建线程使用与释放。

## 2. QML 声明式注册与编译器规则

- `src/application/runtime/qml_types.h` 用 `QML_FOREIGN` / `QML_ELEMENT` 为各库类型声明 QML 名；领域库不含 QML 宏，仅在 CMake 调用 `qt_extract_metatypes()`。
- 可默认构造的被注册类不能声明为 `final`（Qt 注册模板会派生）。
- 面向 QML 的 `Q_PROPERTY` 一律加 `FINAL`；`Q_PROPERTY`/`Q_INVOKABLE` 中的命名空间类型写全限定名。
- 含委托或 `Component` 的 QML 文件必须声明 `pragma ComponentBehavior: Bound`，委托用带类型的 `required property`，函数参数与返回值写类型注解。
- 宿主在创建 QML 引擎前通过 `QmlInstance<T>::set()` 注入实例；访问未注入单例会返回空并报严重告警。

## 3. 平台拆分与常量规则

- **平台 pimpl 拆分**：每项平台能力在模块目录提供中立头，实现放在同模块 `windows/` 与 `macos/` 子目录并由模块 `CMakeLists.txt` 按平台选取；共享代码禁止 `#ifdef Q_OS_*`/`_WIN32` 或系统头，平台状态藏在 `Impl`/`Native` pimpl 中。
- **常量**：契约常量收敛到最低共享层的 `src/<模块>/<模块>_constants.h`，字符串用 `inline constexpr QLatin1StringView`；文件内调优值用 `k` 前缀放在顶部匿名命名空间，函数体内不写裸数值或局部 `constexpr`；数据库迁移冻结当时字面量。

## 4. 进程生命周期与组合根析构

- **Windows Job Object**：`main.cpp` 安装全局应用 Job（`KILL_ON_JOB_CLOSE`），Git 等子进程随主程序退出回收；每个 ConPTY 会话建独立会话 Job；更新安装程序与外部编辑器经 `startUnaffiliatedProcess()` + `CREATE_BREAKAWAY_FROM_JOB` 脱离应用 Job，脱离失败即报错不降级。
- **`WorkspaceRuntime` 析构顺序**：成员按依赖顺序声明；析构必须先显式销毁 `UiHealthMonitor` 与 `QQmlApplicationEngine`，再逆序销毁其余服务——QML 销毁期仍会读取 `WindowChrome`、`WindowTransition` 等单例。

## 5. macOS 核心架构差异

- **无 Job Object**：`installApplicationContainment()` 为空操作；主进程退出/崩溃时内核关闭 pty 主端向会话首进程发 `SIGHUP` 结束终端树，但 Git 等 `QProcess` 子进程会跑完当前命令后自行退出。
- **104 字节 `sun_path`**：本地端点位于 `confstr(_CS_DARWIN_USER_TEMP_DIR)` 下的 Unix 域套接字（不随 `$TMPDIR` 变化），受 `sun_path` 104 字节上限约束，端点名须短于约 50 字符。
- **无应用内更新安装与 Shell 扩展**：`canInstall` 恒为假（仅可检查更新），不提供资源管理器右键菜单等价实现。
