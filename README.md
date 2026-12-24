# Bloodterm

A Windows-first terminal with sessions that outlive the window. Written in [Blood](https://github.com/anomalyco/blood).

Early development, tested on Windows 10 so far. The app started from Blood's own terminal, bterm, and still looks like it.

## What works

- Shells keep running when the window closes or crashes. Open bloodterm again to get back your tabs, splits and history.
- Tabs, splits and multiple windows.
- PowerShell, cmd, or any other shell. New splits open in the current folder in PowerShell.
- Command palette (`Ctrl+Shift+P`), search (`Ctrl+Shift+F`) and settings (`Ctrl+,`).
- 42 themes, custom fonts and keys, and a config file that reloads as you save it.

On the test PC, typed characters appear about 35% sooner than in bterm, and 43% sooner while another pane prints a lot of output. [How it is measured](bench/README.md).

## Planned

- An interface of its own.
- A project switcher for repositories, branches and open sessions.
- Status for coding agents, and a jump to the one waiting for you.
- Plugins.

## Install

Needs Blood 0.0.21, Clang 16 or newer, and the Visual Studio C++ build tools.

```powershell
powershell -ExecutionPolicy Bypass -File scripts\install.ps1
```

This builds bloodterm, adds it to the Start menu, and adds a `bloodterm` command to new terminals. Run it again to update.

To build without installing:

```powershell
blood build --dev bloodterm.main -o build\bloodterm.exe
```

## Settings

Settings live in `%APPDATA%\bloodterm\config.toml`.

- `shell`: the shell for new panes, as a path or a program on `PATH`, such as `"cmd.exe"` or `"pwsh"`. Windows PowerShell by default.
- `title_bar`: shows the Windows title bar above the tabs. Off by default, so the tabs take its place.
- `persist_sessions`: keeps shells running after the window closes. On by default.

## License

[MIT](LICENSE). See [NOTICE](NOTICE.md) for the work it builds on.
