# bmux shared sessions

Technical design for the shared session host, protocol, CLI, and sessionizer used by both Bloodterm and `bmux`.

## 1. Model

Today one protocol "session" is one shell (`SsSession` in `src/session_store.blood`), tabs and splits live only in Bloodterm (`LyWorkspace` in `src/layout.blood`), and windows overwrite one opaque `SetLayout` blob (`bt_flush_saved_layout` in `src/main.blood`). In v2, the host owns the whole hierarchy:

- **Session**: a named set of tabs with an optional project `folder`, `session_id: u64`, unique `name: str`, `active_tab: u64`, monotonic `revision: u64`, `last_active_ns: u64`, `last_client_kind: Gui | Tui`, `in_window: bool`, and at most one `attached_client: Option<u64>`.
- **Tab**: belongs to one session; has `tab_id: u64`, optional user `title`, `focused_pane: u64`, `zoomed_pane: Option<u64>`, and a binary split tree (`SplitDir`, clamped `ratio`, stable `split_id: u64`, leaves holding `pane_id: u64`).
- **Pane**: one running or exited PTY shell plus its `vt.Terminal`, `pane_id: u64`, `cwd`, `title`, `size`, `status`, `exit_acked`, `password_hidden`, `last_output_ns`, and `cmd_seq`.
- **Client**: an interactive terminal (`Gui` = Bloodterm, `Tui` = `bmux`) or a short-lived CLI invocation (`Cli`).

Clients mirror the tree of their attached session, send edit requests, and apply host `SessionState` updates. One Bloodterm OS window attaches to one session; one Bloodterm process with several OS windows attaches to several sessions over its single pipe connection (each session still has at most one attached client).

**Plain Bloodterm use** (never typing `bmux`) stays identical to today:

- Opening Bloodterm with no `--cmd`/`--dir` reattaches every unattached session with `in_window` set as its own OS window, restoring exact tabs, splits, zoom, and titles. The host sets `in_window` when a `Gui` client attaches and keeps it when that window closes or crashes. Switching the window to another session, or a `Tui` client attaching, clears it. So five projects visited in one window come back as one window, not five, and the other four wait in the sessionizer.
- If no such session exists, Bloodterm creates `"default"` (or `"default-2"`, ...) with one tab.
- `--cmd` or `--dir` creates a standalone session marked `auto_restore = false`, matching `explicit` in `bt_apply_session_events` (`src/main.blood`).
- Turning `persist_sessions = false` closes that window's session on window close, matching `sc_should_close_hosted_on_window_close` (`src/session_client.blood`).

## 2. Protocol (v2)

Framing is unchanged from `src/session_proto.blood`: 4-byte LE `payload_len`, 1-byte `msg_type`, payload; max frame 4 MiB + 13 B (`SP_MAX_FRAME_LEN`); host `Snapshot`, `Output`, and `PaneText` chunks <= 1 MiB (`SP_MAX_HOST_FRAME_LEN`). `SetLayout` is removed.

| Client -> Host | Fields / Meaning |
| --- | --- |
| `Hello` | `version: u32` (2), `client_kind: u8` (`1=Gui`, `2=Tui`, `3=Cli`). Must come first |
| `ListSessions` | `request_id`. Ask for all session summaries |
| `InspectSession` | `request_id`, `session_id`. Read full `SessionState` without attaching |
| `CreateSession` | `request_id`, `name?`, `folder`, `program`, `args`, `env`, `size`, `attach: bool`, `auto_restore: bool` |
| `AttachSession` | `request_id`, `session_id`. Displaces any prior attached client |
| `DetachSession` | `request_id`, `session_id`, `switching: bool`. Keeps shells running; `switching` clears `in_window`; answers only on `Failed` |
| `RenameSession` | `request_id`, `session_id`, `name` |
| `KillSession` | `request_id`, `session_id`. Kills all panes and deletes the session |
| `NewTab` | `request_id`, `session_id`, `expected_rev`, `title?`, `folder`, `program`, `args`, `env`, `size` |
| `SplitPane` | `request_id`, `session_id`, `expected_rev`, `target_pane_id`, `dir`, `ratio`, `folder`, `program`, `args`, `env`, `size` |
| `LayoutOp` | `request_id`, `session_id`, `expected_rev`, `op`: `SelectTab`, `MoveTab`, `RenameTab`, `FocusPane`, `ResizeSplit`, `Equalize`, `ToggleZoom`, `CloseTab`, `ClosePane` |
| `Input` | `pane_id`, `data`. Fire-and-forget typing from the attached client only |
| `SendInput` | `request_id`, `pane_id`, `data`. Acknowledged write for CLI `bmux send` (allowed even while another client is attached) |
| `Resize` | `pane_id`, `size`. From the attached client |
| `AckExit` | `pane_id`. Exit code shown; removes exited pane (and collapses split/tab/session if last). A pane started by a `Cli` client leaves its result behind, see section 4 |
| `ReadPane` | `request_id`, `pane_id`, `lines: u32`, `scrollback: bool`, `raw_vt: bool`, `wait_mode` (`None`/`Exit`/`Command`/`Idle(ms)`), `timeout_ms: u32` |
| `RequestSwitch` | `request_id`, `from_pane_id`, `target_session_id` (`0` = open picker). Asks the attached client to switch sessions natively |

| Host -> Client | Fields / Meaning |
| --- | --- |
| `Welcome` | `version: u32` (2), `flags: u32` (0) |
| `Ok` / `Failed` | Reply by `request_id`. `Failed` adds `Conflict` and `TimedOut` to `SpFailCode` |
| `SessionList` | `request_id`, `sessions`: id, name, folder, tab/pane counts, attached, `attached_kind`, `in_window`, `last_active_ns` |
| `SessionCreated` | `request_id`, `session_id`, `tab_id`, `pane_id` |
| `PaneCreated` | `request_id`, `session_id`, `tab_id`, `pane_id` |
| `SessionState` | `request_id` (`0` for push), `session_id`, `revision`, `name`, `folder`, `active_tab`, full `tabs` and `panes` metadata |
| `PaneMeta` | `pane_id`, `title`, `folder`. Lightweight update so title/CWD changes do not resend the tree |
| `Snapshot` | `pane_id`, `more`, `data`. Replayable VT stream, sent active tab first on `AttachSession` |
| `Output` | `pane_id`, `data`. Live shell bytes, always strictly after final `Snapshot` |
| `Password` | `pane_id`, `hidden` |
| `Exited` | `pane_id`, `exit_code` |
| `SessionDetached` | `session_id`, `reason` (`TakenOver` or `Closed`) |
| `PaneText` | `request_id`, `pane_id`, `more`, `alt_screen`, `state`, `cmd_exit_code?`, `data`. Chunked response to `ReadPane`. `cmd_exit_code` is set for `--wait-command` |
| `SwitchRequested` | `from_session_id`, `target_session_id`. Delivered to the client attached to `from_pane_id` |

**Conflict avoidance**: The host runs a single-threaded event loop (`sh_run_host_stoppable` in `src/session_host.blood`), so edits execute sequentially. Interactive clients send `expected_rev = session.revision` on `NewTab`, `SplitPane`, and `LayoutOp`; if a CLI command mutated the session first, the host returns `Failed { Conflict }` and the client already has the pushed `SessionState`. CLI commands pass `expected_rev = 0` (apply by stable `pane_id`/`tab_id`).

**Sizing**: Because v1 allows one attached client per session, that client decides all sizes. On `AttachSession`, the host sends `SessionState` + `Snapshot` at each pane's current host size; after the last `Snapshot` piece (`more = false`), the client computes pane rects from its viewport and split ratios (matching `sc_tab_pane_rects` in `src/session_client.blood` and `needs_resize_after_snapshot` in `src/main.blood`) and sends `Resize` for any pane whose size differs. Unattached sessions keep their creation size (`100x30` default).

**Versioning & old v1 host**: Bump `SP_PROTOCOL_VERSION` to `2` and use pipe name `\\.\pipe\bmux-<sid>-<rid>-v2` (today `format_default_name` in `pkg/pipe/win_pipe.blood` uses `bloodterm-<sid>-<rid>-v1`). Because the pipe names differ, an old v1 host keeps running Ike's existing shells untouched while v2 starts its own host; open v1 windows keep working and the v1 host exits via its 10 s idle timer (`SH_DEFAULT_IDLE_TIMEOUT_NS`) once its shells end. On startup, v2 Bloodterm does one 0 ms `pipe.connect` probe to the v1 pipe and shows a one-line toast if a v1 host is still running so detached v1 shells are not silently forgotten. The new version cannot show those shells, so `scripts/install.ps1` says so and asks before installing over a running v1 host. Rejected: carrying a v1 fallback client in v2 (doubles client maintenance for a one-time transition).

## 3. Code structure

Create a workspace member `pkg/session` (`namespace session`) depending **only** on `pipe`, `pty`, and `vt` — zero `ui`, `ui.terminal`, `desktop`, or `http`.

| File in `pkg/session` | Replaces / Origin | Responsibility |
| --- | --- | --- |
| `pty_shell.blood` | `ui.terminal.LocalSession` (`blood/pkg/ui/terminal/transport.blood`) | Linear `PtyShell` wrapping `pty.Pty` + 4 MiB `TxQueue` + 64 KiB POSIX read scratch + `O_NONBLOCK`. Same API (`poll_read`, `enqueue_write`, `flush_tx`, `resize`, `try_wait`, `line_mode`), zero `ui` imports |
| `console_win.c` | `pkg/desktop/win/console_win.c` | Runs shells on Microsoft's newer console when `conpty.dll` and `OpenConsole.exe` sit beside the exe. Both programs need it, because either can be the host. The installer puts `bmux.exe` in the same folder as `bloodterm.exe`, so they share the two files |
| `shell_env.blood` | Helpers in `src/args.blood`, `src/transport.blood`, `src/config_io.blood` | `resolve_local_shell`, `local_shell_command`, `shell_basename`, own `ShellKind` enum (replaces `ui.terminal.ShellKind`), `local_hostname`, `decode_osc7_cwd`, `powershell_integration_script`, `stage_shell_env` |
| `layout.blood` | Moved from `src/` | Pure binary split tree, tabs, rects, directional focus (`LyWorkspace`, `SplitDir`, `ly_compute_rects`) |
| `proto.blood` | `src/session_proto.blood` | v2 wire types, framing, incremental `SpDecoder` |
| `store.blood` | `src/session_store.blood` | Host-owned Session -> Tab -> Split -> Pane store, `vt.Terminal`, snapshot builder, `vt.format_terminal_plain` reader |
| `host.blood` | `src/session_host.blood` | Pipe server, ConPTY polling, ordered delivery, `ReadPane` wait queue, `run_host_cli` |
| `client.blood` | Transport core of `src/session_client.blood` | Connect/auto-spawn, sync CLI RPC client, async pipe worker parameterized on a wake handle (no `DmHostPostSys`) |
| `projects.blood` | `src/projects.blood` | `pj_find`, `pj_root`, `pj_branch`, `pj_folder`, plus `build_sessionizer_items` |

Bloodterm keeps a thin `src/session_bridge.blood` (mapping `SessionState` <-> `BtWinModel`, `sc_filter_snapshot_actions`, and `dm_wake_ui`) and removes the old `src/session_*.blood` files. `apps/bmux` pairs `session.client` with `pkg/terminal` (`terminal.Host` + `terminal.Wake`).

**Host executable**: Both `bloodterm.exe` and `bmux.exe` compile `session.run_host_cli` for `--session-host` and connect to the same pipe `\\.\pipe\bmux-<sid>-<rid>-v2`. When `pipe.connect` returns `NotFound`, whichever binary started first spawns **itself** (`std.sys.Process.self_path()`) detached via `pipe.spawn_detached` with `--session-host`. `bloodterm.exe` already returns from `--session-host` before creating any window, GPU, or font state (`src/main.blood:8351`), and `FILE_FLAG_FIRST_PIPE_INSTANCE` guarantees one host per user and integrity level wherever either binary is installed, with zero `PATH` lookup. Rejected: a separate `bmux-host.exe` (adds a third binary to ship and version-match).

## 4. CLI commands

Every shell spawned by the host receives `BMUX_PANE=<pane_id>`, `BMUX_SESSION=<session_id>`, and (only if a custom pipe is used) `BMUX_PIPE=<pipe_name>`. `TERM_PROGRAM` is passed by the spawning client (Bloodterm sends `"Bloodterm"`, `bmux` preserves the outer terminal's `TERM_PROGRAM` or sets `"bmux"`), fixing today's hardcoded `"Bloodterm"` in `sh_stage_shell_env` (`src/session_host.blood:634`). `BMUX_*` joins the variables that `sc_is_filtered_env_key` drops, so a program started from one pane never passes that pane's id on to new shells.

**Target resolution (`-t <target>`)**: `<pane_id>` or `%<pane_id>` selects a pane; `<session_name>` selects that session's active tab's focused pane; `<session_name>:<1-based-tab>` selects that tab's focused pane. A bare number is always a pane id, so a session named `5` is reached as `5:1`. Session targets (`detach -t`, `kill --session`, `list --session`) match by exact session name first, then numeric `session_id` (matching `$BMUX_SESSION`). When `-t` is omitted, pane commands (`split`, `send`, `read`, `kill`) use `$BMUX_PANE` and session commands (`detach`) use `$BMUX_SESSION`; if unset, exit `2` (except `list`, `new`, `attach`).

**Pipe, config, and host startup**: Every command accepts `--pipe <name>` (falling back to `$BMUX_PIPE` and then the default per-user pipe `\\.\pipe\bmux-<sid>-<rid>-v2`) and `--config <file>` (falling back to `$BMUX_CONFIG` and then `%APPDATA%\bmux\config.toml`), before or after the command name. New panes run the configured `shell` (default Windows PowerShell) unless a program follows `--`, even when the host was started from Git Bash, which sets `SHELL`. `bmux new`, `bmux attach` (without a name), and `bmux pick` start the host automatically when none is running; every other command never starts a host (when no host is running, `list` prints nothing — or `[]` with `--json` — and exits `0`, while the other commands exit `3`). Relative `-c <dir>` paths and the default folder for `new`/`split` resolve against the caller's working directory before sending to the host.

| Command | Key arguments | Default text output | `--json` output |
| --- | --- | --- | --- |
| `bmux [attach] [name]` | `[name]`, `--pipe <p>` | Attaches TUI or switches Bloodterm | n/a |
| `bmux new [name]` | `-d`, `-c <dir>`, `--cols N`, `--rows N`, `--json`, `--pipe <p>`, `[-- cmd...]` | With `-d`: `<session_id> <pane_id>` | `{"session_id","name","tab_id","pane_id"}` |
| `bmux split` | `-t <t>`, `-h`/`--right`, `-v`/`--down` (default `-v`), `-c <dir>`, `-p <10..90>` (new pane %, default `50`), `--json`, `--pipe <p>`, `[-- cmd...]` | `<pane_id>` | `{"session_id","tab_id","pane_id"}` |
| `bmux send` | `-t <t>`, `-e`/`--enter`, `--key <name>`, `--json`, `--pipe <p>`, `<text \| ->` | (none) | `{"pane_id","bytes"}` |
| `bmux read` | `-t <t>`, `-n <lines>`, `--scrollback`, `--vt`, `--wait-exit`, `--wait-command`, `--wait-idle <ms>`, `--timeout <ms>`, `--json`, `--pipe <p>` | Plain UTF-8 text (or VT with `--vt`) | `{"pane_id","state","exit_code","alt_screen","text"}` |
| `bmux list` | `--panes`, `--session <name>`, `--json`, `--pipe <p>` | Tab-separated rows (`name`, `tabs`, `panes`, `attached`, `folder`; or pane rows `pane_id`, `session`, `tab`, `state`, `colsxrows`, `cwd`, `title`) | Array of session (`session_id`, `name`, `tabs`, `panes`, `attached`, `attached_kind`, `in_window`, `folder`) or pane (`pane_id`, `session_id`, `session_name`, `tab_id`, `tab_index`, `focused`, `state`, `exit_code`, `cols`, `rows`, `cwd`, `title`) objects |
| `bmux kill` | `-t <t>`, `--session <name>`, `--all`, `--json`, `--pipe <p>` | (none) | `{"killed":[...]}` |
| `bmux detach` | `-t <session>`, `--json`, `--pipe <p>` | (none) | `{"session_id"}` |
| `bmux pick` | `--pipe <p>`, `--config <f>` | Interactive picker (or triggers outer picker inside `bmux`/Bloodterm) | n/a |

**`send` and Enter**: `bmux send` sends UTF-8 bytes verbatim; `-e`/`--enter` appends `\r` (`0x0D`, matching ConPTY/PSReadLine and `wezterm-sessionizer/plugin/restore.lua:34`, not `\n`). `--key <name>` maps `Enter`, `C-c`, `C-d`, `C-z`, `Esc`, `Tab`, `BSpace`, `Up/Down/Left/Right` to bytes so scripts never guess escapes. Stdin is read when `<text>` is `-` or omitted on a pipe (4 MiB cap).

**`read` and agent workflow**: Uses `vt.format_terminal_plain(term, max_sb)` (`blood/pkg/vt/format.blood:1238`), which unwraps soft-wrapped rows and strips trailing spaces (or `vt.format_terminal_vt` with `--vt`). Default returns the visible viewport (trailing empty rows trimmed); `-n N` returns the last `N` lines across scrollback + screen; `--scrollback` returns all retained history. For coding agents:
- One-shot split: `id=$(bmux split -h -- blood test)` then `bmux read -t $id --wait-exit --timeout 60000 --json`.
- Interactive shell: `bmux send -t $id --enter "blood test"` then `bmux read -t $id --wait-command --timeout 60000`.
- Any other program: `bmux read -t $id --wait-idle 500 --timeout 60000 -n 100`. Silence is only a guess that work is done, so prefer the two above.

`--wait-command` returns the output and exit code of the last command. It uses the marks that the shell integration already prints (`133;C` and `133;D;<code>`, `src/transport.blood`), which `vt` reports as `PromptMark` events. `cmd_seq` counts them, and `send --enter` remembers the count, so a command that finishes before `read` arrives is not missed. A shell without marks, such as cmd, answers with an error that suggests `--wait-idle`. A shell that is still starting has printed no marks either, so a new pane gets 10 seconds to print its first one. After that, a pane that has been quiet for 2 seconds gets that error.

**Results outlive the pane**: Bloodterm acknowledges an exit at once and closes the split (`exit_behavior`), so a fast command would be gone before `read --wait-exit` arrives. The host therefore answers waiting reads before it handles `AckExit`, and keeps the exit code and last 1,000 lines of panes started by a `Cli` client for 10 minutes, at most 32 of them.

Host resolves `--wait-exit` when the pane exits, `--wait-command` on the next finished mark, and `--wait-idle` once the pane has been quiet for `idle_ms` (`mx_compute_wait_ns` sets the wake-up time, so the loop never blocks). `bmux send` counts as activity, so `send` then `--wait-idle` waits for the reply. Any wait on a pane that already exited is answered at once with what it shows.

**Older console**: the console built into Windows 10 sends the command marks ahead of the text around them. `--wait-command` still gives the right exit code there, but its text can be wrong. The installed `conpty.dll` and `OpenConsole.exe` send them in order.

**Exit codes**: `0` ok, `1` runtime/host error, `2` bad arguments or missing target, `3` session/pane not found, `4` wait timed out, `5` permission or privilege mismatch.

## 5. Sessionizer

Move `src/projects.blood` into `pkg/session/projects.blood` and add `build_sessionizer_items(sessions: [SessionSummary], project_dirs: [str], home: str) -> Vec<SessionizerItem>`:

1. Open sessions sorted by `last_active_ns` descending (each shows name, tab/pane count, folder). Opening, leaving or editing a session counts as activity, output does not, so a busy log does not stay on top.
2. Git repositories from `pj_find` across configured `projects` folders plus sibling repos of all open sessions' folders, omitting any path that already has an open session. Session names default to folder basename, disambiguating collisions as `parent/name`.

- **`bmux` TUI picker**: `Ctrl+B s` (or `bmux pick`) opens a compact monochrome fuzzy picker over `ListSessions` + `build_sessionizer_items`: open sessions appear at once (most recent first, current session marked `*`), while project discovery runs off the event loop and merges unopen Git repositories as soon as the scan completes. Each row shows the name followed by the dimmed folder. Typing filters fuzzily (best match first); `Up`/`Down` and `Ctrl+N`/`Ctrl+P` move; `Enter` picks; `Esc` or `Ctrl+C` closes (leaving with exit `0` and a clean screen for standalone `bmux pick`); mouse click picks a row (or closes outside the box) and mouse wheel moves selection. Picking an open session switches in place; picking a project creates a session with that name and folder (using the configured `shell`) and switches to it. Switch failures stay in the current session and show the reason in the status row.
- **`bmux` config file (`%APPDATA%\bmux\config.toml`)**: Optional, never created by `bmux` (override via `--config <file>` or `$BMUX_CONFIG`; on POSIX uses `$XDG_CONFIG_HOME/bmux/config.toml` or `~/.config/bmux/config.toml`). Supports only four settings:
  - `prefix` (string, default `"ctrl+b"`): prefix key chord (e.g. `"ctrl+a"`, `"alt+a"`, `"ctrl+space"`).
  - `shell` (string, default Windows PowerShell): program for new sessions, tabs, and splits when `--` / `--cmd` is not given.
  - `projects` (string or list of folder strings): project roots scanned by the picker. When missing or empty, `bmux` falls back read-only to `projects` in `%APPDATA%\bloodterm\config.toml`.
  - `[keys]` (table): adds, replaces, or removes (`"none"`) bindings after the prefix using snake_case action names (`new_tab`, `next_tab`, `prev_tab`, `select_tab_1`..`select_tab_9`, `split_down`, `split_right`, `focus_left`, `focus_right`, `focus_up`, `focus_down`, `resize_left`, `resize_right`, `resize_up`, `resize_down`, `toggle_zoom`, `close_pane`, `close_tab`, `rename_tab`, `rename_session`, `detach`, `send_prefix`, `open_picker`, `show_help`, `none`).
  Saving the file reloads it while `bmux` runs, updating keys, the prefix label in the status row, and the `?` help list live. Any syntax or setting mistake keeps the last good settings and shows one short error line with the line number in the status row; CLI commands ignore unrelated mistakes.
- **Bloodterm `Ctrl+Shift+P`**: `bt_search_entries` (`src/main.blood:4817`) replaces its direct `pj_find` call with `session.build_sessionizer_items`, showing: (1) other tabs in the current window, (2) other open sessions (`BtPlace.Session`), (3) unopen Git projects (`BtPlace.Project`), (4) commands and themes. Picking a session or project attaches/creates it in the current Bloodterm window natively (or focuses another Bloodterm window if already open there). When `persist_sessions = false`, picking a project keeps today's `bt_exec_new_tab`.

## 6. Running bmux inside Bloodterm and bmux

Because the host tracks `attached_kind` (`Gui`, `Tui`, or none) for every session and `$BMUX_PANE` identifies the calling shell's pane, detection is live even after a session moves between `bmux` and Bloodterm:

- **`bmux attach <name>` or `bmux new <name>` (without `-d`) inside Bloodterm**: `bmux` sees `attached_kind == Gui`, does not enter raw mode, creates `<name>` if needed, sends `RequestSwitch { from_pane_id, target_session_id }`, and exits `0`. Bloodterm receives `SwitchRequested`, focuses the window already showing `target_session_id` or detaches `from_session_id` and attaches `target_session_id` natively in that window. `bmux pick` sends `target_session_id = 0` so Bloodterm opens `Ctrl+Shift+P`.
- **`bmux` inside `bmux`**: `bmux attach <name>` uses the same `RequestSwitch` so the outer `bmux` switches cleanly without nesting. Bare `bmux` inside `bmux` prints `"bmux: already inside session '<name>'"` and exits `1` (no nested TUI in v1).
- **Non-interactive commands** (`new -d`, `split`, `send`, `read`, `list`, `kill`, `detach`): always run straight over the pipe and exit, inside Bloodterm, inside `bmux`, or outside both.
- **Non-hosted Bloodterm (`persist_sessions = false`)**: `$BMUX_PANE` is unset, so `bmux` runs as a normal TUI inside that pane.

## 7. Security

Every rule in `docs/session-host.md` and `pkg/pipe/win_pipe.blood` stays intact:

- Pipe `\\.\pipe\bmux-<sid>-<rid>-v2` uses `FILE_FLAG_FIRST_PIPE_INSTANCE`, `PIPE_REJECT_REMOTE_CLIENTS`, non-inheritable handles, protected single-user DACL `O:<sid>D:P(A;;GA;;;<sid>)`, and mandatory integrity label `S:(ML;;NWNR;;;S-1-16-<rid>)` (`build_user_only_sddl` in `pkg/pipe/win_pipe.blood:171`).
- Both sides verify exact user SID (`EqualSid`) and exact token integrity RID (`win_pid_same_user_and_integrity` in `pkg/pipe/win_pipe.blood:454`), failing closed.
- Elevated (High) and normal (Medium) processes get separate hosts and can never cross-connect in either direction.
- Framing caps (4 MiB + 13 B), 4 MiB per-pane TX cap, 3 s `Hello` timeout, 5 s stall disconnect, and `SH_MAX_CLIENTS = 30` (`src/session_host.blood:18`) stay unchanged.

**What `SendInput` and `ReadPane` newly allow**: Today (`src/session_host.blood:1076`), `Input` is dropped if another client is attached, so a same-user process had to call `Attach` (visibly taking over the window) to inject input or read history. `SendInput` and `ReadPane` allow a same-user, same-integrity process to write to and read from a pane silently while it stays attached. This is acceptable because processes at the same user SID and integrity level already share one Windows security boundary (they can run commands, read user files, or inject Win32 input into same-integrity windows), while cross-user, remote, sandboxed (Low/AppContainer), and Medium-to-High access remain blocked by the kernel and peer check. Limits: `SendInput` enforces the 4 MiB atomic queue cap and rejects exited panes; `ReadPane` streams in <= 1 MiB chunks bounded by `scrollback_lines` (default 10,000); note that Windows ConPTY always reports `LineMode.Unknown` (`blood/pkg/pty/pty.blood:141`), so `ReadPane` cannot suppress password prompts on Windows — keep administrator shells on the elevated host.

## 8. Speed

Bloodterm's typing path (`docs/windows-latency.md`: 19.1 ms idle median, 33.3 ms flood median) is unchanged:

1. Key -> `bt_send_pty_bytes` (`src/main.blood:2556`) -> `sc_push_cmd(.Input)` (`src/session_client.blood:1407`) -> `WakeEvent` (no `input_dirty` on pass-through keys).
2. `sc_worker_main` encodes `Input { pane_id, data }` (same 13-byte header as v1) and writes to overlapped pipe.
3. Host wakes from `WaitForMultipleObjects`, writes to ConPTY, arms 0.5 ms `SH_FAST_POLL_NS` high-res timer (`pkg/pipe/win_pipe.blood:1503`), reads echo, feeds `vt.Terminal` once, writes `Output { pane_id, data }`.
4. `sc_worker_main` wakes, pushes `ScEvent.Output`, calls `dm_wake_ui` (`blood_ui_post_event`); Bloodterm feeds `PaneState` and presents via `bt_echo_wait`.

No `SessionState`, revision check, or reply is ever sent on normal keystrokes or output; title/CWD changes send a tiny `PaneMeta` frame only when changed. Pending `ReadPane` waiters sit on a host list checked in `sh_compute_wait_ns` and never block shell I/O.

## 9. SSH on Windows

Verified in `pkg/pipe/win_pipe.blood:1674`: `win_spawn_detached` uses `CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP`, checks `IsProcessInJob` + `QueryInformationJobObject`, and uses `CREATE_BREAKAWAY_FROM_JOB` when inside a `KILL_ON_JOB_CLOSE` job (failing `Error.BreakawayDenied` if disallowed).

The following SSH behaviors are **guesses** until tested on a real Windows OpenSSH host:

- **Guess 1 (Job Object)**: Windows `sshd` likely places SSH sessions in a Job Object with `KILL_ON_JOB_CLOSE`. If `BREAKAWAY_OK` is absent, `bmux` over SSH will fail to start a surviving host (`BreakawayDenied`), though it can still attach to an existing one.
- **Guess 2 (Logon session teardown)**: Even after breakaway, closing the SSH logon session may terminate background processes bound to that logon token unless `CREATE_NO_WINDOW` and the service configuration allow it to outlive the session.
- **Guess 3 (Integrity RID mismatch)**: On Windows OpenSSH, an admin account often gets a **High** integrity token over SSH while the interactive desktop runs at **Medium**. Because the pipe name includes `<rid>`, SSH and local Bloodterm would land on different hosts and not see each other's sessions.

**Tests to run on Windows**: (1) SSH in, run `bmux new -d ssh-test`, record host PID, disconnect both cleanly (`exit`) and abruptly (`~.`), reconnect and run `bmux list`. (2) Inspect the SSH shell's Job Object flags and `whoami /groups` integrity level vs local Bloodterm. (3) Start a session in local Bloodterm, then SSH in and run `bmux list` / `bmux attach`. (4) Repeat with the local desktop signed out.

## 10. Order of work

Every step keeps `bloodterm` building and passing `blood check` and `blood test`.

| Step | Scope & File ownership | Parallel with | Verification check |
| --- | --- | --- | --- |
| 1 (done) | Move, not copy: `pkg/session/` with `pty_shell`, `shell_env`, `console_win.c`, `projects`, and the protocol, store, host and client files as they are. Bloodterm uses the package; messages and behaviour stay the same | - | All tests; no `ui` in `pkg/session/package.blood`; shells from before the change reattach; typing latency check |
| 2 (done) | v2 messages in `mux_proto.blood`, beside v1 until step 7 | 3 | Round-trip and corrupt-frame tests |
| 3 (done) | Host-owned sessions, tabs and splits in `mux_store.blood`, `layout.blood`; reading text; `build_sessionizer_items` | 2 | Tree edits, conflicts, plain read |
| 4 (done) | v2 host and client beside v1 (`mux_host.blood`, `mux_client.blood`), on their own pipe | - | Real shells, no window; reconnect; send, read, results, waits |
| 5 (done) | `bmux` commands, tabs, splits, picker, and config file in `apps/bmux/` | 6 | `blood test apps/bmux/`; ConPTY end-to-end & latency checks; a full day of use in WezTerm |
| 6 (done) | Bloodterm on v2 (`src/session_bridge.blood`, `src/main.blood`) behind hidden `bmux_sessions = true` in `config.toml` (default `false`) | 5 | All tests with the setting on and off; `scripts/check-shared-sessions.py` |
| 7 | v2 on by default, v1 files removed | - | Session started in WezTerm opens in Bloodterm with its splits, and back |
| 8 | Run SSH checklist (§9) on Windows | — | Document verified results in `docs/bmux.md` |

## Decided

1. Picking a project in Bloodterm switches the current window. `Ctrl+Shift+N` still opens a second one.
2. `bmux split` splits top and bottom by default, as in tmux.
3. `bmux attach` to a session already open in another window focuses that window.
4. `projects` accepts one folder or a list. bmux uses Bloodterm's when it has none.
5. Administrator and normal sessions stay apart, over SSH too.
