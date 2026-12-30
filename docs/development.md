# Development

Install Blood 0.0.26, then fetch the libraries once.

```powershell
# Windows
blood pkg fetch
blood check
blood build --dev bloodterm.main -o build\bloodterm.exe
blood build launcher.main -o build\bloodterm.com
blood build --dev bmux_cli.main -o build\bmux.exe
```

```bash
# Linux x86-64 (requires Clang 19+, Wayland/X11/FreeType/HarfBuzz/Fontconfig/Vulkan dev libs, wgpu-native v29)
blood pkg fetch
blood check
FETCH_WGPU=1 bash scripts/package-linux.sh
```

`--dev` builds faster but prints output about three times slower. `scripts\install.ps1` (Windows) and `scripts/install.sh` (Linux) use release options.

## Architecture

1. **Session host:** When `persist_sessions = true` (or when using `bmux`), a [background process](../pkg/session/mux_host.blood) owns every shell, tab, and split. GUI windows and `bmux` clients attach over a user-scoped private IPC channel ([Windows named pipe](../pkg/pipe/win_pipe.blood) or [Linux Unix domain socket](../pkg/pipe/unix_pipe.blood) under `$XDG_RUNTIME_DIR/bloodterm` with `0600` permissions and `SO_PEERCRED` verification), so closing or restarting a window leaves shells running. By default (`persist_sessions = false`), Bloodterm connects each split directly to its local PTY without spawning the background host.
2. **Shell runtime:** On Windows, each split runs inside a bundled Microsoft [ConPTY](../pkg/session/console_win.c) runtime; on Linux, each split runs inside a POSIX PTY (`pkg/pty`) with `bash`/`zsh`/`fish` shell integration for working directory and prompt tracking.
3. **Terminal & renderer:** Blood's VT parser and native GPU renderer (Direct3D 11 / DirectWrite on Windows; Wayland/X11 + `wgpu-native` Vulkan + HarfBuzz/FreeType/Fontconfig on Linux) draw text, box-drawing, and inline images.
4. **UI chrome:** [Tabs, splits, search, and Settings](../src/ui/chrome.blood) are rendered directly by Bloodterm inside a native OS window.

## Layout

| Folder | Contents |
| --- | --- |
| `src` | The app: window, tabs, settings, and shortcuts |
| `apps/bmux` | bmux library (CLI, TUI, and `bmux mcp`) |
| `apps/bmux-cli` | Standalone `bmux` executable entry point (`bmux_cli.main`) |
| `apps/launcher` | The small Windows console wrapper (`bloodterm.com`) for `bloodterm.exe` |
| `pkg/session` | Session host, protocol, split layout, and project search |
| `pkg/pipe` | Same-user IPC (Windows named pipes, Linux Unix domain sockets) and detached launcher |
| `pkg/desktop` | Title bar, Fontconfig/DirectWrite fonts, `xdg-open`, notifications, and OS desktop features |

Layout inside `src`:

| Path | Contents |
| --- | --- |
| `main`, `app` | Startup, main loop, and shared app state |
| `cli/` | Argument parsing (`args`), `+` CLI info commands (`cli_cmds`), and parent console attachment |
| `config/` | TOML config, themes, keymaps, shortcuts, and settings model/editing |
| `ui/` | Top bar, chrome, overlays, fonts, look, frame rendering, and pane edges |
| `runtime/` | Input, actions, windows, panes, shells, worker loop, transport, stdio, and headless screenshots |
| `session/` | Session host bridge, ops/events, coding-agent status, and notifications |

The other libraries are pinned to one commit of [aikhe/blood](https://github.com/aikhe/blood/tree/fast-windows). To change them, push to that branch, update every `rev` in the `package.blood` files, and run `blood pkg lock`.

## Tests

```powershell
blood test src/
blood test apps/bmux/
blood test pkg/desktop/
blood test pkg/pipe/
blood test pkg/session/   # on its own, it measures time
```

## Packaging

- Windows: `scripts\package.ps1` builds `build\bloodterm-<version>-windows-x64.zip` and, when Inno Setup 6 (`ISCC.exe`) is installed, `build\bloodterm-<version>-windows-x64-setup.exe`.
- Linux (x86-64 and ARM64): `FETCH_WGPU=1 bash scripts/package-linux.sh` builds `build/bloodterm-<version>-linux-<arch>.tar.gz` (with stripped `bloodterm` and `lib/libwgpu_native.so`, `$ORIGIN/lib` rpath, `install.sh`, `uninstall.sh`, icon, and `.desktop` file) plus the standalone `build/bmux-<version>-linux-<arch>.tar.gz` archive (set `BUILD_BMUX=0` to skip `bmux`). Add `BUILD_DEB=1` and/or `BUILD_APPIMAGE=1 FETCH_APPIMAGETOOL=1` to also build `.deb` and `.AppImage` packages for `bloodterm`.
- See [.github/RELEASING.md](../.github/RELEASING.md) for the release and draft-publishing workflow.
