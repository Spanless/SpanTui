# ConPTY 来源与校验

随发布制品分发的 `conpty.dll` 与 `OpenConsole.exe`（运行时约束见 [终端不变量](../terminal.md)）。

- **NuGet 包**：[Microsoft.Windows.Console.ConPTY](https://www.nuget.org/packages/Microsoft.Windows.Console.ConPTY) `1.25.260930003`（Windows 10 1809 / 10.0.17763+，文件版本 `1.25.2609.30003`，Microsoft Corporation Authenticode 签名）
- **上游仓库**：[microsoft/terminal](https://github.com/microsoft/terminal)
- **开源许可证**：MIT License（正文位于 `src/terminal/vendor/conpty/LICENSE`）

| 文件 | 包内路径 | SHA-256 |
| --- | --- | --- |
| `.nupkg` | — | `02B07B349AF66D801159BDF9E440D4A1CE78BB951F37FC8609731665AFDAE7EE` |
| `conpty.dll` | `runtimes/win-x64/native/conpty.dll` | `FEEEF341D891643C62D30B6B07800BC70F0BC148F44CB8C3BEE84AA557AE805A` |
| `OpenConsole.exe` | `build/native/runtimes/x64/OpenConsole.exe` | `3D66B23D0A71BB8EED2B77EDC8B9DF9BF54CE6C8FB74C863A30E760997F80586` |

- **更新**：运行 `python dev.py vendor conpty --version <版本>`（校验微软签名并更新 `src/terminal/vendor/conpty/x64/`），随后同步上表版本与 SHA-256。
