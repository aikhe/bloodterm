# Settings

Settings live in `%APPDATA%\bloodterm\config.toml` on Windows or `$XDG_CONFIG_HOME/bloodterm/config.toml` (`~/.config/bloodterm/config.toml`) on Linux, and reload when you save the file. `Ctrl+,` changes the common ones without editing the file. A misspelled name or bad value shows a message and keeps the default.

Plain settings go above tables such as `[colors]`. You can also pass `--config <path>`, `--dir <path>`, `--cmd <command>`, or `--version` when launching `bloodterm`.

```toml
theme = "Blood"
font_family = "JetBrainsMono Nerd Font"
font_size = 12
background_opacity = 0.9
background_blur = "acrylic"
tab_bar_position = "top"
window_padding_x = 8

[colors]
background = "#101010"

[keys]
"ctrl+alt+right" = "next_tab"
```

Inspect or validate your setup from the CLI:

```powershell
bloodterm +show-config            # current config (add --default for built-ins)
bloodterm +validate-config        # check config.toml and exit non-zero on errors or warnings
bloodterm +list-themes            # list built-in and custom themes
bloodterm +list-fonts             # list fixed-width fonts (add --family <name> to filter)
bloodterm +list-colors            # print active colors as a [colors] table
bloodterm +list-keybinds          # print active shortcuts (add --default for built-ins)
bloodterm +list-actions           # list all action names for [keys]
```

## Text

| Setting | Default | What it does |
| --- | --- | --- |
| `font_family` | `""` | Any installed fixed-width font. Settings > Text or `bloodterm +list-fonts` lists them (add `--family <name>` to filter). Empty tries JetBrains Mono, its Nerd Font version, then platform fallbacks (Cascadia Mono / Consolas on Windows; DejaVu Sans Mono / Liberation Mono / Ubuntu Mono / `monospace` on Linux). Characters it lacks come from other installed fonts; on Linux, Chinese, Japanese and Korean need one such as Noto Sans CJK, and color emoji need Noto Color Emoji. |
| `font_family_bold`, `font_family_italic`, `font_family_bold_italic` | `""` | A different font for one style. |
| `font_weight` | `"regular"` | `"thin"` to `"black"`, or `100` to `900`. |
| `font_style` | `"regular"` | `"regular"` (or `"normal"`) or `"italic"`. |
| `font_size` | `12` | 6 to 72. |
| `line_height` | `1.0` | 0.8 to 2.5 times the font's own height. |
| `cell_width` | `1.0` | 0.7 to 1.8 times the font's own width. |
| `font_features` | `[]` | OpenType features, such as `["-calt"]` to turn ligatures off. |
| `minimum_contrast` | `1` | 1 to 21. Higher values adjust text that is hard to read on its background. |
| `bold_is_bright` | `false` | Shows bold text in the bright version of its color. |
| `faint_opacity` | `0.62` | 0.1 to 1. How strong faint text is. |

## Colors

| Setting | Default | What it does |
| --- | --- | --- |
| `theme` | `"Blood"` | A [built-in theme](#themes), or the name of a `themes/<name>.toml` file next to `config.toml`. Settings > Look and `bloodterm +list-themes` list them all. |
| `background_opacity` | `1.0` | 0.1 to 1. Lower values let the desktop show through. |
| `background_blur` | `"none"` | Blurs what is behind a see-through window: `"blur"`, `"acrylic"` or `"mica"`. Windows 10 has no `"mica"`. |
| `background_image` | `""` | A PNG or JPEG behind all splits. `~` is your home folder, and other paths start at the config folder. |
| `background_image_opacity` | `1.0` | 0 to 1. Lower values keep text readable. |
| `background_image_fit` | `"cover"` | `"cover"`, `"contain"`, `"stretch"` or `"none"` for its own size. |
| `background_image_position` | `"center"` | `"center"`, `"top"`, `"bottom"`, `"left"`, `"right"`, or a corner such as `"top left"`. |
| `background_image_repeat` | `false` | Repeats an image that is smaller than the window. |

The `[colors]` table overrides the theme. Colors you leave out are made from `background`, so a new background alone already changes the tabs, search and settings with it. `bloodterm +list-colors` prints every color in use as a table you can copy:

- `foreground`, `background`
- `cursor`, `cursor_text`, `cursor_trail`: the trail is the color of the cursor unless you set one. With `cursor_trail = "blood"` it is blood red and colors the cursor too
- `selection`, `selection_text`
- `link`
- `search`, `search_active`
- `bold`: bold text without a color of its own
- `tab_bar`, `tab_bar_border`, `tab_text`, `tab_active`, `tab_active_text`, `tab_active_border`: the bar (also behind the window buttons, and the Windows 11 title bar when `title_bar = true`; Windows 10 ignores title bar color), an optional 1px edge line, the text on its tabs, and the background, text and border of the open tab
- `session_text`, `session_active`, `session_active_text`, `session_active_border`: the text of the sessions in the bar, and with `session_list = "all"` the background, text and border of the open one (border falls back to `tab_active_border`)
- `bar_button`: the color of `+` buttons (`new_tab`, `new_session`) in the bar
- `split`: the line between splits
- `split_active`: the lines around the split you are in
- `unfocused_split`: what the other splits fade toward
- `gap`: the space around and between splits
- `scrollbar`
- `window_border`: the border of the window. Windows 11 only
- `ui_text`, `ui_muted`: the text of the tabs, search, settings and questions, and the quieter text beside it
- `ui_panel`, `ui_border`: the background of the search, questions, find bar and messages, and a line around them. There is no line until you set a color
- `ui_selected`, `ui_selected_text`: the chosen row and the main button
- `ui_hover`: the row or button under the pointer
- `ui_button`: the other button of a question
- `ui_alert`: the mark on a tab when a coding agent needs you
- `palette`: up to 16 colors in the usual terminal order. An empty `""` keeps Blood's color.

### Themes

Pick one in Settings > Look, or set its name, such as `theme = "Nord"`. Your own `[colors]` still go on top of it. These come with Bloodterm:

Blood, Blood Light, Ayu Dark, Ayu Light, Ayu Mirage, Catppuccin Frappe, Catppuccin Latte, Catppuccin Macchiato, Catppuccin Mocha, Dawnfox, Dayfox, Dracula, Everforest Dark, Everforest Light, Flexoki Dark, Flexoki Light, GitHub Dark, GitHub Light, Gruvbox Dark, Gruvbox Light, Kanagawa Dragon, Kanagawa Lotus, Kanagawa Wave, Monokai Pro, Nightfox, Nord, Nord Light, One Dark, One Light, Oxocarbon Dark, Oxocarbon Light, Poimandres, Rose Pine, Rose Pine Dawn, Rose Pine Moon, Solarized Dark, Solarized Light, Tokyo Night, Tokyo Night Day, Tokyo Night Moon, Tokyo Night Storm, Vesper.

To make your own, write a file with the same names as `[colors]`, without the table. Save it as `%APPDATA%\bloodterm\themes\moss.toml` on Windows or `$XDG_CONFIG_HOME/bloodterm/themes/moss.toml` (`~/.config/bloodterm/themes/moss.toml`) on Linux and set `theme = "moss"`. It reloads when you save it. Terminal colors you leave out stay Blood's, while bar and UI colors you leave out follow `background` (not Blood's red open tab and session). A file with the name of a built-in theme replaces it.

```toml
foreground = "#d5dccb"
background = "#12160f"
cursor = "#a3c76d"
selection = "#38482a"
split = "#262e1f"
split_active = "#a3c76d"
tab_bar = "#0c0f0a"
tab_text = "#7d8a70"
tab_active_text = "#eef3e6"
ui_text = "#eef3e6"
ui_muted = "#7d8a70"
ui_panel = "#1b2117"
ui_border = "#2f3a27"
ui_selected = "#a3c76d"

palette = [
    "#262e1f", "#d9705f", "#a3c76d", "#d9b451", "#7fa7c4", "#b98fc0", "#78bba6", "#c3cbb7",
    "#5d6952", "#ee8c7b", "#bfe08a", "#f0d07a", "#9fc3dd", "#d2abd8", "#97d6c2", "#eef3e6",
]
```

## Cursor

| Setting | Default | What it does |
| --- | --- | --- |
| `cursor_style` | `"block"` | `"block"`, `"bar"` or `"underline"`. Apps can still change it while they run. |
| `cursor_blink` | `true` | Whether it blinks. |
| `cursor_blink_interval` | `530` | Milliseconds it stays on, and then off. 100 to 5000. |
| `cursor_opacity` | `1.0` | 0.1 to 1. |
| `cursor_thickness` | `2` | Thickness of the bar and the underline, 0.5 to 12. |
| `cursor_trail` | `"blood"` | What follows the cursor when it jumps: `"none"`, `"smooth"`, or `"blood"`. `"none"` turns the trail off. `"smooth"` is a streak that catches up. `"blood"` smears, splashes and drips, and leaves stains that dry and fade, and the cursor itself is a drop of blood. |
| `cursor_trail_duration` | `0.4` | Seconds until the end of the trail catches up, 0.05 to 3. |
| `cursor_trail_threshold` | `2` | Jumps of this many cells or fewer leave no trail, so typing stays clean. 0 to 500. |
| `cursor_trail_blood` | `1.0` | How much blood a jump spills, 0.1 to 3. |
| `cursor_trail_gravity` | `1.0` | How hard the blood runs down, 0 to 4. At 0 it stays where it lands. |
| `cursor_trail_fade` | `6.0` | Seconds until a stain is gone, 0.5 to 120. |

## Window

| Setting | Default | What it does |
| --- | --- | --- |
| `title_bar` | `false` | Shows the Windows title bar above the tabs. Follows `tab_bar` (or `background`) on Windows 11; Windows 10 keeps its system title bar color. |
| `window_buttons` | `true` | Shows the minimize, maximize and close buttons. `false` also hides the Windows title bar, whatever `title_bar` says, so the terminal reaches the top of the window unless the tabs are there. Windows only: on Linux the desktop decides. |
| `window_columns`, `window_rows` | `100`, `30` | Size of a new window. |
| `window_maximized` | `false` | Opens windows maximized. |
| `window_fullscreen` | `false` | Opens windows in fullscreen. |
| `window_position` | `[]` | `[x, y]` in screen pixels for the first window (Windows and Linux X11; ignored on Wayland, where the compositor controls placement). |
| `window_corners` | `"small"` | `"round"`, `"small"` or `"square"`. Windows 11 only. |
| `padding_x`, `padding_y` | `4`, `4` | Space around the text in each split, 0 to 64. At 0 the text touches the edge. |
| `window_padding_x`, `window_padding_y` | `4`, `4` | Space around all splits together, 0 to 64. |
| `padding_balance` | `false` | Shares the space that is left over around the text evenly between the sides. |
| `scrollbar` | `"auto"` | `"auto"` shows it while you scroll, `"always"` whenever there is history, `"never"` not at all. |

A list sets each side of a padding: `padding_x = [left, right]`, `padding_y = [top, bottom]`.

`F11` switches fullscreen, and the action `toggle_always_on_top` keeps a window above the others (Windows, macOS, and Linux X11; not supported on Wayland).

## Tabs and sessions

| Setting | Default | What it does |
| --- | --- | --- |
| `tab_bar` | `"always"` | `"always"` also shows a single tab. `"auto"` hides a single tab. `"never"` hides the bar. |
| `tab_bar_position` | `"top"` | `"top"`, `"bottom"`, `"left"` or `"right"`. On the left and right, tabs are below each other. |
| `tab_bar_height` | `32` | Height of the bar, up to 100. `0` picks the usual height. With the window buttons in it, it is at least 32. On the left and right, this is the height of each tab. |
| `tab_bar_width` | `140` | Width of the bar on the left or right, 60 to 600. |
| `tab_bar_padding_x`, `tab_bar_padding_y` | `4`, `4` | Space around the tabs in the bar, 0 to 64. A list sets each side. |
| `tab_title` | `"{title}"` | Text on a tab, from `{index}`, `{title}` and `{folder}`, such as `"{index}: {folder}"`. |
| `tab_width` | `200` | The widest a tab gets, 60 to 1000. |
| `tab_fill` | `false` | The tabs share the whole bar. |
| `tab_padding` | `8` | Space beside the name inside a tab, 0 to 64. |
| `tab_gap` | `4` | Space between tabs, 0 to 64. |
| `tab_radius` | `4` | Rounds the corners of the open tab, 0 to 32. |
| `tab_font_size` | `12` | 8 to 32. |
| `tab_close_button` | `"always"` | `"always"` or `"never"` (`true`/`false` also work). |
| `bar_left` | `["tabs", "new_tab"]` | What is on the left of the bar, in order. |
| `bar_center` | `[]` | What is in the middle of the window. |
| `bar_right` | `["sessions", "new_session"]` | What is on the right, before the window buttons. |
| `session_list` | `"all"` | `"all"` lists every session, and a click switches to it. `"current"` shows only the open one. A click on the open one opens the search. |
| `session_numbers` | `false` | Shows the number that `goto_session` takes. |
| `session_width` | `200` | The widest a session gets, 40 to 1000. |

The three places hold `"sessions"`, `"new_session"`, `"tabs"` and `"new_tab"`. Each shows once, and one that is in no list is hidden. With the bar on the left or right of the window, the places are its top, middle and bottom. Sessions use the padding, gap, corners and text size of the tabs. When they don't all fit, the open one stays, and `+2` leads to the others.

`tab_align`, `new_tab_button` and `session_name` from older configs still work.

The bar also holds the window buttons and is what you drag the window by. Without it, use `Win` with the arrow keys, or `Alt+Space`. `title_bar = true` brings back the Windows title bar.

## Search, questions and settings

These also style the find bar, the messages and the preview of a link. Their colors are in `[colors]`.

| Setting | Default | What it does |
| --- | --- | --- |
| `ui_font_family` | `""` | Their font, which the tabs also use. Empty matches the main terminal font; `"system"` uses the OS UI font. |
| `ui_font_weight` | `"match"` | `"match"` (uses `font_weight`), `"thin"` to `"black"`, or `100` to `900`. |
| `ui_font_style` | `"match"` | `"match"` (uses `font_style`), `"regular"`, or `"italic"`. |
| `ui_font_size` | `12` | 8 to 24. |
| `ui_row_height` | `24` | Height of a row in the search, 20 to 64. The other rows and bars follow it. |
| `ui_radius` | `8` | Rounds the corners, 0 to 32. |
| `ui_border_width` | `1` | 0 to 8. The border shows once `ui_border` has a color. |
| `ui_shadow` | `false` | Shows a shadow around the search and questions. |
| `ui_dim` | `0.2` | 0 to 0.9. How much they darken the window behind them. |
| `search_width` | `400` | 200 to 1600. |
| `search_rows` | `10` | How many results show at once, 3 to 40. |
| `search_position` | `"top"` | `"top"` or `"center"`. |

## Splits

| Setting | Default | What it does |
| --- | --- | --- |
| `split_width` | `1` | Width of the line between splits, 0 to 16. |
| `split_gap` | `0` | Empty space around that line, 0 to 64. |
| `unfocused_split_opacity` | `1.0` | 0.1 to 1. Fades the splits you are not in. |

## Mouse

| Setting | Default | What it does |
| --- | --- | --- |
| `right_click`, `middle_click` | `"none"` | `"none"`, `"copy"`, `"paste"` or `"copy_or_paste"`, which copies when text is selected. |
| `copy_on_select` | `false` | Copies text as soon as you select it. |
| `scroll_speed` | `1.0` | 0.1 to 20 times the normal speed. |
| `focus_follows_mouse` | `false` | Focuses the split under the pointer. |

Apps that use the mouse, such as Neovim, get the clicks instead. Hold `Shift` to keep them.

## Shell

| Setting | Default | What it does |
| --- | --- | --- |
| `shell` | `""` | A path, program on `PATH`, or command list, such as `"pwsh"`, `["pwsh", "-NoLogo"]`, `"zsh"`, or `"fish"`. Empty means Windows PowerShell on Windows or `$SHELL` (`/bin/sh` fallback) on Linux. |
| `start_folder` | `""` | The folder new shells open in, such as `"~/code"`. |
| `inherit_folder` | `true` | Opens new tabs and splits in the current folder instead of `start_folder`. |
| `exit_behavior` | `"close_on_clean_exit"` | What happens when a shell ends. `"close"` always closes the split, and `"hold"` always keeps it. |
| `scrollback_lines` | `10000` | Lines of history for each new shell. |
| `shell_integration` | `true` | Tracks the current folder and jumps between prompts in PowerShell (Windows) and `bash`/`zsh`/`fish` (Linux). |
| `projects` | `""` | A folder (or list of folders, such as `["~/code", "~/work"]`) with your Git projects, to find them with `Ctrl+Shift+P`. |

The `[env]` table sets environment variables for new shells.

## Safety and sessions

| Setting | Default | What it does |
| --- | --- | --- |
| `persist_sessions` | `false` | Keeps shells running after the window closes and shares sessions with `bmux`. Needs a restart. |
| `confirm_close` | `true` | Asks before closing something that is running. |
| `paste_protection` | `true` | Asks before pasting several lines, which could run right away. |
| `clipboard_write` | `"allow"` | Whether apps can set the clipboard: `"allow"`, `"ask"` or `"deny"`. |
| `bell_visual` | `true` | Flashes the window when an app rings the bell. |
| `notifications` | `true` | Shows notifications from programs, unless you are looking at that split. |
| `agent_notifications` | `true` | Also says when a coding agent needs you, is done, or failed. |

## Keys

Settings > Keys changes shortcuts. The `[keys]` table does the same, and can add shortcuts that type text:

```toml
[keys]
"ctrl+alt+right" = "next_tab"
"ctrl+shift+g" = 'text:git status\r' # \r presses Enter
"ctrl+shift+q" = "unbind"            # switches a default shortcut off
```

`bloodterm +list-keybinds` prints the shortcuts in use, ready to copy into the table (add `--default` for built-in shortcuts). `bloodterm +list-actions` prints every action name.

Default shortcuts (Ghostty-compatible on Windows and Linux; standard `Cmd` equivalents on macOS):

| Keys | Action |
| --- | --- |
| `Ctrl+,`, `Ctrl+Shift+,` | Open Settings, reload config |
| `Ctrl+Shift+P` | Command palette (tabs, sessions, Git projects, commands) |
| `Ctrl+Shift+F` | Search scrollback output |
| `Ctrl+Shift+A` | Jump to a coding agent that needs attention |
| `Ctrl+Shift+T`, `Ctrl+Shift+W` | New tab, close split or tab |
| `Ctrl+Shift+N`, `Alt+F4`, `Ctrl+Shift+Q` | New window, close window, quit |
| `Ctrl+Tab`, `Ctrl+Shift+Tab`, `Ctrl+PageDown`/`PageUp`, `Ctrl+Shift+Left`/`Right`, `Alt+1`–`9` | Switch tabs |
| `Ctrl+Shift+PageUp`, `Ctrl+Shift+PageDown` | Move tab left, move tab right |
| `Ctrl+Shift+O`, `Ctrl+Shift+E` | Split right, split down |
| `Ctrl+Alt+Arrows` | Move focus between splits |
| `Super+Ctrl+Shift+Arrows` | Resize splits |
| `Ctrl+Shift+Enter` | Toggle split zoom |
| `Ctrl+Shift+C`/`V`, `Ctrl+Insert`/`Shift+Insert` | Copy, paste |
| `Ctrl+=`/`+`, `Ctrl+-`, `Ctrl+0` | Increase, decrease, reset font size |
| `Shift+PageUp`/`PageDown`, `Shift+Home`/`End` | Scroll page up/down, scroll to top/bottom |
| `Ctrl+Shift+Up`/`Down`, `Ctrl+Shift+K` | Jump to previous/next prompt, clear screen |

A few actions have no default shortcut until you give them one, such as session shortcuts (`new_session`, `next_session`, `previous_session`, `goto_session:1`–`9`, `rename_session`, `close_session`), `rename_tab`, `toggle_background_opacity`, `toggle_tab_bar`, `toggle_always_on_top`, and `equalize_splits`.

## Layouts

Starting points to copy and change.

Compact, with small tabs below the text:

```toml
font_size = 11
tab_bar_position = "bottom"
tab_bar_height = 24
tab_font_size = 12
tab_title = "{index} {title}"
tab_close_button = false
bar_left = ["tabs"]
scrollbar = "never"
```

Every session on the left, with the tabs in the middle:

```toml
bar_left = ["sessions"]
bar_center = ["tabs", "new_tab"]
session_list = "all"
session_numbers = true
```

Tabs on the left, with splits that stand apart:

```toml
tab_bar = "always"
tab_bar_position = "left"
tab_radius = 6
tab_gap = 2
window_padding_x = 8
window_padding_y = 8
split_width = 0
split_gap = 8
padding_x = 16
padding_y = 14

[colors]
gap = "#1c1c1c"
tab_bar = "#1c1c1c"
```

Round tabs that share the whole bar:

```toml
tab_bar = "always"
tab_fill = true
tab_radius = 8
tab_gap = 4
tab_bar_height = 40
tab_bar_padding_y = 6
```

Tabs at the bottom and the terminal up to the top edge, without window buttons. `Win` with the arrow keys moves the window:

```toml
window_buttons = false
tab_bar_position = "bottom"
tab_bar_height = 24
```

Only the terminal. `Win` with the arrow keys moves the window:

```toml
tab_bar = "never"
padding_x = 20
padding_y = 20

[keys]
"ctrl+alt+b" = "toggle_tab_bar"
```

A square search in the middle, with a red row and a thin line around it:

```toml
search_position = "center"
search_width = 560
ui_radius = 0
ui_shadow = false

[colors]
ui_border = "#2a2a2a"
ui_selected = "#dc1f3a"
```

Glass over a faint picture:

```toml
background_image = "~/Pictures/wallpaper.jpg"
background_image_opacity = 0.2
background_opacity = 0.9
background_blur = "acrylic"
```

## Platform notes

- `glass`, `option_as_alt`, `bell_haptic`, and `quick_terminal_hotkey` only apply on macOS.
- `title_bar`, `window_buttons`, `window_corners`, `window_border`, `background_blur`, and `background_image` currently apply on Windows only.
- On Linux under Wayland, `window_position` and `toggle_always_on_top` are not supported because compositors control placement and stacking for standard `xdg-shell` windows (both work under X11). Window activation (such as clicking a notification or switching to another Bloodterm window) uses `xdg-activation-v1` and is subject to compositor focus policy.
