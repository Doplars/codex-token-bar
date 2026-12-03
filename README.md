# Codex Token Bar

**English** · [简体中文](README.zh-CN.md)

See token usage and context usage right below the chat input in Codex for Windows. Hover to see token counts and cache hits for each turn.

A standalone ~2.3 MB native Windows x64 tool (C++20 / Win32 / Direct2D + DirectWrite) with **automatic Chinese / English UI switching** — no .NET runtime, no host injection.

![Codex Token Bar UI Preview](docs/images/preview-en.jpg)

---

## Features

- **In-toolbar docking**: Uses Windows UI Automation to locate the empty span inside the Codex Composer bottom toolbar and centers a transparent, non-activating status strip (`WS_EX_NOACTIVATE`) without blocking IME composition or stealing focus. When the toolbar narrows, lower-priority segments hide in order (`Cache → Speed → Session → Context`), keeping `Turn` last (clipped with ellipsis if space is still insufficient). If no wide enough toolbar gap is found, the strip falls back below the Composer card.
- **Hover / Click / Wheel history panel**: Hovering the status strip fades in (120 ms) a rounded Direct2D/DirectWrite floating panel anchored directly above the status bar, showing:
  - Session cumulative tokens
  - Active context window usage (`%` + progress bar, turning amber at ≥ 80% and red at ≥ 90%)
  - Average output speed (`tok/s`) of the latest completed assistant text segment with valid timing (≥ 250 ms) in the turn
  - Per-turn history table (`Input`, `Output`, and `Cache Hit` token count, percentage, and mini bar)
  - Direct mouse-wheel scrolling while hovering either the status strip or the panel, plus click-to-pin.
- **Bilingual UI & right-click menu**: Automatically switches between Chinese and English UI to match Codex's toolbar language (or system language when unknown), with manual override in the right-click menu (`Follow Codex / Follow System / 中文 / English`), along with compact `···` hidden mode, opacity (`100% / 90% / 80% / 70%`), theme (`Follow Codex / Follow System / Light / Dark`), and exit. Preferences persist in `%LOCALAPPDATA%\CodexComposerMeter.json`.
- **Auto-hide on non-Codex views**: Automatically hides when switching to non-Codex chats (e.g., standard ChatGPT Chat/Work views without local Codex JSONL logs) and reappears when returning to a Codex session.
- **Auto-start & event-driven watch mode (`--watch`)**:
  - Run `CodexComposerMeter.exe` directly to launch Codex together with the meter, or pass `--attach` to attach to an already-open Codex window. The meter exits automatically after Codex exits.
  - Run [`native/autostart.ps1`](native/autostart.ps1) (or start `CodexComposerMeter.exe --watch` at login) for an event-driven sentinel using Windows `EVENT_SYSTEM_FOREGROUND`: it waits on system messages with no polling timer and does not initialize COM, Direct2D, DirectWrite, or UI Automation in watch mode. Whenever Codex is opened from any entry point, it launches `--attach`; after Codex exits, the meter exits while the sentinel keeps waiting for the next launch.
  - **Stopping vs. uninstalling**: `CodexComposerMeter.exe --unwatch` stops only the currently running sentinel (it will still start on next login). Run `.\native\autostart.ps1 -Uninstall` to both stop the sentinel and remove the login Startup shortcut.

---

## Quick Start

1. Download the latest zip from [Releases](https://github.com/Doplars/codex-token-bar/releases) (or clone this repo) and extract it to the folder where you want to keep it permanently (the Startup shortcut created by `autostart.ps1` points to `CodexComposerMeter.exe` in its current path).
2. **Auto-start at login with official Codex (recommended)**: Open PowerShell in the extracted folder and run `.\autostart.ps1` (or `.\native\autostart.ps1` from the repo root) once to register the `--watch` sentinel at login (remove permanently anytime with `-Uninstall`).
3. **Manual run**: Launch [`native/CodexComposerMeter.exe`](native/CodexComposerMeter.exe) directly (or pass `--attach` if Codex is already open).
4. See [`native/使用说明.md`](native/使用说明.md) (Chinese) for detailed usage and diagnostic flags (`--probe`, `--inspect`).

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
- Protocol & TPS methodology inspired by [dongyue-19/codex-statusbar](https://github.com/dongyue-19/codex-statusbar) (MIT); the entire native C++20/Win32/Direct2D implementation and UI were written independently.
