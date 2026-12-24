# Bloodterm

Windows-first terminal written in Blood 0.0.21. It began as a copy of bterm and must stay equal to or better than it on typing latency, output speed, memory and startup.

- Read Blood's skill before editing: `%LOCALAPPDATA%\Programs\Blood\share\blood\skill\SKILL.md`. Use `blood guide <topic>` and `blood show <symbol>` instead of guessing syntax.
- Source lives in `src/`, benchmarks in `bench/`. Blood's libraries are pinned dependencies. Do not copy or patch them here.
- Check with `blood check`, test with `blood test`, build with `blood build --dev bloodterm.main -o build\bloodterm.exe`.
- This is Windows first, but keep the macOS and Linux paths compiling.
- Never stop `bterm`, `bloodterm`, shell or `conhost` processes by name. Stop only the process IDs you started.
- Keep changes small. Comments explain purpose and usage, not the code.
