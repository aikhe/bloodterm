# Bloodterm

Windows-first terminal written in Blood 0.0.23. It began as a copy of bterm and must stay equal to or better than it on typing latency, output speed, memory and startup.

- Read Blood's skill before editing: `%LOCALAPPDATA%\Programs\Blood\share\blood\skill\SKILL.md`. Use `blood guide <topic>` and `blood show <symbol>` instead of guessing syntax.
- Source lives in `src/`, shared packages in `pkg/` (`pkg/pipe`, `pkg/session`, `pkg/desktop`), `bmux` in `apps/bmux/`, the small Windows program that starts it in `apps/bmux-launcher/`, and benchmarks in `bench/`. Blood's libraries are pinned to one commit of [aikhe/blood](https://github.com/aikhe/blood/tree/fast-windows): Blood 0.0.23 plus a faster Windows renderer in `pkg/ui`. Do not copy or patch them here. Change them in that fork, then update every `rev` in the `package.blood` files and run `blood pkg lock`.
- `pkg/desktop` is the one library copied here. Blood refuses to compile `ui.desktop` as a fetched package on Windows ([upstream issue](https://github.com/anomalyco/blood/issues/214)). It also holds what upstream lacks on Windows: the title bar, notifications and taskbar progress.
- Run `blood pkg fetch` once in a fresh checkout. Check with `blood check`, test with `blood test src/`, `blood test pkg/desktop/`, `blood test pkg/pipe/`, `blood test pkg/session/` (run `pkg/session/` tests alone), and `blood test apps/bmux/`, build with `blood build --dev bloodterm.main -o build\bloodterm.exe`. On Windows `bmux` is part of that program: `blood build bmux_launcher.main -o build\bmux.exe` adds the command. Use `--release --opt s --lto full --strip-blame` for anything installed or measured, like `scripts/install.ps1`: it prints output three times faster, matches a plain `--release` build and is a third smaller. Do not use `--opt z`: it needs up to twice the CPU for output. To see source lines in crash messages, leave out `--strip-blame`.
- This is Windows first, but keep the macOS and Linux paths compiling.
- Never stop `bterm`, `bloodterm`, shell or `conhost` processes by name. Stop only the process IDs you started.
- The compiler is slow and the first check of a fresh `.blood` store takes minutes. Run one `blood check` at a time, and split builds and test targets across processes with `BLOOD_JOBS=1` each.
- Keep changes small. Comments explain purpose and usage, not the code.
