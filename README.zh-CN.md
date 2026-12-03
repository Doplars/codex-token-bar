# Codex Composer Meter

**简体中文** · [English](README.md)

面向 **Windows x64 官方 OpenAI Codex 桌面端** 的轻量级（约 2.3 MB）独立原生用量条，基于 **C++20 / Win32 / Direct2D + DirectWrite** 编写。不注入宿主进程，不需要 .NET 运行时，也无需后台常驻托盘。

![嵌入 Codex 输入框底部工具栏的状态条](docs/images/composer-strip.png)

![悬停状态条直接弹出的悬浮历史面板](docs/images/history-panel.png)

---

## 核心特性

- **工具栏内嵌居中**：通过 Windows UI Automation 识别 Codex 输入框底部工具栏空隙并居中停靠；采用免激活透明分层窗口（`WS_EX_NOACTIVATE` + `UpdateLayeredWindow`），不抢焦点、不打断中文输入法组词。窗口变窄时按「缓存 → 速度 → 会话 → 上下文 → 本轮」依次收起，无法识别空隙时自动回退到卡片下方。
- **悬停即显悬浮历史面板**：鼠标移到状态条上即以 120 ms 淡入正上方的圆角历史面板，展示：
  - **会话累计** Token
  - **上下文窗口**占比与迷你进度条（≥ 80% 橙色提醒，≥ 90% 红色警告）
  - **上段输出速度**（`tok/s`，仅统计已完成的助手正文片段，严格排除工具执行与等待耗时）
  - **逐轮历史明细**（输入、输出、缓存命中量与命中率进度条）
  - 鼠标停在**状态条或面板上**均可直接滚轮翻页，左击状态条可固定/取消固定。
- **右击设置菜单**：支持隐藏数字（缩为极简 `···` 随时悬停或右击恢复）、四档不透明度（`100% / 90% / 80% / 70%`）、四档主题（`跟随 Codex / 跟随系统 / 浅色 / 深色`）、四档语言（`跟随 Codex / 跟随系统 / 中文 / English`，默认自动识别 Codex 工具栏界面语言）及退出；配置保存在 `%LOCALAPPDATA%\CodexComposerMeter.json`。
- **非 Codex 会话自动隐藏**：切到无本地 Codex JSONL 日志的普通 Chat / Work 对话时自动隐藏状态条，切回 Codex 会话自动恢复。
- **随 Codex 自动启停（`--watch` 哨兵模式）**：
  - 直接运行 `CodexComposerMeter.exe` 会同时拉起官方 Codex（加 `--attach` 仅附着已打开的窗口），所有 Codex 窗口关闭后用量条自动退出。
  - 运行 [`native/autostart.ps1`](native/autostart.ps1)（或开机启动 `CodexComposerMeter.exe --watch`）可启用纯 Win32 `EVENT_SYSTEM_FOREGROUND` 事件哨兵（不加载 COM/D2D/UIA，空闲 0% CPU、内存 < 1 MB）；此后无论从开始菜单、任务栏还是协议链接打开官方 Codex，都会自动拉起用量条，关闭 Codex 后用量条照常自动退出。执行 `.\autostart.ps1 -Uninstall` 或 `--unwatch` 可一键停用并移除开机启动。

---

## 快速使用

- **随官方 Codex 自动启停（推荐）**：在 PowerShell 中运行一次 `.\native\autostart.ps1` 即可注册开机启动并拉起 `--watch` 哨兵（随时可用 `.\native\autostart.ps1 -Uninstall` 移除）。
- **手动启动**：直接运行 [`native/CodexComposerMeter.exe`](native/CodexComposerMeter.exe)（已有 Codex 窗口时可加 `--attach`）。
- 详细操作与 `--probe` / `--inspect` 诊断参数见 [`native/使用说明.md`](native/使用说明.md)。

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
- 本地会话协议与排除工具等待的 TPS 统计思路参考自 [dongyue-19/codex-statusbar](https://github.com/dongyue-19/codex-statusbar)（MIT）；原生 C++20/Win32/Direct2D 实现与交互界面均独立编写。
