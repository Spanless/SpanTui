<div align="center">
  <img src="assets/brand/spantui.svg" width="64" height="64" alt="SpanTui" />
  <h1>SpanTui</h1>
  <p><strong>基于 Qt 6 的原生终端多路复用器，支持 Windows 与 macOS。</strong></p>
  <p>
    <a href="README.md">English</a> ·
    <a href="#核心特性">核心特性</a> ·
    <a href="#系统要求与安装">安装</a> ·
    <a href="#从源码构建">从源码构建</a> ·
    <a href="#开发文档">开发文档</a>
  </p>
</div>

---

SpanTui 是一款基于 **Qt 6**、**C++17**、**QML** 与 **libghostty-vt** 构建的原生桌面终端多路复用器，支持 **Windows（x64）** 与 **macOS（Apple Silicon）**。它将本地与远程 SSH 终端、自由拆分的内部窗格、轻量纯色代码编辑与 Git 差异审阅收束在一个安静高效的工作窗口中，减少反复切窗的打断。

## 核心特性

### 原生性能与现代终端内核
- **彻底原生，告别 Electron / WebView 负担**：Qt 6 + C++17 原生渲染与低内存占用；滚动优先搬移已绘制行而非整屏重绘，终端输入由独立工作线程处理，高频输出与大缓冲区下依然跟手。
- **基于 `libghostty-vt`**：完整支持现代终端协议，包括 OSC 8 超链接、Kitty 图像协议（`t=d`）、Kitty 键盘与粘贴协议（模式 5522，支持直接粘贴剪贴板图片）以及同步输出（Synchronized Output）。
- **平台原生 PTY**：Windows 内置捆绑 ConPTY，macOS 使用单线程 `kqueue` 原生 PTY；保留本次运行期间的滚动历史，并在顶栏提供实时 CPU 与内存占用条。

### 自由排布的内部窗口
- **任意深度拆分树**：中心画布支持水平与垂直任意层级拆分，拖拽窗格接缝即可平滑调整比例。
- **空间感应拖拽分屏与互换**：拖动任意终端或编辑器容器标题栏，靠近目标窗格四边即可向左右上下拆出新分区，悬停中央即可直接互换窗格位置，落位预览与实际结果所见即所得。
- **双模式启动**：既可进入完整多项目工作区，也可启动独立单终端模式临时执行命令（不写入工作区会话列表，关闭窗口即干净结束进程）。

### 本地与远程 SSH / SFTP 一体化
- **同屏管理本地与远端**：在左侧边栏并列组织多个本地仓库与 SSH 远程主机，一键切换上下文。
- **系统 OpenSSH + SFTP**：直接复用系统 OpenSSH 客户端打开远程终端，并在右侧停靠栏通过 SFTP 浏览、查看或传输远程文件。

### 克制顺手的日常体验
- **高性能纯色代码编辑器与 Markdown 预览**：支持直接编辑、撤销重做、保留原换行符与 UTF-8 BOM 的原子保存、外部修改冲突提示、只读锁、固定行号 Gutter、缩进引导线、查找与跳行、Git hunk 变更色条以及 Markdown 预览。
- **Git 提交图谱与整页 Diff 标签页**：在右侧停靠栏查看工作区变更、多轨道提交历史图谱与内联差异；双击变更列表或历史提交中的任意文件，即可在编辑器容器内打开独立的并排 / 统一 Diff 标签页。所有 Git 写操作统一留在终端中完成，保持透明可控。
- **细腻克制的界面与细节**：精心调校的明暗两套主题，支持自定义窗口材质、配色方案、字体预设、光标样式与终端刷新率；内置简体中文与英文界面。

## 系统要求与安装

| 平台 | 最低系统要求 | 架构 |
|---|---|---|
| Windows | Windows 10 1809（build 17763）及以上 | x64 *（Windows 11 ARM64 经 x64 模拟运行）* |
| macOS | macOS 14.4 及以上 | Apple Silicon（`arm64`） |

前往仓库的 **Releases** 页面下载对应发行包：

- **Windows**：下载 `SpanTui-<版本>-Setup.exe` 安装程序或便携版压缩包。
  - 安装无需管理员权限，唯一例外：Windows 11 上默认勾选的“资源管理器文件夹右键菜单”会请求一次批准，用于信任 SpanTui 的自签名发布者证书（拒绝则退回“显示更多选项”下的经典菜单，取消勾选则不添加）。
  - 安装版支持应用内校验并静默更新；便携版会在发现新版本时引导前往下载页。
- **macOS（Apple Silicon）**：下载 `SpanTui-<版本>-macos-arm64.zip`，解压后将 `SpanTui.app` 拖入“应用程序”。
  - 发行包为 ad-hoc 签名、未经 Apple 公证。首次打开请前往 **系统设置 → 隐私与安全性 → 仍要打开**，或执行：
    ```bash
    xattr -dr com.apple.quarantine /Applications/SpanTui.app
    ```
  - macOS 版本需手动下载新包替换升级。

### 数据目录与安全隔离

你的项目文件始终留在原位置。SpanTui 写入的全部数据（配置、项目目录、工作区布局恢复信息、日志与缓存）均集中在一个目录中，按以下优先级解析：

1. 启动参数 `--data-dir <目录>`
2. Windows 便携版：`SpanTui.exe` 同目录存在 `portable.txt` 时使用旁的 `data/`
3. 默认用户目录：`%LOCALAPPDATA%\SpanTui`（Windows）或 `~/Library/Application Support/SpanTui`（macOS）

终端输出仅保留在本次运行内存中，不会落盘持久化；从 SpanTui 移除项目记录绝不会删除磁盘上的源码目录。文件树内删除走应用内部回收位置并受可撤销范围约束。

## 从源码构建

### Windows（MinGW + Qt 6.12）

依赖环境：
- **Qt 6.12.x** MinGW 64-bit 套件，需包含 **Qt Shader Tools** 与 **Qt SVG**
- **MinGW 13.1**（64-bit）、**CMake ≥ 3.22**、**Ninja**（均可在 Qt 安装器的 Tools 中勾选）
- **Inno Setup 6** 与 **Windows SDK** *（仅制作安装程序时需要）*

Qt 位于 `<盘符>:\Qt` 或在 `PATH` 上时脚本会自动探测（可用 `dev.bat doctor` 核查）；否则复制 `.env.example` 为 `.env` 并设置 `SPANTUI_QT_SDK_ROOT`（或逐项覆盖工具路径），详见 [开发、测试与发布](docs/dev.md)。构建树与打包制品默认落在已忽略的 `target\`，开发数据与测试临时目录隔离在 `.dev\`。

```cmd
dev.bat build                    :: 增量构建开发版 -> target\build\SpanTui-test.exe
start.bat                        :: 构建并启动开发版
dev.bat test -R terminal         :: 构建并运行匹配正则的测试
dev.bat check                    :: 运行全套静态检查（样式、格式、翻译、图标、卫生）
package.bat                      :: 在 target\release\<版本>\ 生成便携版与安装程序
dev.bat clean                    :: 清空 .dev\（开发数据与测试临时文件）
```

`src/terminal/vendor/conpty/x64/` 中捆绑的 ConPTY 可通过 `tools/update-conpty.ps1` 从 NuGet 更新。

### macOS（Apple Silicon + Qt 6.12）

依赖环境：
- **Xcode Command Line Tools**（AppleClang）、**CMake ≥ 3.22**、**Ninja**
- **Qt 6.12.x**，需包含 **Qt Shader Tools** 与 **Qt SVG**
- 预编译的 `aarch64-macos` `libghostty-vt.a`（构建方式见 [docs/legal/libghostty-vt.md](docs/legal/libghostty-vt.md)）

```bash
cmake -S . -B target/build -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH=<Qt安装前缀> \
  -DSPANTUI_LIBGHOSTTY_VT_LIBRARY=<libghostty-vt.a路径>

cmake --build target/build
ctest --test-dir target/build --output-on-failure

# 打包发布版 .app 与 zip -> target/release/<版本>/macos-arm64/
tools/package-macos.sh --qt <Qt安装前缀> --ghostty <libghostty-vt.a路径>
```

## 开发文档

核心工程契约（仅保留 4 篇精简文档）：
- [架构约束](docs/architecture.md)
- [安全边界](docs/security.md)
- [终端不变量](docs/terminal.md)
- [开发、测试与发布](docs/dev.md)
- [AGENTS.md](AGENTS.md) — AI 编码助手在本仓库遵循的开发约定

## 参与贡献

欢迎提交 Issue 与 Pull Request，参与前请先阅读 [CONTRIBUTING.md](CONTRIBUTING.md)。安全漏洞请按 [SECURITY.md](SECURITY.md) 私下报告，不要在公开 Issue 中披露。

## 许可证

SpanTui 以 [MIT License](LICENSE) 开源发布。随附第三方组件保留各自许可证：Qt（LGPL-3.0）、`libghostty-vt` 与 ConPTY（MIT），以及由 Geist、Figtree、Nerd Fonts 衍生的字体，详见 [第三方开源组件声明](docs/legal/third-party-notices.md)。
