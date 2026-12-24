# Bloodterm

A Windows-first terminal with sessions that outlive the window. Written in [Blood](https://github.com/anomalyco/blood).

Early development, tested on Windows 10 so far. The app started from Blood's own terminal, bterm.

## What works

- Shells keep running when the window closes or crashes. Open bloodterm again to get back your tabs, splits and history.
- Tabs, splits and multiple windows.
- PowerShell, cmd, or any other shell. New splits open in the current folder in PowerShell.
- One box to go anywhere (`Ctrl+Shift+P`): open tabs, Git projects, commands and themes.
- Search in the output (`Ctrl+Shift+F`) and settings in a tab (`Ctrl+,`).
- 42 themes, custom fonts and keys, and a config file that reloads as you save it.

On the test PC, typed characters appear about 35% sooner than in bterm, and 43% sooner while another pane prints a lot of output. [How it is measured](bench/README.md).

## Planned

- Branches and saved sessions in the project switcher.
- Status for coding agents, and a jump to the one waiting for you.
- Plugins.

## Install

Needs Blood 0.0.21, Clang 16 or newer, and the Visual Studio C++ build tools.

```powershell
powershell -ExecutionPolicy Bypass -File scripts\install.ps1
```

This builds bloodterm, adds it to the Start menu, and adds a `bloodterm` command to new terminals. Run it again to update.

It also downloads Microsoft's newer console (about 2 MB), so shells behave the same on every Windows version. Without it, bloodterm uses the console built into Windows.

To build without installing:

```powershell
blood build --dev bloodterm.main -o build\bloodterm.exe
```

## Settings

Settings live in `%APPDATA%\bloodterm\config.toml`.

- `shell`: the shell for new panes, as a path or a program on `PATH`, such as `"cmd.exe"` or `"pwsh"`. Windows PowerShell by default.
- `projects`: a folder with your projects, such as `"~/code"`, to find them from any tab. Projects beside the one you are in are always found.
- `font_family`: any installed fixed-width font, such as `"JetBrainsMono Nerd Font"`. Settings > Text lists them.
- `font_weight`: `"thin"` to `"black"`, or `100` to `900`. `font_size`, `line_height` and `cell_width` set the spacing.
- `title_bar`: shows the Windows title bar above the tabs. Off by default, so the tabs take its place.
- `persist_sessions`: keeps shells running after the window closes. On by default.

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
