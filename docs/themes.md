## Background images, blur and window frame

Add a PNG or JPEG wallpaper behind every split without covering text by lowering `background_image_opacity`:

```toml
background_image = "~/Pictures/dark-texture.png"
background_image_opacity = 0.2
background_image_fit = "cover"
background_image_position = "center"
background_image_repeat = false
```

For a translucent frosted window, lower `background_opacity` below `1.0` and set `background_blur` to `"blur"`, `"acrylic"` or `"mica"` (Windows 11 supports Mica and Acrylic; Windows 10 supports `"blur"` and `"acrylic"` and falls back to plain transparency for `"mica"`).

On Windows 11 you can also shape the outer frame with `window_corners = "round" | "small" | "square"` and `[colors] window_border = "#dc1f3a"`; both are ignored silently on Windows 10.
