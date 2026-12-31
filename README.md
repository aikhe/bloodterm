<div align="center">

<img width="500" alt="bloodterm" src="https://github.com/user-attachments/assets/6697dfbc-403b-4410-b486-08b517c16413" />

**Fast, native GPU-accelerated terminal emulator written in <a href="https://github.com/anomalyco/blood">Blood</a>.**

[Install](#install) · [Configuration](docs/config.md) · [Documentation](#documentation) · [Development](docs/development.md)

</div>

<br>

Bloodterm is built on Blood's VT terminal engine and native UI stack. Compiling directly through LLVM with no garbage collector or runtime keeps startup, input latency, and memory minimal.

| Platform | Status / Needs |
| --- | --- |
| Windows 10/11 x86-64 | Available. Pre-built installer (`setup.exe`) and portable zip bundle ConPTY (`OpenConsole.exe` / `conpty.dll`). Building from source needs Blood 0.0.28, Clang 16+, and Visual Studio C++ build tools. |
| Linux x86-64 / ARM64 | Available (Wayland with X11 fallback, Vulkan via bundled `wgpu-native`). Pre-built `.deb`, `.AppImage`, and `.tar.gz` packages include `bloodterm` and desktop integration, and standalone `bmux` is published as a separate `.tar.gz` archive (releases after `v0.1.1` target glibc 2.35+ / Ubuntu 22.04 LTS / Debian 12+; `v0.1.1` and earlier require glibc 2.38+). Building from source needs Blood 0.0.28, Clang 19+, Vulkan/Wayland/X11/FreeType/HarfBuzz/Fontconfig dev libs, and `wgpu-native` v29. |
| macOS | Planned (`pkg/desktop/mac` desktop integration in progress) |

> [!NOTE]
> **Built on [Blood](https://github.com/anomalyco/blood) (currently pre-alpha).** Expect breaking config changes and unsigned binaries.

## Install

### Download (Windows)

Download from [Releases](https://github.com/aikhe/bloodterm/releases):

- **Installer:** run `bloodterm-<version>-windows-x64-setup.exe` for Start menu shortcuts, `PATH` integration, and Windows Settings > Apps uninstall.
- **Portable:** extract `bloodterm-<version>-windows-x64.zip` and run `bloodterm.exe` directly, or run `install.ps1` inside the extracted folder:

```powershell
powershell -ExecutionPolicy Bypass -File install.ps1
```

### Download (Linux x86-64 / ARM64)

Download from [Releases](https://github.com/aikhe/bloodterm/releases):

- **Debian / Ubuntu (`.deb`):**
  ```bash
  sudo apt install ./bloodterm-0.1.1-amd64.deb   # or arm64
  ```
- **AppImage:** make `bloodterm-0.1.1-x86_64.AppImage` (or `arm64`) executable and run it directly.
- **Tarball:** extract and run `./bloodterm` directly or install into `~/.local`:
  ```bash
  tar -xzf bloodterm-0.1.1-linux-x64.tar.gz      # or linux-arm64
  cd bloodterm-0.1.1-linux-x64
  ./install.sh
  ```
- **Standalone `bmux` (optional):** download `bmux-0.1.1-linux-x64.tar.gz` (or `linux-arm64`) and install `bmux` to `~/.local/bin/bmux` (or pass `--with-bmux` when installing from source).

**Linux runtime requirements (pre-built binaries):**

- **glibc:** 2.35 or newer for releases after `v0.1.1` (built in Ubuntu 22.04 LTS; compatible with Ubuntu 22.04+, Debian 12+, Fedora, Arch, etc.). Published `v0.1.1` and earlier binaries were built on Ubuntu 24.04 and require glibc 2.38+.
- **`bloodterm` shared libraries (`.tar.gz` / `.AppImage`):** `libgcc_s` (GCC 12+ on x64), `libwayland-client` (`wayland-client`), `libxkbcommon` (`xkbcommon`), `libxcb` (`xcb`), `libxcb-randr` (`xcb-randr`), `libharfbuzz` (`harfbuzz`), `libfreetype` (`freetype`), `libfontconfig` (`fontconfig`), and a Vulkan loader/driver (`libvulkan`). Optional `libdbus-1` enables D-Bus notifications and file-manager reveal (falls back to `notify-send` / `xdg-open`). The `.deb` package declares these runtime dependencies automatically, and `libwgpu_native.so` is bundled.
- **`bmux`:** `libc.so.6` only (glibc 2.35+ for releases after `v0.1.1`, 2.38+ for `v0.1.1` and earlier) — no display server, font, or Vulkan libraries required.

### Build from source

**Windows** — requires [Blood](https://github.com/anomalyco/blood) 0.0.28, Clang 16+, and Visual Studio C++ build tools:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\install.ps1
```

**Linux x86-64** — requires [Blood](https://github.com/anomalyco/blood) 0.0.28, Clang 19+, Wayland/X11/Fontconfig/FreeType/HarfBuzz/Vulkan development libraries, and `patchelf` (`install.sh` automatically fetches `wgpu-native` v29 when not already installed):

```bash
bash scripts/install.sh              # Bloodterm only
bash scripts/install.sh --with-bmux  # Bloodterm + standalone bmux
```

## Documentation

- [Configuration](docs/config.md): settings, themes, layouts, CLI helpers, and keyboard shortcuts (`Ctrl+,` opens Settings in-app)
- [bmux (Experimental)](docs/bmux.md): experimental tmux-style CLI and TUI that shares sessions with Bloodterm
- [Development](docs/development.md): architecture, dev builds, test suites, and packaging

## Feedback & Bug Reports

[Open an issue](https://github.com/aikhe/bloodterm/issues/new) with your OS version and steps to reproduce.

## License

[MIT](LICENSE). Bloodterm originated from Blood's reference terminal, bterm. See [licenses/README.md](licenses/README.md) for third-party notices.
