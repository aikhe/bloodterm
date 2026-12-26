# Themes and looks

## Make a theme

A theme is a file with colors in a `themes` folder next to your config: `%APPDATA%\bloodterm\themes\moss.toml`. Its name is the file's name:

```toml
theme = "moss"
```

`bloodterm +list-colors` prints the colors in use, which makes a good start. Bloodterm applies the file each time you save it. Colors you leave out stay Blood's, and `[colors]` in `config.toml` wins over the theme.

```toml
# themes/moss.toml
foreground = "#d5dccb"
background = "#12160f"
cursor = "#a3c76d"
cursor_text = "#12160f"
selection = "#38482a"
link = "#a3c76d"
search = "#4a4420"
search_active = "#d9b451"

bold = "#eef3e6"
split = "#262e1f"
split_active = "#a3c76d"
scrollbar = "#a3c76d"
tab_bar = "#0c0f0a"
tab_text = "#7d8a70"
tab_active_text = "#eef3e6"

palette = [
    "#262e1f", "#d9705f", "#a3c76d", "#d9b451", "#7fa7c4", "#b98fc0", "#78bba6", "#c3cbb7",
    "#5d6952", "#ee8c7b", "#bfe08a", "#f0d07a", "#9fc3dd", "#d2abd8", "#97d6c2", "#eef3e6",
]
```

[config.md](config.md#colors) explains every name.

## Compact

As much text as fits, with small tabs below it.

```toml
font_size = 11
tab_bar_position = "bottom"
tab_bar_height = 24
tab_font_size = 12
tab_title = "{index} {title}"
tab_close_button = false
new_tab_button = false
scrollbar = "never"
```

## Spacious

Room around the text, and splits that stand apart.

```toml
font_size = 13
line_height = 1.2
padding_x = 20
padding_y = 14
padding_balance = true
split_width = 0
split_gap = 16
tab_bar_height = 44
tab_align = "center"
tab_width = 300
cursor_style = "bar"
```

## Only the terminal

No bar and no buttons. `Win` with the arrow keys moves the window, and `toggle_tab_bar` brings the bar back.

```toml
tab_bar = "never"
padding_x = 12
padding_y = 12

[colors]
split_active = "#dc1f3a"

[keys]
"ctrl+alt+b" = "toggle_tab_bar"
```

## Picture behind the text

One picture behind every split, faint enough to read over, in a window that blurs what is behind it.

```toml
background_image = "~/Pictures/wallpaper.jpg"
background_image_opacity = 0.2
background_opacity = 0.9
background_blur = "acrylic"

# Windows 11
window_corners = "small"

[colors]
window_border = "#dc1f3a"
```
