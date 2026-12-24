# Bloodterm

A Windows-first terminal with sessions that outlive the window. Written in [Blood](https://github.com/anomalyco/blood).

Early development. Bloodterm currently starts from the source of Blood's own terminal, bterm.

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
- `persist_sessions`: keeps shells running after the window closes. On by default.

## License

[MIT](LICENSE). See [NOTICE](NOTICE.md) for the work it builds on.
