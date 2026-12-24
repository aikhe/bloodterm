# Bloodterm

A Windows-first terminal with sessions that outlive the window. Written in [Blood](https://github.com/anomalyco/blood).

Early development. Bloodterm currently starts from the source of Blood's own terminal, bterm.

## Build

Needs Blood 0.0.21, Clang 16 or newer, and the Visual Studio C++ build tools.

```powershell
blood build --dev bloodterm.main -o build\bloodterm.exe
```

## License

[MIT](LICENSE). See [NOTICE](NOTICE.md) for the work it builds on.
