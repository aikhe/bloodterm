<div align="center">

<img width="500" alt="bloodterm" src="https://github.com/user-attachments/assets/6697dfbc-403b-4410-b486-08b517c16413" />

**Fast, native GPU-accelerated terminal emulator written in <a href="https://github.com/anomalyco/blood">Blood</a>.**

[Install](#install) · [Configuration](docs/config.md) · [Documentation](#documentation) · [Development](docs/development.md)

</div>

<br>

Bloodterm is built on Blood's VT terminal engine and native UI stack. Compiling directly through LLVM with no garbage collector or runtime keeps startup, input latency, and memory minimal.

| Platform | Status / Needs |
| --- | --- |
| Windows 10/11 x86-64 | Available. Pre-built zip bundles ConPTY (`OpenConsole.exe` / `conpty.dll`). Building from source needs Blood 0.0.26, Clang 16+, and Visual Studio C++ build tools. |
| macOS | Planned (`pkg/desktop/mac` desktop integration in progress) |
| Linux | Planned (cross-platform `blood check` active in CI) |

> [!NOTE]
> **Built on [Blood](https://github.com/anomalyco/blood) (currently pre-alpha).** Expect breaking config changes and unsigned binaries.

## Install

### Download (Windows)

Download `Bloodterm-win-x64.zip` from [Releases](https://github.com/aikhe/bloodterm/releases) and extract it:

- **Portable:** run `bloodterm.exe` directly from the extracted folder.
- **Full install (Start menu + `PATH`):** run this inside the extracted folder:

```powershell
powershell -ExecutionPolicy Bypass -File install.ps1
```

This adds Bloodterm to the Start menu, puts `bloodterm` and `bmux` on `PATH` for new terminals, and registers uninstall in Windows Settings > Apps.

### Build from source

Requires [Blood](https://github.com/anomalyco/blood) 0.0.26, Clang 16 or newer, and the Visual Studio C++ build tools:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\install.ps1
```

## Documentation

- [Configuration](docs/config.md): settings, themes, layouts, CLI helpers, and keyboard shortcuts (`Ctrl+,` opens Settings in-app)
- [bmux (Experimental)](docs/bmux.md): experimental tmux-style CLI and TUI that shares sessions with Bloodterm
- [Development](docs/development.md): architecture, dev builds, test suites, and packaging

## Feedback & Bug Reports

[Open an issue](https://github.com/aikhe/bloodterm/issues/new) with your OS version and steps to reproduce.

## License

[MIT](LICENSE). Bloodterm originated from Blood's reference terminal, bterm. See [licenses/NOTICE.md](licenses/NOTICE.md) for third-party notices.
