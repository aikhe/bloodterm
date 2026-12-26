# Bloodterm Benchmark Harness

Interleaved A/B (and A/A) benchmark gate comparing two terminal executables on Windows 10/11 x64 using PowerShell 5.1 and Win32/DXGI via `Add-Type`.

## Results

December 26, 2026, on an Intel i5-3470 with an AMD Radeon R7 200, Windows 10 (19045) and a 60 Hz screen. Middle value of 6 to 38 runs. Lower is better. All are optimized builds. Memory adds up every process the terminal starts, except the shell.

| | Bloodterm (`07ca4ca`) | Windows Terminal (1.25.3551) | Noctty (1.4.102) | WezTerm (20260729) | bterm (Blood 0.0.23) |
| --- | --- | --- | --- | --- | --- |
| Startup, until the prompt shows | 130 ms | 244 ms | 312 ms | 500 ms | 401 ms |
| Typing, middle key | 12.1 ms | 12.1 ms | 28.0 ms | 45.6 ms | 31.9 ms |
| Typing beside a busy pane, middle key | 11.9 ms | 13.3 ms | 30.9 ms | 45.3 ms | 57.0 ms |
| 20 MB of output | 0.40 s | 0.43 s | 0.46 s | 1.94 s | 16.27 s |
| Private memory, idle | 25 MB | 25 MB | 93 MB | 174 MB | 79 MB |
| Private memory after the output | 32 MB | 33 MB | 107 MB | 227 MB | 89 MB |
| Files on disk | 5.6 MB | 34.9 MB | 37.0 MB | 187.7 MB | 6.5 MB |

- Bloodterm and Windows Terminal are level on typing and idle memory, and close on output. Bloodterm starts faster.
- Bloodterm's files are `bloodterm.exe`, `bmux.exe`, `OpenConsole.exe` and `conpty.dll`. The installer also adds its icon, about 0.3 MB.
- Bloodterm is the build that `scripts/install.ps1` makes. It is as fast as a plain `--release` build and a third smaller.
- The output gap to bterm comes from the console, not the terminal. bterm uses the one built into Windows 10. The others ship a newer one, and Bloodterm without it is as slow as bterm.
- Noctty is a Windows terminal built on Ghostty's engine.
- The others run with their default renderer and font, and the same window size, shell and scrollback. Windows Terminal is the portable build with a steady cursor.
- Copies of `OpenConsole.exe` in different folders can differ by 3% on output, because Windows places each copy elsewhere in memory. To compare two Bloodterm builds, hard link one copy into both folders.

## Usage

```powershell
# A/B comparison (default: 10 interleaved pairs, all metrics)
.\bench\run.ps1 -Baseline C:\path\to\bterm.exe -Candidate .\build\bloodterm.exe

# Subset of metrics or fewer runs
.\bench\run.ps1 -Baseline C:\path\to\bterm.exe -Candidate .\build\bloodterm.exe -Runs 5 -Only startup,typing

# WezTerm works too: pass wezterm-gui.exe, not wezterm.exe
.\bench\run.ps1 -Baseline "C:\Program Files\WezTerm\wezterm-gui.exe" -Candidate .\build\bloodterm.exe

# Windows Terminal: the .zip release, unpacked, with an empty file named .portable beside the exe
.\bench\run.ps1 -Baseline C:\path\to\terminal-1.25\WindowsTerminal.exe -Candidate .\build\bloodterm.exe

# A/A noise calibration (same executable for both)
.\bench\run.ps1 -Baseline C:\path\to\bterm.exe -Candidate C:\path\to\bterm.exe -Runs 5

# Reuse a previous A/A JSON result as the noise floor for an A/B run
.\bench\run.ps1 -Baseline C:\path\to\bterm.exe -Candidate .\build\bloodterm.exe -NoiseFile .\bench\results\bench-aa-....json
```

Options:
- `-Only`: comma-separated subset of `startup`, `throughput`, `typing`, `memory` (default: all).
- `-Runs`: number of interleaved pairs (default: `10`). Odd iterations run Baseline then Candidate; even iterations run Candidate then Baseline to cancel drift and order bias.
- `-Seed`: fixed 64-bit corpus seed (default: `20261224`).
- `-CorpusMB`: generated corpus size in MiB (default: `20`).
- `-TypingKeys`: keystrokes per run for idle and loaded typing (default: `25`).
- `-IdleWaitMs`: idle settle duration for idle memory (default: `5000`).
- `-Out`: custom JSON output path (defaults to `bench\results\bench-<mode>-<timestamp>.json`, gitignored).

Every run passes a fresh temporary `--config` (`theme = "Blood Dark"`, `cursor_blink = false`, `confirm_close = false`, `shell_integration = false`) with saved sessions on, their default, over a private pipe, forces `SHELL=C:\Windows\System32\cmd.exe`, and owns its launched process tree inside a per-run Win32 Job Object (`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`). Existing user configs (`%APPDATA%`) and unrelated processes are never touched.

## What Each Number Means (and Does Not Include)

### 1. Startup (`startup_prompt_ms`, `startup_visible_ms`)
- **Measures**: Wall-clock QPC time from immediately before the terminal starts (for Bloodterm, before its background host starts) until:
  - `startup_visible_ms`: the terminal's top-level window is visible with a non-empty client rect.
  - `startup_prompt_ms`: the first DWM-composited desktop frame (DXGI Desktop Duplication `LastPresentTime`, or GDI `BitBlt` fallback) showing rendered `cmd.exe` banner/prompt text spanning > 120 px on a uniform dark terminal background (not a blank window and not just a single cursor cell).
- **Does not include**: Cold-boot OS disk cache misses after reboot (executables are typically warm in the filesystem cache after run 1) or shell rc/profile scripts (`cmd.exe` only, `shell_integration = false`).
- **Weaknesses**: Requires the launched window to be unobstructed; occluded runs are rejected rather than recording covering-window pixels. Sensitive to background CPU contention and DWM composition scheduling (~16.7 ms VSync quantization on 60 Hz displays).

### 2. Output Throughput (`throughput_ms`)
- **Measures**: Time for `BenchHelper.exe` (launched inside `cmd.exe` via `--cmd`) to emit a deterministic 20 MiB corpus from RAM (~40% plain ASCII, ~35% SGR 16/256/24-bit colour, ~25% UTF-8 Unicode including Latin accents, Greek/Cyrillic, CJK, box-drawing, and emoji) until the terminal itself has consumed it.
- **Why not stop on `ESC[6n]` alone?** On Windows 10 (build 19045), inbox ConPTY (`conhost.exe`) intercepts `ESC[6n]` (DSR CPR) and `ESC[c]` (DA1, replying `\x1b[?1;0c` instead of `bterm`'s `\x1b[?62;22c`) locally and swallows `DA2`, `XTVERSION`, `CSI ?996n`, and `OSC 11;?`. Consequently, `ESC[6n]` returns as soon as ConPTY finishes parsing the input—before the terminal finishes draining ConPTY's 256 KiB output pipe (~20–30 ms earlier).
- **What the clock actually includes**: The clock starts at QPC `t_emit_start` (after loading the corpus into memory, excluding generation and disk I/O) and stops at `t_title_done`, when a trailing `OSC 0;BENCH_DONE_<nonce>\x07` passes in-order through ConPTY and the terminal's VT parser and updates the Win32 window title (`GetWindowTextW`). That includes `WriteFile`, ConPTY VT translation and pipe backpressure, and the terminal's PTY reader + VT parser + UI title dispatch. Raw JSON also records `write_ms`, `cpr_6n_ms` (ConPTY local reply), and `frame_rendered_ms` (when a trailing bright-green sentinel frame hits DWM).
- **One verdict**: MB/s is kept in the raw JSON only. It is the same measurement as the time, so judging both can give two answers for one result.
- **Does not include**: Corpus generation time, disk reads, or scrolling back through scrollback interactively. Because Windows ConPTY translates every byte through `conhost.exe`, absolute MB/s reflects the ConPTY + terminal pipeline together, not raw VT parser speed in isolation.

### 3. Typing Latency (`typing_idle_p50_ms`, `typing_idle_p95_ms`, `typing_loaded_p50_ms`, `typing_loaded_p95_ms`)
- **Measures**: QPC time from `SendInput` (keydown + keyup of printable ASCII keys `a`–`y`) to the DWM `LastPresentTime` of the first frame whose pixels change in the watched pane region, paced with a 0–16 ms phase spread to avoid VSync phase-locking.
  - **Idle**: Single pane at a quiet `cmd.exe` prompt (`cursor_blink = false`).
  - **Loaded (`second_pane_flood`)**: Left pane runs `BenchHelper.exe flood` (continuous colored/ASCII lines with incrementing sequence numbers); `Ctrl+Shift+O` splits a focused interactive `cmd.exe` pane on the right. The harness verifies empirically that the left pane is visibly changing pixels and the right pane is static (`0` changed pixels) before injecting keys, and watches only the right pane's interior.
- **Safety**: Immediately before every injected key (and while awaiting pixel change), the harness verifies `GetForegroundWindow() == targetHwnd` and that its PID equals the launched PID, aborting the run otherwise.
- **Does not include**: Physical USB keyboard polling, scanout/monitor pixel response time (stops at DWM presentation), or IME composition. Includes `SendInput` -> Win32 message queue -> terminal input handling -> ConPTY -> `cmd.exe` echo -> ConPTY -> terminal VT parse + D3D11 render -> DWM composition.
- **Moved windows**: Typing starts only after the window has stayed in one place for 400 ms. If a tiling window manager moves it during a run, the run is reported as aborted, not as a missing character.
- **Weaknesses**: Needs an unobstructed foreground window on a quiet desktop (user clicks or focus changes abort the run). Loaded mode assumes `Ctrl+Shift+O` splits right and focuses the new pane (default Windows keymap).

### 4. Memory (`mem_idle_private_mb`, `mem_idle_ws_mb`, `mem_corpus_private_mb`, `mem_corpus_ws_mb`)
- **Measures**: Private bytes and working set of every process the terminal started, added up: its windows, console processes (`OpenConsole.exe`, `conhost.exe`) and background hosts—once after 5 s idle at the shell prompt, and once right after the 20 MiB throughput corpus is consumed while the terminal is still alive with scrollback populated (10,000 lines).
- **Does not include**: The shell (`cmd.exe`) and `BenchHelper.exe`, which are the same for every terminal, or GPU-only VRAM allocations not mapped into the process's private commit/working set.

## Noise Floor and Verdicts

A metric is reported as **`no difference`** whenever:
- `|pct_diff| <= max(calibrated_noise_floor, observed_MAD%)`, **or**
- `N >= 5` on both sides and the two-sided Mann-Whitney U test has `p > 0.05`.

Runs with `N < 3` report `too few runs` instead of claiming a win or regression. Run A/A mode (`Baseline == Candidate`) on a quiet target machine to refresh noise floors via `-NoiseFile`.
