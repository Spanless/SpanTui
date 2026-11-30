# 安全边界

## 1. 路径约束

- `FileTreeModel`、`EditorController`、`DocumentManager` 所有路径先经 `QDir::cleanPath`/`canonicalFilePath` 规范化，拒绝 `..` 段，必须位于当前 `projectRoot` 内。
- 创建或重命名拒绝 Windows 保留设备名（`CON`、`PRN`、`AUX`、`NUL`、`COM1..9`、`LPT1..9`）及变体；批量替换跳过符号链接与重解析点。

## 2. 外部进程与参数转义

- 子进程参数一律通过 `QStringList` 传递，禁止拼接 `cmd /c` 字符串；查找外部工具忽略相对 `PATH` 条目（防资源管理器菜单启动时劫持 CWD）。
- **SSH**：主机、用户、端口、私钥路径经 `checkEndpoint()` 校验（拒绝 `-` 开头、空白、引号、`%` 等），以独立 argv 传递并在主机名前加 `--`；远程 shell 路径经 `shellQuote()`，sftp 操作数经 `sftpQuote()`。
- **脚本与打开方式**：文件树运行脚本只允许项目内本地绝对路径与平台白名单扩展名（Win `.bat/.cmd/.ps1`；macOS `.sh/.command/.bash/.zsh`），拒绝双引号与换行并以单引号字面量传参；“打开方式”仅启动 `OpenTargetRegistry` 本轮探测到的可执行文件。
- **Git**：只读为主，写命令仅限 `GitWorktreeCommands` 的 `worktree add`/`worktree remove`（`--force` 仅在用户确认 Git 拒绝原因后发出）；使用 `core::toolExecutable` 绝对路径（要求 Git ≥ 2.16），参数经 `QStringList` 且路径/引用置于 `--` 后并经 `resolveWorktreePath`/`isSafeGitRef`/`isSafeGitObjectId` 校验；所有 Git 进程强制带 `GIT_OPTIONAL_LOCKS=0`；错误输出脱敏远程 URL 令牌。

## 3. Markdown 远程内容与 SSRF

- 以 GFM + `MarkdownNoHTML` 装载，raw HTML 经有界适配器过滤主动标签、事件属性、style 与危险 URL。
- `MarkdownRemoteImageLoader` 的 `isPublicAddress` 拒绝 `127.0.0.0/8`、`10.0.0.0/8`、`100.64.0.0/10`、`172.16.0.0/12`、`192.168.0.0/16`、`198.18.0.0/15`、`169.254.0.0/16`、`fc00::/7`、`fe80::/10`、`::1`。
- 每次重定向重校验 URL、DNS 与地址，禁止 HTTPS 降级；连接固定（DNS pin）到已校验 IP 并保留原 Host/SNI。
- 预算上限：单图 10 MiB、总解码/缓存 64 MiB、单边 8192 px / 总 1600 万像素、并发 3、重定向 3。

## 4. 本地管道与凭据保护

- **本地管道**：ConPTY 管道由 `OwnerOnlyPipeSecurity` 设置仅含当前用户 SID 的 DACL；`SshAskpassBroker` 管道设 `QLocalServer::UserAccessOption`，仅应答本进程签发且未撤销的令牌。
- **凭据存储**：Windows 用 DPAPI（当前用户作用域 + 固定熵）密文存入 `remote_hosts`；macOS 未签名构建改用数据根下仅当前用户可读写（`0600`）的密钥文件 `ProductPaths::credentialKeyPath()`（AES-256-CBC + HMAC-SHA256）——弱于 DPAPI（可读数据根即可同时拿到密钥与密文，仅接受本机自用；密钥文件损坏或不可读时禁止覆盖）。
- **私钥副本**：导入到 `<root>/ssh-keys/<hostId>` 时直接以仅当前用户可访问的 DACL/`0600` 创建，同目录原子改名保留权限；明文仅驻留内存与一次 askpass 往返，不进日志、`MessageCenter` 或 QML。

## 5. 零敏感日志

- 诊断、心跳、崩溃与视口追踪日志（`hang-latest.log`、`crash.log`、`viewport.jsonl`）只记录枚举、代次与计数，绝不记录终端输出、按键、用户代码或凭据。
