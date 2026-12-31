# bmux

> **Experimental:** `bmux` is still early and its CLI, shortcuts, and MCP interface may change.

`bmux` is a standalone terminal multiplexer executable (`bmux_cli.main`) separate from `bloodterm`. It runs in any terminal and keeps your shells going after you close it. It can also share its sessions with Bloodterm: once you turn on `persist_sessions = true` in `config.toml` (or **Keep shells running after closing** in Settings) and restart Bloodterm, `bmux attach` inside Bloodterm opens the session in Bloodterm's own tabs and splits.

## Install

- **Linux:** download the standalone `bmux-<version>-linux-<arch>.tar.gz` from Releases and copy `bmux` onto your `PATH` (for example `~/.local/bin/bmux`), or pass `--with-bmux` to `scripts/install.sh` when building from source.
- **Windows:** `bmux.exe` is built as a standalone console binary alongside `bloodterm.exe` in the Windows installer/zip (pass `-SkipBmux` to `scripts\install.ps1` to omit it).

## Keys

Press `Ctrl+B`, then:

| Key | Action |
| --- | --- |
| `s` | Pick a session or Git project |
| `C` | New session |
| `c`, `n`, `p`, `1` to `9` | New, next, previous, or numbered tab |
| `"`, `%` | Split down or right |
| Arrows | Move between panes |
| `z` | Zoom the pane |
| `[` | Scroll, search, and copy |
| `x`, `&` | Close the pane or tab |
| `d` | Leave. The shells keep running |
| `?` | List all shortcuts |

While scrolling:

| Key | Action |
| --- | --- |
| Arrows, `h` `j` `k` `l` | Move |
| `w` `b`, `0` `$`, `g` `G` | Jump by word, in the line, in the history |
| `PgUp` `PgDn`, `Ctrl+U` `Ctrl+D` | Scroll |
| `/` `?`, then `n` `N` | Search, then go to the next or previous match |
| `v` or `Space` | Select |
| `y` or `Enter` | Copy and leave |
| `q` or `Esc` | Leave |

The mouse wheel scrolls, and dragging over text copies it.

## Commands

| Command | Action |
| --- | --- |
| `bmux [attach] [name]` | Opens a session |
| `bmux pick` | Opens the picker |
| `bmux new [name]` | Starts a session. `-d` leaves it in the background |
| `bmux new-tab`, `bmux split` | Opens a tab or pane, and prints its id. `-h` splits to the right |
| `bmux send` | Types text or keys into a pane. `-e` presses Enter |
| `bmux read` | Prints what a pane shows |
| `bmux list` | Lists sessions, or panes with `--panes` |
| `bmux rename`, `bmux kill`, `bmux detach` | Renames, closes, or leaves a session |
| `bmux mcp` | Runs the native stdio MCP server for coding agents |

`-t` picks the target: a pane id, a session name, or `name:2` for its second tab. Without it, commands use the pane they run in. `--json` prints JSON, and `bmux <command> --help` lists every option.

### Scripts and agents

```powershell
$id = bmux split -h -- cargo test
bmux read -t $id --wait-exit --timeout 60000

bmux send -t $id -e "git status"
bmux read -t $id --wait-command --timeout 60000
```

`--wait-exit` waits for the program to end, and `--wait-command` waits for the command typed last in PowerShell (Windows) or `bash`/`zsh`/`fish` (Linux). For anything else, `--wait-idle 500` waits until the pane has been quiet for that many milliseconds.

| Exit code | Meaning |
| ---: | --- |
| 0 | Done |
| 1 | Error |
| 2 | Wrong arguments or no target |
| 3 | Session or pane not found |
| 4 | The wait timed out |
| 5 | Permission mismatch, such as an administrator's session |

### MCP server (`bmux mcp`)

`bmux mcp` runs a native JSON-RPC 2.0 stdio MCP server directly against Bloodterm's local session pipe (no Node.js or shell wrapper). It exposes six tools:

- `bmux_list`: list open sessions or panes
- `bmux_open`: open a visible split (`h` / `v`), tab, or detached session
- `bmux_run`: run a command in a warm shell pane and wait (`command` for a single-line command via OSC 133, or `idle`) in one call
- `bmux_send`: send UTF-8 text or named keys (`C-c`, `Enter`, arrows, etc.)
- `bmux_read`: read screen/scrollback text or wait for `command`, `exit`, or `idle`
- `bmux_kill`: close a pane or session created by the agent

Register `bmux mcp` in your agent host:

```powershell
# Claude Code (Windows)
claude mcp add -s user bmux -- "$env:LOCALAPPDATA\Programs\bloodterm\bmux.exe" mcp
```

```bash
# Claude Code (Linux)
claude mcp add -s user bmux -- "$HOME/.local/bin/bmux" mcp
```

```toml
# Codex (~/.codex/config.toml)
[mcp_servers.bmux]
command = 'bmux' # or full path to bmux / bmux.exe
args = ['mcp']
enabled = true
```

Coding agents that emit OSC 7501 (such as Claude Code and Codex) report status directly to Bloodterm without any external hook script.

## Settings

`%APPDATA%\bmux\config.toml` (Windows) or `$XDG_CONFIG_HOME/bmux/config.toml` (`~/.config/bmux/config.toml`, Linux) is optional and reloads when you save it.

```toml
prefix = "ctrl+a"
shell = ["pwsh", "-NoLogo"]
projects = ["~/code", "~/work"]

[keys]
"|" = "split_right"
"&" = "none"
```

Without `projects`, bmux uses the ones from Bloodterm's config. Actions for `[keys]`:

- Tabs: `new_tab`, `next_tab`, `prev_tab`, `select_tab_1` to `select_tab_9`, `rename_tab`, `close_tab`
- Panes: `split_down`, `split_right`, `focus_left`, `focus_right`, `focus_up`, `focus_down`, `resize_left`, `resize_right`, `resize_up`, `resize_down`, `toggle_zoom`, `close_pane`
- Other: `open_picker`, `copy_mode`, `copy_mode_page_up`, `new_session`, `rename_session`, `detach`, `send_prefix`, `show_help`, `none`
