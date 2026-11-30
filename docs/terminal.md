# 终端高风险不变量

仅记录 ConPTY、`libghostty-vt`、多线程、输入与 resize 中极易回退的契约（不复述实现代码）。

## 1. 线程、字体与析构

- **跨线程 `QFont` 隔离**：`QFont` 隐式共享数据在读取时无锁改写字体引擎缓存，跨线程共享会破坏堆；准备线程必须先 `TerminalFontSet::isolate()`，光栅器整形前取 `isolatedCopy()`；`QRawFont` 与共享 `TerminalGlyphCache` 仅在创建它们的线程使用与释放。
- **对象归属与析构**：`GhosttyEngine` 独占于 `TerminalCoreWorker` 线程；`~TerminalView()` 必须在最顶部同步清除 `TerminalFrameStore` 直推回调，再断开会话连接并释放 `m_preparer`；平滑滚动由 `QQuickWindow::afterAnimating` 驱动并调用 `QQuickWindow::update()`（同步期调用 Item 自身 `update()` 会丢帧停住）。
- **代次隔离**：进程回调 generation、视口 epoch、Core transport epoch、View binding generation、QSG scene generation 各属独立生命周期，禁止混用。

## 2. ConPTY、Resize 与关闭顺序

- **关闭 `RESIZE_PULL_SCROLLBACK`**：conhost 无历史回拉，开启会导致增高窗口时 libghostty 与 conhost 屏幕错位。
- **先 Core 换网格，再调 `ResizePseudoConsole`**：ConPTY 重绘可能先于 `ResizePseudoConsole` 返回到达；颠倒顺序会在旧网格解析新帧，导致多余滚动与提示符错位。resize 失败不回滚网格。
- **`OpenConsole.exe` 同目录共生**：`conpty.dll` 找不到同目录 `OpenConsole.exe` 时会静默回退系统 `conhost.exe`；缺失时必须拒绝加载 `conpty.dll` 并显式告警。
- **`Impl::shutdown` 严格顺序**：停写入与待处理 resize → 关闭会话 Job 并终止存活 Shell → 对两端管道 `CancelIoEx` → `WaitForThreadpoolIoCallbacks` → 关闭 I/O 对象 → 关闭管道句柄 → `ClosePseudoConsole` → `UnregisterWaitEx(INVALID_HANDLE_VALUE)`。读端必须先于 `ClosePseudoConsole` 关闭，防 conhost 卡死在满管道，且杜绝回调复用已关闭句柄。
- **清屏同步**：`clearDisplay` 须随后调用 `ConptyClearPseudoConsole(hpc, TRUE)`，否则后续增量输出落点与 conhost 失配。

## 3. 输入、快捷键与 IME

- **ConPTY 三通道优先级**（`GhosttyEngine`）：
  1. 子进程已协商 VT 键盘协议（Kitty 标志非零或 modifyOtherKeys > 0）→ 走 VT 编码（conhost 不把按键记录转为 Kitty）。
  2. conhost 开启 win32-input-mode（`CSI ? 9001 h`）→ 物理按键发 `KEY_EVENT_RECORD`（`CSI Vk;Sc;Uc;Kd;Cs;Rc _`，避开 conhost 有损的 VT→按键翻译）。
  3. 其余 → VT 编码。
- **按下/抬起严格成对**：按扫描码记录已转发的按下，仅在对应按下已转发时才发抬起；IME/视图消费的按键不发孤立抬起，失焦或换会话清空记录。
- **物理 Ctrl+V 永不拦截**：固定透传 `0x16` 给 TUI（如 Claude Code 自行读剪贴板图片）；终端粘贴只走 `terminal.paste`。Ctrl+C 固定为有选区复制、无选区撤销排队输入并发 `\x03`。
- **`Qt::ImEnabled`**：仅在会话运行且挂载渲染消费者时为真；绑定会话、启停或消费者变化必须显式调用 `update(Qt::ImEnabled)`，否则 Windows 不摘除/恢复 IME 上下文，Ctrl+Space 无法正确分流。

## 4. 协议安全与渲染语义

- **安全边界**：关闭 `CSI 21 t` 标题报告（防攻击者把外部标题回显为输入）；OSC 52 仅允许写入（上限 8 MiB），`CLIPBOARD_READ` 只放行用户刚触发的一次 `granted` Kitty `CSI ? 5522 h` 粘贴事件，一律拒绝 OSC 52 `?` 与其他读取；Kitty 图形只接受 `t=d` 直接传输，拒绝文件/临时文件/共享内存介质。
- **颜色与属性**：`GhosttyEngine` 保留 `NONE`/`PALETTE 0..15` 语义标签以便动态换肤；SGR 8（conceal）留到渲染阶段只画背景，禁止改写成前景等于背景；SGR 2（dim）必须在对比度修正后再向背景混合。

## 5. 禁止反模式、不支持边界与 macOS 差异

- **禁止**：向 PTY 合成 `\x0c` 等控制字节触发重绘；在前端改写光标或缓冲区；猜测 conhost PID 注入调色板；在 `TerminalPresentationScheduler` 外另加发布定时器；修改 `libghostty-vt` 源码。
- **不支持**：进程重启/RIS 保留旧输出；Sixel；OSC 1337 / OSC 633；查找正则与全词；Kitty 动画与虚拟放置；放大窗口拉回历史。
- **macOS 差异**：未设 `AA_MacDontSwapCtrlAndMeta` 时，Qt 将 ⌘ 报为 Control、Control 报为 Meta，`translateKey` 与 `physicalMouseModifiers` 必须换回物理修饰键；⌘ 组合留给应用与菜单栏；Option 组合出字符按文本发送，未组合出字符时经 `macos_option_as_alt` 编为 Alt；`mac_pty_process` 共享单线程 `kqueue`，`stop()` 须对 shell 与 `tcgetpgrp` 前台作业进程组均发 `SIGHUP`（250 ms 后 `SIGKILL`）。
