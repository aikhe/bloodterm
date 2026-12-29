# Development

Install Blood 0.0.26, then fetch the libraries once.

```powershell
blood pkg fetch
blood check
blood build --dev bloodterm.main -o build\bloodterm.exe
blood build launcher.main -o build\bmux.exe
```

`--dev` builds faster but prints output about three times slower. `scripts\install.ps1` uses the release options.

## Architecture

1. **Session host:** A [background process](../pkg/session/mux_host.blood) owns every shell, tab, and split. GUI windows and `bmux` clients attach over a [user-scoped private pipe](../pkg/pipe/win_pipe.blood), so closing or restarting a window leaves shells running.
2. **Shell runtime:** On Windows, each split runs inside a bundled Microsoft [ConPTY](../pkg/session/console_win.c) runtime with shell integration for working directory and prompt tracking.
3. **Terminal & renderer:** Blood's VT parser and a native Direct3D 11 / DirectWrite renderer (from [aikhe/blood:fast-windows](https://github.com/aikhe/blood/tree/fast-windows)) draw text, box-drawing, and inline images.
4. **UI chrome:** [Tabs, splits, search, and Settings](../src/chrome.blood) are rendered directly by Bloodterm inside a native OS window.

## Layout

| Folder | Contents |
| --- | --- |
| `src` | The app: window, tabs, settings, and shortcuts |
| `apps/bmux` | bmux library (CLI, TUI, and `bmux mcp`) |
| `apps/bmux-cli` | Standalone `bmux` entry point for macOS/Linux |
| `apps/launcher` | The small Windows launcher behind the `bloodterm` and `bmux` commands |
| `pkg/session` | Session host, protocol, split layout, and project search |
| `pkg/pipe` | Named pipes that only the same user can open |
| `pkg/desktop` | Title bar, notifications, and other OS desktop features |

The main files in `src`:

| File | Contents |
| --- | --- |
| `main` | Startup and the main loop |
| `app` | The app's state, shared by the files below |
| `input`, `actions` | Keys and mouse, and what they do |
| `windows`, `panes`, `shells` | Opening, closing, and resizing them |
| `session_ops`, `session_events` | Requests to the session host, and its answers |
| `agents`, `agent_events` | What coding agents say they are doing, and telling you about it |
| `look`, `fonts`, `frame` | Colors, fonts, and drawing |
| `chrome`, `overlays` | Tabs and splits, and what opens over them |
| `config`, `config_io`, `settings_edit` | Reading and changing settings |

The other libraries are pinned to one commit of [aikhe/blood](https://github.com/aikhe/blood/tree/fast-windows). To change them, push to that branch, update every `rev` in the `package.blood` files, and run `blood pkg lock`.

## Tests

```powershell
blood test src/
blood test apps/bmux/
blood test pkg/desktop/
blood test pkg/pipe/
blood test pkg/session/   # on its own, it measures time
```

## Packaging

`scripts\package.ps1` builds a zip to install on another PC.
