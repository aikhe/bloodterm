# Bloodterm

A Windows-first terminal with sessions that outlive the window. Written in [Blood](https://github.com/anomalyco/blood).

Early development, tested on Windows 10 and 11. The app started from Blood's own terminal, bterm.

## What works

- Shells keep running when the window closes or crashes. Open bloodterm again to get back your tabs, splits and history.
- Tabs, splits, multiple windows, and shortcuts to switch, rename and close sessions.
- PowerShell, cmd, or any other shell. New splits open in the current folder in PowerShell.
- One box to go anywhere (`Ctrl+Shift+P`): open tabs, Git projects and commands.
- Notifications from programs, such as a coding agent that needs you. Click one to jump to its split.
- Progress of long tasks next to the tab name and on the taskbar button.
- Search in the output (`Ctrl+Shift+F`) and settings in a tab (`Ctrl+,`).
- A look of your own: fonts, colors, background image, padding, tabs, splits and cursor, all in a [config file](docs/config.md) that reloads as you save it. [Themes](docs/themes.md) are small files too. It starts in the colors of [blood-lang.org](https://blood-lang.org).

On the test PC, Bloodterm starts twice as fast as Windows Terminal and matches it on typing, output speed and memory. All its files together take 5.7 MB. Typed characters appear 62% sooner than in bterm. [All results, with WezTerm and Noctty, and how they are measured](bench/README.md).

## bmux

A tmux for Windows, in the same repo. It runs in any terminal and keeps your shells going after you close it.

```powershell
bmux              # open your last session, or start one here
bmux pick         # pick a session or a Git project
bmux --help       # everything else, including commands for scripts and agents
```

`Ctrl+B` starts every shortcut: `s` picks a project, `c` opens a tab, `"` and `%` split, `d` leaves, `?` lists the rest. [More about bmux](docs/bmux.md).

Bloodterm and bmux share their sessions. Start one in Bloodterm, close the window, and `bmux` brings it back in any terminal with its tabs and splits. In Bloodterm, `bmux attach` and `Ctrl+Shift+P` open sessions in its own tabs and splits.

## Planned

- Branches and saved sessions in the project switcher.
- Status for coding agents, and a jump to the one waiting for you.
- Plugins.

## Install

Download the zip from [the latest release](https://github.com/aikhe/bloodterm/releases/latest) and unpack it. `bloodterm.exe` runs from any folder. To add it to the Start menu and get the `bloodterm` and `bmux` commands in new terminals, run this in that folder:

```powershell
powershell -ExecutionPolicy Bypass -File install.ps1
```

The files are not signed yet, so Windows may warn before the first start.

To remove it, open Windows Settings > Apps, or run `uninstall.ps1`. Your settings stay in `%APPDATA%\bloodterm`.

### Build it yourself

Needs Blood 0.0.23, Clang 16 or newer, and the Visual Studio C++ build tools.

```powershell
powershell -ExecutionPolicy Bypass -File scripts\install.ps1
```

This downloads Blood's libraries, builds bloodterm (about 5 minutes the first time) and installs it. Run it again to update. It also downloads Microsoft's newer console (about 2 MB), so shells behave the same on every Windows version.

To build without installing, for example while changing the code (`--dev` builds faster, but the result prints output about three times slower):

```powershell
blood pkg fetch
blood build --dev bloodterm.main -o build\bloodterm.exe
blood build launcher.main -o build\bmux.exe
```

## Settings

Settings live in `%APPDATA%\bloodterm\config.toml`. [docs/config.md](docs/config.md) lists all of them, and [docs/themes.md](docs/themes.md) shows a few complete looks.

```toml
font_family = "JetBrainsMono Nerd Font"
cursor_style = "bar"
right_click = "copy_or_paste"
projects = "~/code"

[colors]
background = "#101010"
```

## Keys

Change any shortcut in Settings > Keys. The `[keys]` table of the config file does the same, and can also add shortcuts that type text:

```toml
[keys]
"ctrl+alt+right" = "next_tab"
"ctrl+shift+g" = 'text:git status\r' # \r presses Enter
"ctrl+shift+q" = "unbind"            # switches a default shortcut off
```

`bloodterm +list-actions` prints every action name.

## License

[MIT](LICENSE). See [NOTICE](NOTICE.md) for the work it builds on.
