# Settings

Settings live in `%APPDATA%\bloodterm\config.toml`. The file reloads when you save it, and `Ctrl+,` changes the most common ones without editing it. A misspelled name or a bad value shows a message and keeps the default.

`bloodterm +show-config` prints every setting with its current value.

Plain settings go at the top of the file, above tables such as `[colors]`.

## Example

```toml
font_family = "JetBrainsMono Nerd Font"
font_size = 12
padding_x = 8
padding_y = 8
cursor_style = "bar"
right_click = "copy_or_paste"
projects = "~/code"

[colors]
background = "#101010"
foreground = "#b7b7b7"
split = "#191919"

[env]
EDITOR = "nvim"

[keys]
"ctrl+alt+right" = "next_tab"
```

## Text

| Setting | Default | What it does |
| --- | --- | --- |
| `font_family` | `""` | Any installed fixed-width font. Settings > Text lists them. Empty means Cascadia Mono. |
| `font_family_bold`, `font_family_italic`, `font_family_bold_italic` | `""` | A different font for one style. |
| `font_weight` | `"regular"` | `"thin"` to `"black"`, or `100` to `900`. |
| `font_size` | `13` | 6 to 72. |
| `line_height` | `1.0` | 0.8 to 2.5 times the font's own height. |
| `cell_width` | `1.0` | 0.7 to 1.8 times the font's own width. |
| `font_features` | `[]` | OpenType features, such as `["-calt"]` to turn ligatures off. |
| `minimum_contrast` | `1` | 1 to 21. Higher values adjust text that is hard to read on its background. |
| `bold_is_bright` | `false` | Shows bold text in the bright version of its color. |
| `faint_opacity` | `0.62` | 0.1 to 1. How strong faint text is. |

## Colors

| Setting | Default | What it does |
| --- | --- | --- |
| `theme` | `"Blood"` | Built-in `"Blood"`, or the name of a `themes/<name>.toml` file next to `config.toml`. `bloodterm +list-themes` lists them. |
| `background_opacity` | `1.0` | 0.1 to 1. Lower values let the desktop show through. |
| `background_blur` | `"none"` | Blurs what is behind a see-through window: `"blur"`, `"acrylic"` or `"mica"`. Windows 10 has no `"mica"`. |
| `background_image` | `""` | A PNG or JPEG behind all splits. `~` is your home folder, and other paths start at the config folder. |
| `background_image_opacity` | `1.0` | 0 to 1. Lower values keep text readable. |
| `background_image_fit` | `"cover"` | `"cover"`, `"contain"`, `"stretch"` or `"none"` for its own size. |
| `background_image_position` | `"center"` | `"center"`, `"top"`, `"bottom"`, `"left"`, `"right"`, or a corner such as `"top left"`. |
| `background_image_repeat` | `false` | Repeats an image that is smaller than the window. |

Bloodterm includes one built-in theme, Blood (in the colors of [blood-lang.org](https://blood-lang.org)), and loads extra themes from `themes/<name>.toml` beside `config.toml` using the same keys as `[colors]`. The `[colors]` table overrides the active theme:

```toml
[colors]
background = "#101010"
cursor = "#ffffff"
palette = ["", "#ff4258"]
```

A light background also turns the tabs and settings light. `bloodterm +list-colors` prints every color in use as a table you can copy:

- `foreground`, `background`
- `cursor`, `cursor_text`
- `selection`, `selection_text`
- `link`
- `search`, `search_active`
- `bold`: bold text without a color of its own
- `tab_bar`, `tab_text`, `tab_active`, `tab_active_text`: the bar, the text on its tabs, and the background and text of the open tab
- `split`: the line between splits
- `split_active`: the lines around the split you are in
- `unfocused_split`: what the other splits fade toward
- `scrollbar`
- `window_border`: the border of the window. Windows 11 only
- `palette`: up to 16 colors in the usual terminal order. An empty `""` keeps Blood's color.

[themes.md](themes.md) shows how to make a theme, with examples of different looks.

## Cursor

| Setting | Default | What it does |
| --- | --- | --- |
| `cursor_style` | `"block"` | `"block"`, `"bar"` or `"underline"`. Apps can still change it while they run. |
| `cursor_blink` | `true` | Whether it blinks. |
| `cursor_blink_interval` | `530` | Milliseconds it stays on, and then off. 100 to 5000. |
| `cursor_opacity` | `1.0` | 0.1 to 1. |
| `cursor_thickness` | `2` | Thickness of the bar and the underline, 0.5 to 12. |

## Window

| Setting | Default | What it does |
| --- | --- | --- |
| `title_bar` | `false` | Shows the Windows title bar above the tabs. |
| `window_columns`, `window_rows` | `100`, `30` | Size of a new window. |
| `window_maximized` | `false` | Opens windows maximized. |
| `window_fullscreen` | `false` | Opens windows in fullscreen. |
| `window_position` | `[]` | `[x, y]` in screen pixels for the first window. |
| `window_corners` | `"round"` | `"round"`, `"small"` or `"square"`. Windows 11 only. |
| `padding_x`, `padding_y` | `0` | Extra space around the text, 0 to 64. A list sets each side: `padding_x = [left, right]`, `padding_y = [top, bottom]`. |
| `padding_balance` | `false` | Shares the space that is left over around the text evenly between the sides. |
| `scrollbar` | `"auto"` | `"auto"` shows it while you scroll, `"always"` whenever there is history, `"never"` not at all. |
| `prompt_marks` | `false` | Shows a dot beside each prompt: green when the command worked, red when it failed. |

`F11` switches fullscreen, and the action `toggle_always_on_top` keeps a window above the others.

## Tabs

| Setting | Default | What it does |
| --- | --- | --- |
| `tab_bar` | `"auto"` | `"always"` also shows a single tab. `"never"` hides the bar. |
| `tab_bar_position` | `"top"` | `"top"` or `"bottom"`. |
| `tab_bar_height` | `0` | Height of the bar, up to 100. `0` picks the usual height. With the window buttons in it, it is at least 32. |
| `tab_title` | `"{title}"` | Text on a tab, from `{index}`, `{title}` and `{folder}`, such as `"{index}: {folder}"`. |
| `tab_width` | `220` | The widest a tab gets, 60 to 1000. |
| `tab_align` | `"left"` | `"left"` or `"center"`. |
| `tab_font_size` | `13` | 8 to 32. |
| `tab_close_button` | `true` | Shows a close button on the tab under the pointer. |
| `new_tab_button` | `true` | Shows the button that opens a tab. |
| `ui_font_family` | `""` | Font of the tabs, search and settings. Empty means the one Windows uses. |

The bar also holds the window buttons and is what you drag the window by. Without it, use `Win` with the arrow keys, or `Alt+Space`. `title_bar = true` brings back the Windows title bar.

## Splits

| Setting | Default | What it does |
| --- | --- | --- |
| `split_width` | `1` | Width of the line between splits, 0 to 16. |
| `split_gap` | `0` | Empty space around that line, 0 to 64. |
| `unfocused_split_opacity` | `0.6` | 0.1 to 1. Fades the splits you are not in. |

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
| `shell` | `""` | A path or a program on `PATH`, such as `"cmd.exe"` or `"pwsh"`. Empty means Windows PowerShell. |
| `start_folder` | `""` | The folder new shells open in, such as `"~/code"`. |
| `inherit_folder` | `true` | Opens new tabs and splits in the current folder instead of `start_folder`. |
| `exit_behavior` | `"close_on_clean_exit"` | What happens when a shell ends. `"close"` always closes the split, and `"hold"` always keeps it. |
| `scrollback_lines` | `10000` | Lines of history for each new shell. |
| `shell_integration` | `true` | Tracks the current folder and jumps between prompts in PowerShell. |
| `projects` | `""` | A folder with your Git projects, to find them with `Ctrl+Shift+P`. |

The `[env]` table sets environment variables for new shells.

## Safety and sessions

| Setting | Default | What it does |
| --- | --- | --- |
| `persist_sessions` | `true` | Keeps shells running after the window closes. Needs a restart. |
| `confirm_close` | `true` | Asks before closing something that is running. |
| `paste_protection` | `true` | Asks before pasting several lines, which could run right away. |
| `clipboard_write` | `"allow"` | Whether apps can set the clipboard: `"allow"`, `"ask"` or `"deny"`. |
| `bell_visual` | `true` | Flashes the window when an app rings the bell. |
| `notifications` | `true` | Shows notifications from programs, unless you are looking at that split. |

## Keys

Settings > Keys changes shortcuts. The `[keys]` table does the same, and can add shortcuts that type text:

```toml
[keys]
"ctrl+alt+right" = "next_tab"
"ctrl+shift+g" = 'text:git status\r' # \r presses Enter
"ctrl+shift+q" = "unbind"            # switches a default shortcut off
```

`bloodterm +list-keybinds` prints the shortcuts in use, ready to copy into the table. `bloodterm +list-actions` prints every action name.

A few have no shortcut until you give them one:

| Action | What it does |
| --- | --- |
| `next_session`, `previous_session` | Moves to another bmux session, in order of their names. |
| `goto_session:1` to `goto_session:9` | Opens a session by its place in that order. |
| `rename_session`, `rename_tab` | Asks for a new name. |
| `close_session` | Closes the session and everything in it. |
| `toggle_tab_bar`, `toggle_background_opacity` | Switches until the config changes or Bloodterm closes. |

## Not on Windows yet

`glass`, `option_as_alt`, `bell_haptic` and `quick_terminal_hotkey` only work on macOS.
