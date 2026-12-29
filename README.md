<div align="center">
  <h1>
    <img src="assets/bloodterm.svg" alt="Bloodterm" width="128" height="128" />
    <br>Bloodterm<br>
  </h1>
  <p>
    Fast, native GPU-accelerated terminal emulator written in <a href="https://github.com/anomalyco/blood">Blood</a>.<br />
    Built for low latency, minimal memory, and everyday speed.
  </p>
  <p>
    <a href="#about">About</a> ·
    <a href="#install">Install</a> ·
    <a href="#documentation">Documentation</a> ·
    <a href="docs/development.md">Development</a>
  </p>
</div>

## About

Bloodterm is a GPU-accelerated terminal emulator written in [Blood](https://github.com/anomalyco/blood), built on Blood's VT terminal engine and native UI stack. Compiling directly through LLVM with no garbage collector or runtime keeps startup, input latency, and memory minimal.

| Platform | Status | Notes |
| --- | --- | --- |
| **Windows 10 / 11 (x64)** | Available | Direct3D 11, DirectWrite, bundled ConPTY |
| **macOS** | Planned | Desktop integration in progress (`pkg/desktop/mac`) |
| **Linux** | Planned | Cross-platform checks active in CI |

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
