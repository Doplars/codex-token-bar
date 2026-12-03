# Codex Composer Meter

**English** · [简体中文](README.zh-CN.md)

A lightweight (~2.3 MB), standalone **C++20 / Win32 / Direct2D + DirectWrite** token & context meter for the **official OpenAI Codex Desktop app on Windows (x64)**. It requires no .NET runtime, no Electron injection, and no background tray daemon.

![Docked status strip inside the Codex Composer toolbar](docs/images/composer-strip.png)

![Floating history panel directly above the status strip](docs/images/history-panel.png)

---

## Features

- **In-toolbar docking**: Uses Windows UI Automation to locate the empty span inside the Codex Composer bottom toolbar and centers a transparent, non-activating status strip (`WS_EX_NOACTIVATE`) without blocking IME composition or stealing focus. Automatically falls back below the Composer card when the toolbar is too narrow, and progressively hides lower-priority segments (`Cache → Speed → Session → Context → Turn`).
- **Hover / Click / Wheel history panel**: Hovering the status strip fades in (120 ms) a rounded Direct2D/DirectWrite floating panel anchored directly above the status bar, showing:
  - Session cumulative tokens
  - Active context window usage (`%` + progress bar, turning amber at ≥ 80% and red at ≥ 90%)
  - Last completed assistant message output speed (`tok/s`, strictly excluding tool-call and user-wait intervals)
  - Per-turn history table (`Input`, `Output`, `Cache Hit %` + mini bar)
  - Direct mouse-wheel scrolling while hovering either the status strip or the panel, plus click-to-pin.
- **Right-click menu**: Toggle compact `···` hidden mode, opacity (`100% / 90% / 80% / 70%`), theme (`Follow Codex / Follow System / Light / Dark`), language (`Follow Codex / Follow System / 中文 / English`, automatically detecting Codex's UI language from the Composer toolbar), or exit. Preferences persist in `%LOCALAPPDATA%\CodexComposerMeter.json`.
- **Auto-hide on non-Codex views**: Automatically hides when switching to non-Codex chats (e.g., standard ChatGPT Chat/Work views without local Codex JSONL logs) and reappears when returning to a Codex session.
- **Auto-start & zero-idle watch mode (`--watch`)**:
  - Run `CodexComposerMeter.exe` directly to launch Codex together with the meter, or pass `--attach` to attach to an already-open Codex window.
  - Run [`native/autostart.ps1`](native/autostart.ps1) (or start `CodexComposerMeter.exe --watch` at login) for a pure Win32 `EVENT_SYSTEM_FOREGROUND` sentinel (< 1 MB idle RAM, 0% CPU, no COM/D2D/UIA loaded) that automatically launches `--attach` whenever you open Codex from any entry point; the meter itself exits automatically when all Codex windows close. Use `.\autostart.ps1 -Uninstall` or `--unwatch` to stop and remove it.

---

## Quick Start

- **Auto-start with official Codex (recommended)**: Run `.\native\autostart.ps1` once in PowerShell to register the lightweight `--watch` sentinel at login (uninstall anytime with `.\native\autostart.ps1 -Uninstall`).
- **Manual run**: Launch [`native/CodexComposerMeter.exe`](native/CodexComposerMeter.exe) directly (or pass `--attach` if Codex is already open).
- See [`native/使用说明.md`](native/使用说明.md) for detailed usage and diagnostic flags (`--probe`, `--inspect`).

---

## Build & Verify (Windows x64 / LLVM-MinGW)

```powershell
cd native
.\build.ps1 -Compiler 'clang++'
.\test-usage.ps1
```

---

## Credits & License

- MIT Licensed — see [`LICENSE`](LICENSE).
- Uses [`nlohmann/json`](native/vendor/json.hpp) (MIT).
- Protocol & TPS exclusion methodology inspired by [dongyue-19/codex-statusbar](https://github.com/dongyue-19/codex-statusbar) (MIT); the entire native C++20/Win32/Direct2D implementation and UI were written independently.
