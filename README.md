# Bloodterm

A terminal for Windows with tabs, splits, and shells that keep running after you close the window. Written in [Blood](https://github.com/anomalyco/blood).

> Comes with [bmux](#bmux), a tmux for Windows that shares its sessions.

## Install

Download the zip from the [latest release](https://github.com/aikhe/bloodterm/releases/latest), unpack it, and run this in the folder:

```powershell
powershell -ExecutionPolicy Bypass -File install.ps1
```

It adds Bloodterm to the Start menu and the `bloodterm` and `bmux` commands to new terminals. `bloodterm.exe` also runs without installing. The files are unsigned, so Windows may warn before the first start. Uninstall from Windows Settings > Apps.

## How it works

1. **Host.** A [background process](pkg/session/mux_host.blood) owns every shell, tab, and split. Windows are clients that connect to it over a [private pipe](pkg/pipe/win_pipe.blood), so closing or crashing one leaves the shells running.
2. **Shells.** Each split runs in Microsoft's [ConPTY](pkg/session/console_win.c). PowerShell reports its folder and prompts, so new splits open where you are.
3. **Terminal.** Blood's terminal engine parses the output, and its Direct3D renderer draws the text. Both come from a [fork](https://github.com/aikhe/blood/tree/fast-windows) with a faster Windows renderer.
4. **Window.** [Tabs, splits, and settings](src/chrome.blood) are drawn by the app. Windows still draws its own minimize, maximize, and close buttons.

## Settings

`Ctrl+,` opens the settings. They live in `%APPDATA%\bloodterm\config.toml`, which reloads when you save it.

```toml
font_family = "JetBrainsMono Nerd Font"
background_opacity = 0.9
background_blur = "acrylic"
tab_bar_position = "left"
window_padding_x = 8

[colors]
background = "#101010"

[keys]
"ctrl+alt+right" = "next_tab"
```

[All settings](docs/config.md) · [Layouts and themes](docs/config.md#layouts)

## Keys

| Keys | Action |
| --- | --- |
| `Ctrl+Shift+P` | Find tabs, sessions, Git projects, and commands |
| `Ctrl+Shift+T`, `Ctrl+Shift+W` | Open a tab, close a split or tab |
| `Ctrl+Tab`, `Alt+1` to `Alt+9` | Switch tabs |
| `Ctrl+Shift+O`, `Ctrl+Shift+E` | Split to the right, split down |
| `Ctrl+Shift+arrows` | Move between splits |
| `Ctrl+Shift+F` | Search the output |

`bloodterm +list-keybinds` prints the rest. Change them in the settings or the config file.

## bmux

```powershell
bmux              # open the last session, or start one here
bmux pick         # pick a session or Git project
bmux split -h     # split the current pane
```

`Ctrl+B` starts every shortcut, and `Ctrl+B ?` lists them. A session started in Bloodterm opens in bmux with the same tabs and splits, and the other way around. [Commands and settings](docs/bmux.md)

## Build

Needs Blood 0.0.23, Clang 16 or newer, and the Visual Studio C++ build tools.

```powershell
powershell -ExecutionPolicy Bypass -File scripts\install.ps1
```

This builds and installs Bloodterm. [Development](docs/development.md) covers tests and faster builds.

## Feedback & Bug Reports

[Open an issue](https://github.com/aikhe/bloodterm/issues/new) with your Windows version, `bloodterm --version`, and the steps to reproduce it.

## License

[MIT](LICENSE). Bloodterm started from Blood's terminal, bterm. [Notices](licenses/NOTICE.md)
