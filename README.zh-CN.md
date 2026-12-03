# Codex Token 用量条（Codex Token Bar）

**简体中文** · [English](README.md)

在 Windows 版 Codex 的输入框下沿查看 Token 用量和上下文占比。鼠标悬停，即可查看每轮的输入、输出和缓存命中明细。

约 2.3 MB 独立原生工具（C++20 / Win32 / Direct2D + DirectWrite），支持**中英文界面自动与手动切换**，不注入宿主进程，也不需要 .NET 运行时。

![Codex Token 用量条界面预览](docs/images/preview-zh.jpg)

---

## 核心特性

- **工具栏内嵌居中**：通过 Windows UI Automation 识别 Codex 输入框底部工具栏空隙并居中停靠；采用免激活透明分层窗口（`WS_EX_NOACTIVATE` + `UpdateLayeredWindow`），不抢焦点、不打断中文输入法组词。窗口变窄时依次收起「缓存 → 速度 → 会话 → 上下文」，最后保留「本轮」（空间仍不足时截断省略）；找不到足够宽的工具栏空隙时，自动回退到输入框卡片下方。
- **悬停即显悬浮历史面板**：鼠标移到状态条上即以 120 ms 淡入正上方的圆角历史面板，展示：
  - **会话累计** Token
  - **上下文窗口**占比与迷你进度条（≥ 80% 橙色提醒，≥ 90% 红色警告）
  - **上段输出速度**（`tok/s`，统计本轮最近一个具有有效计时且耗时 ≥ 250 ms 的已完成助手正文片段的平均输出速度）
  - **逐轮历史明细**（输入、输出、缓存命中 Token 数、命中率百分比与进度条）
  - 鼠标停在**状态条或面板上**均可直接滚轮翻页，左击状态条可固定/取消固定。
- **中英文界面切换与右击菜单**：支持中英文双语界面，默认自动识别 Codex 工具栏界面语言（无法识别时回退系统语言），也可在右键菜单手动切换（`跟随 Codex / 跟随系统 / 中文 / English`）；同时支持隐藏数字（缩为极简 `···` 随时悬停或右击恢复）、四档不透明度（`100% / 90% / 80% / 70%`）、四档主题（`跟随 Codex / 跟随系统 / 浅色 / 深色`）及退出。配置保存在 `%LOCALAPPDATA%\CodexComposerMeter.json`。
- **非 Codex 会话自动隐藏**：切到无本地 Codex JSONL 日志的普通 Chat / Work 对话时自动隐藏状态条，切回 Codex 会话自动恢复。
- **随 Codex 自动启停（`--watch` 监听模式）**：
  - 直接运行 `CodexComposerMeter.exe` 会同时拉起官方 Codex（加 `--attach` 仅附着已打开的窗口）；Codex 退出后，用量条自动退出。
  - 运行 [`native/autostart.ps1`](native/autostart.ps1)（或在登录时启动 `CodexComposerMeter.exe --watch`）可启用基于 Windows `EVENT_SYSTEM_FOREGROUND` 前台窗口事件的监听器：空闲时等待系统消息，无定时轮询，监听模式也不初始化 COM / Direct2D / DirectWrite / UI Automation。无论从开始菜单、任务栏还是协议链接打开 Codex 都会自动拉起用量条；Codex 退出后用量条自动退出，监听器继续等待下次打开。
  - **临时停止与永久停用**：`CodexComposerMeter.exe --unwatch` 仅结束当前运行中的监听器（下次登录仍会启动）；执行 `.\native\autostart.ps1 -Uninstall` 会同时停止监听器并移除当前用户的登录启动快捷方式。

---

## 快速使用

1. 从 [Releases](https://github.com/Doplars/codex-token-bar/releases) 下载最新压缩包（或直接克隆本仓库），解压到准备长期保留的目录（登录启动快捷方式指向当前目录中的 `CodexComposerMeter.exe`）。
2. **随官方 Codex 登录自启（推荐）**：在解压目录打开 PowerShell 运行一次 `.\autostart.ps1`（若在仓库根目录则运行 `.\native\autostart.ps1`）即可注册登录时启动并拉起 `--watch` 监听器；如需永久停用，加 `-Uninstall` 参数运行即可。
3. **手动启动**：直接运行 [`native/CodexComposerMeter.exe`](native/CodexComposerMeter.exe)（已有 Codex 窗口时可加 `--attach`）。
4. 详细操作与 `--probe` / `--inspect` 诊断参数见 [`native/使用说明.md`](native/使用说明.md)。

---

## 本地编译与测试（Windows x64 / LLVM-MinGW）

```powershell
cd native
.\build.ps1 -Compiler 'clang++'
.\test-usage.ps1
```

---

## 致谢与许可

- 基于 MIT 协议开源，详见 [`LICENSE`](LICENSE)。
- 内置单头文件 JSON 解析库 [`nlohmann/json`](native/vendor/json.hpp)（MIT）。
- 本地会话协议与 TPS 统计思路参考自 [dongyue-19/codex-statusbar](https://github.com/dongyue-19/codex-statusbar)（MIT）；原生 C++20/Win32/Direct2D 实现与交互界面均独立编写。
