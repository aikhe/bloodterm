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
| Linux x86-64 | Available (Wayland with X11 fallback, Vulkan via bundled `wgpu-native`). Pre-built tarball includes `bloodterm`, `bmux`, `install.sh`, and a `.desktop` entry. Building from source needs Blood 0.0.26, Clang 19+, Vulkan/Wayland/X11/FreeType/HarfBuzz/Fontconfig dev libs, and `wgpu-native` v29. |
| macOS | Planned (`pkg/desktop/mac` desktop integration in progress) |

> [!NOTE]
> **Built on [Blood](https://github.com/anomalyco/blood) (currently pre-alpha).** Expect breaking config changes and unsigned binaries.

## Install

### Download (Windows)

Download `bloodterm-<version>-windows-x64.zip` from [Releases](https://github.com/aikhe/bloodterm/releases) and extract it:

- **Portable:** run `bloodterm.exe` directly from the extracted folder.
- **Full install (Start menu + `PATH`):** run this inside the extracted folder:

```powershell
powershell -ExecutionPolicy Bypass -File install.ps1
```

This adds Bloodterm to the Start menu, puts `bloodterm` and `bmux` on `PATH` for new terminals, and registers uninstall in Windows Settings > Apps.

### Download (Linux x86-64)

Download `bloodterm-<version>-linux-x64.tar.gz` from [Releases](https://github.com/aikhe/bloodterm/releases) and extract it:

```bash
tar -xzf bloodterm-0.1.0-linux-x64.tar.gz
cd bloodterm-0.1.0-linux-x64
./install.sh
```

This installs `bloodterm` and `bmux` into `~/.local/share/bloodterm` (symlinked into `~/.local/bin`) along with the desktop launcher entry and icon. You can also run `./bloodterm` or `./bmux` directly from the extracted directory without installing.

### Build from source

**Windows** — requires [Blood](https://github.com/anomalyco/blood) 0.0.26, Clang 16+, and Visual Studio C++ build tools:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\install.ps1
```

**Linux x86-64** — requires [Blood](https://github.com/anomalyco/blood) 0.0.26, Clang 19+, Wayland/X11/Fontconfig/FreeType/HarfBuzz/Vulkan development libraries, and `patchelf` (`install.sh` automatically fetches `wgpu-native` v29 when not already installed):

```bash
bash scripts/install.sh
```

## Documentation

- [Configuration](docs/config.md): settings, themes, layouts, CLI helpers, and keyboard shortcuts (`Ctrl+,` opens Settings in-app)
- [bmux (Experimental)](docs/bmux.md): experimental tmux-style CLI and TUI that shares sessions with Bloodterm
- [Development](docs/development.md): architecture, dev builds, test suites, and packaging

## Feedback & Bug Reports

[Open an issue](https://github.com/aikhe/bloodterm/issues/new) with your OS version and steps to reproduce.

## License

[MIT](LICENSE). Bloodterm originated from Blood's reference terminal, bterm. See [licenses/README.md](licenses/README.md) for third-party notices.
