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
| `minimum_contrast` | `1` | 1 to 21. Higher values adjust text that is hard to read on its background. |

## Colors

| Setting | Default | What it does |
| --- | --- | --- |
| `theme` | `"Blood"` | Built-in `"Blood"`, or the name of a `themes/<name>.toml` file next to `config.toml`. `bloodterm +list-themes` lists them. |
| `background_opacity` | `1.0` | 0.1 to 1. Lower values let the desktop show through. |
| `background_blur` | `"none"` | `"none"`, `"blur"`, `"acrylic"` or `"mica"` when `background_opacity` is below 1. On Windows 11 uses DWM backdrops (`"blur"` and `"acrylic"` use Acrylic; `"mica"` uses Mica). On Windows 10 `"blur"` and `"acrylic"` use `SetWindowCompositionAttribute`, and `"mica"` falls back to plain transparency. |
| `background_image` | `""` | Path to a PNG or JPEG image drawn once behind all splits (`~` expands to your home folder). |
| `background_image_opacity` | `1.0` | 0 to 1. Blends the background image over the background color. |
| `background_image_fit` | `"cover"` | How the image fits the window: `"cover"`, `"contain"`, `"stretch"` or `"none"`. |
| `background_image_position` | `"center"` | Anchor for the image: `"center"`, `"top left"`, `"top"`, `"top right"`, `"left"`, `"right"`, `"bottom left"`, `"bottom"`, `"bottom right"`. |
| `background_image_repeat` | `false` | Tiles the image across the window when smaller than it. |
| `unfocused_split_opacity` | `0.6` | 0.1 to 1. Fades the splits you are not in. |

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
- `split`: the line between splits
- `window_border`: window border color (Windows 11 only; ignored elsewhere)
- `palette`: up to 16 colors in the usual terminal order. An empty `""` keeps Blood's color.

## Cursor

| Setting | Default | What it does |
| --- | --- | --- |
| `cursor_style` | `"block"` | `"block"`, `"bar"` or `"underline"`. Apps can still change it while they run. |
| `cursor_blink` | `true` | Whether it blinks. |

## Window

| Setting | Default | What it does |
| --- | --- | --- |
| `title_bar` | `false` | Shows the Windows title bar above the tabs. |
| `window_columns`, `window_rows` | `100`, `30` | Size of a new window. |
| `window_maximized` | `false` | Opens windows maximized. |
| `window_fullscreen` | `false` | Opens windows in fullscreen. |
| `window_position` | `[]` | `[x, y]` screen pixels for the first window. Clamped onto the nearest screen if off-screen. |
| `window_corners` | `"round"` | `"round"`, `"small"` or `"square"` corners (Windows 11 only; ignored elsewhere). |
| `padding_x`, `padding_y` | `0` | Extra space around the text, 0 to 64. |
| `split_width` | `1` | Width of the line between splits, 0 to 16. |
| `prompt_marks` | `false` | Shows a dot beside each prompt: green when the command worked, red when it failed. |

`F11` switches fullscreen. The action `toggle_always_on_top` (in the command palette or `[keys]`) pins the window above others.

Example with a subtle wallpaper, blur and window styling:

```toml
background_opacity = 0.9
background_blur = "acrylic"
background_image = "~/Pictures/wallpaper.jpg"
background_image_opacity = 0.2
background_image_fit = "cover"
background_image_position = "center"
window_corners = "small"
window_position = [120, 80]

[colors]
window_border = "#dc1f3a"
```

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

## Not on Windows yet

`glass`, `option_as_alt`, `bell_haptic` and `quick_terminal_hotkey` only work on macOS. `font_features` has no effect. Ligatures are always on, so pick a font without them, such as `JetBrainsMonoNL Nerd Font`, to turn them off.
