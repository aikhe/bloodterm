---
name: bloodterm-bmux
description: Use bmux to run dev servers, watchers, builds, tests, and interactive terminal workflows live inside visible Bloodterm splits and tabs instead of hidden background shells. Use when working in a Bloodterm/bmux workspace ($BMUX_PANE set) or when asked to open, inspect, control, or read Bloodterm panes and sessions.
---

# Bloodterm + `bmux` Workspace Automation

`bmux` shares its live session host with Bloodterm. Any split or tab you open with `bmux` appears immediately inside the user's Bloodterm window—so the user can watch logs, scroll, or take over typing, and you can read output and send commands programmatically.

> **Prefer MCP tools when available:** If the native `bmux mcp` server tools (`bmux_list`, `bmux_open`, `bmux_run`, `bmux_send`, `bmux_read`, `bmux_kill`) are available, use them directly—they speak straight to Bloodterm's session pipe with zero shell wrapper overhead and no quoting issues. Fall back to the CLI commands below when MCP isn't attached.

## When to use `bmux`

- **Long-lived processes:** dev servers (`npm run dev`, `cargo watch`), tunnels, file watchers, or databases that should stay visible and running.
- **Interactive or noisy builds/tests:** commands where live streaming output in a side split beats a silent background shell.
- **Inspecting existing panes:** checking logs, errors, or state already running in the user's Bloodterm session.

Skip `bmux` for trivial one-line checks (`git status`, quick file reads) where your normal shell tool is faster.

## Core Commands

Always prefer `--json` when capturing IDs or parsing output.

### 1. Discover sessions and panes
```powershell
bmux list --json
bmux list --panes --json
bmux list --panes --session <name-or-id> --json
```
Inside a Bloodterm pane, `$env:BMUX_PANE` and `$env:BMUX_SESSION` are already set and act as the default `-t` target. Outside Bloodterm, pass `-t <pane_id>` or `-t <session>` explicitly (pick from `bmux list --json`).

### 2. Open a live split or tab
```powershell
# Side-by-side split (use -v for top/bottom), running a command directly
$pane = bmux split -h -c "C:\path\to\project" --json -- npm run dev | ConvertFrom-Json
$id = $pane.pane_id

# Or open a shell split in the current session, or a new named tab
$pane = bmux new-tab -n "server" -c "C:\path\to\project" --json -- npm run dev | ConvertFrom-Json

# Detached session (when creating a dedicated workspace)
$sess = bmux new -d "my-app" -c "C:\path\to\project" --json | ConvertFrom-Json
```

### 3. Send commands or keys to a pane
```powershell
# Simple command + Enter
bmux send -t $id -e "cargo test"

# Complex command with quotes/spaces: pipe via stdin using `-` to avoid quoting issues
'npm run test -- --grep "auth flow"' | bmux send -t $id -e -

# Interrupt or send control keys (Enter, Esc, Tab, C-a..C-z, Up/Down/Left/Right, F1..F12)
bmux send -t $id --key C-c
```

### 4. Read output and wait reliably
Never poll with `sleep` loops—use `bmux read`'s built-in wait flags:
```powershell
# One-shot command launched via `bmux split -- <cmd>` (waits until process exits)
bmux read -t $id --wait-exit --timeout 60000 --json

# Command typed into an interactive PowerShell pane (waits for OSC 133 prompt return)
bmux send -t $id -e "cargo test"
bmux read -t $id --wait-command --timeout 60000 -n 80

# Dev servers, watchers, or non-PowerShell TUIs (waits until output settles for N ms)
bmux read -t $id --wait-idle 800 --timeout 15000 -n 60

# Snapshot recent lines or full scrollback without waiting
bmux read -t $id -n 100
bmux read -t $id --scrollback
```
`--json` returns `{"pane_id","state","exit_code","alt_screen","text"}`.

### 5. Clean up only panes you created
```powershell
bmux kill -t $id
```
**Safety rules:**
- Never run `bmux kill --all` or kill a session/pane you did not create unless the user explicitly asks.
- When leaving a dev server running for the user, tell them the pane ID and tab/session name so they know where it is.

## Exit Codes
| Code | Meaning |
| ---: | --- |
| `0` | Success |
| `1` | Runtime error |
| `2` | Bad arguments or missing target |
| `3` | Session or pane not found |
| `4` | `--wait-*` timed out |
| `5` | Permission mismatch (e.g., elevated admin session) |
