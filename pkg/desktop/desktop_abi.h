/* Shared C ABI for `pkg/ui_desktop` (`namespace ui.desktop`).
 *
 * Implemented on macOS in `mac/desktop_mac.m` and stubbed (returning
 * `BLOOD_DESKTOP_ERR_UNSUPPORTED`) on Linux and Windows in `desktop_stub.c`.
 * Blood validates inputs (including strict URL scheme filtering and embedded
 * NUL checks) before crossing FFI; the macOS implementation repeats length,
 * overflow, NUL, and scheme checks as defense-in-depth.
 */
#ifndef BLOOD_UI_DESKTOP_ABI_H
#define BLOOD_UI_DESKTOP_ABI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Status codes returned by `blood_ui_desktop_*` operations. */
#define BLOOD_DESKTOP_OK              0
#define BLOOD_DESKTOP_ERR_UNSUPPORTED (-1)
#define BLOOD_DESKTOP_ERR_INVALID_URL (-2)
#define BLOOD_DESKTOP_ERR_INVALID_ARG (-3)
#define BLOOD_DESKTOP_ERR_FAILED      (-4)
#define BLOOD_DESKTOP_ERR_NO_APP      (-5)
#define BLOOD_DESKTOP_ERR_NO_BUNDLE   (-6)

/* Defensive byte and queue caps across the FFI boundary. */
#define BLOOD_DESKTOP_MAX_INPUT_BYTES          ((uint64_t)1048576u)
#define BLOOD_DESKTOP_MAX_URL_BYTES            ((uint64_t)65536u)
#define BLOOD_DESKTOP_NOTIF_CLICK_CAP          64u

/* Copies the full result buffer for `token` into `out[0..out_cap]`.
 * Returns the byte count written on success, or `0` on invalid token or short buffer.
 */
uint64_t blood_ui_desktop_result_copy(uint64_t token, uint8_t *out, uint64_t out_cap);

/* Releases a result buffer returned by any token-producing `blood_ui_desktop_*` call. No-op for `0`. */
void blood_ui_desktop_result_free(uint64_t token);

/* Sets (`has_label != 0`) or clears (`has_label == 0` or `label_len == 0`) the dock badge.
 * Off-main-thread calls validate/copy synchronously and return immediately upon queueing on the main queue.
 */
void blood_ui_desktop_use_app_icon(void);

/* Windows only. Lets the app draw in the title bar, beside the window buttons, which stay native. `adopt_window` takes over the newest window
 * of the calling thread that has a title bar and returns its handle, or 0.
 *
 * `window_frame` shows or hides the title bar of an adopted window, keeping the content size. While it
 * is hidden, the top `bar_h` points between `drag_left` (from the left edge) and `drag_right` (from the
 * right edge) move the window, except between `keep_left` and `keep_right`, measured the same way. Windows draws its buttons in the top right corner, over black in dark
 * mode and white with `light`, so the app must leave that corner transparent. With `see_through` it
 * draws none, because it always paints a solid strip behind them, and the app draws its own.
 */
uint64_t blood_ui_desktop_adopt_window(void);
void blood_ui_desktop_window_frame(uint64_t window, uint32_t title_bar, uint32_t see_through, uint32_t light, float bar_h, float drag_left, float drag_right, float keep_left, float keep_right);
/* Windows 11 DWM corners/border/caption (`corners`: 0 round, 1 small, 2 square; `border_rgb`/`caption_rgb`: 0xRRGGBB)
 * and behind-window blur (`blur`: 0 none, 1 blur, 2 acrylic, 3 mica). Unsupported attributes are ignored. */
void blood_ui_desktop_window_style(uint64_t window, uint32_t corners, uint32_t has_border, uint32_t border_rgb, uint32_t has_caption, uint32_t caption_rgb, uint32_t blur);
void blood_ui_desktop_window_minimize(uint64_t window);
/* Maximizes the window, or restores it when it already is. */
void blood_ui_desktop_window_maximize(uint64_t window);
/* Moves the window to `(x, y)` in screen pixels, clamping onto the nearest monitor if off-screen. */
void blood_ui_desktop_window_position(uint64_t window, int32_t x, int32_t y);
/* Brings a window to the front, or blinks its taskbar button when Windows does not allow that. */
void blood_ui_desktop_window_activate(uint64_t window);
/* Shows progress on the taskbar button. `state`: 0 none, 1 normal, 2 busy, 3 paused, 4 error. */
void blood_ui_desktop_window_progress(uint64_t window, uint32_t state, uint32_t percent);
#define BLOOD_DESKTOP_CLICK_RIGHT 1u
#define BLOOD_DESKTOP_CLICK_MIDDLE 2u
#define BLOOD_DESKTOP_CLICK_DOWN 4u
/* Takes the oldest right or middle click of an adopted window and its position in points, or returns 0.
 * The pointer moves in place for each one. */
uint32_t blood_ui_desktop_window_click(uint64_t window, float *out_x, float *out_y);
/* The points of an adopted window hidden above the screen while it is maximized without its title bar,
 * otherwise 0. The app must start its content below them. */
float blood_ui_desktop_window_overhang(uint64_t window);

/* Writes the installed fixed-width font families to `out`, separated by NUL. Returns the length. Windows only. */
uint64_t blood_ui_desktop_font_families(uint8_t *out, uint64_t cap);
/* Writes what to load for the font closest to `weight` (100 to 900): the path of its file or, on Linux for
 * a face that a path alone cannot name (an instance of a variable font, or a later face of a collection),
 * its PostScript name. Returns 0 when the family is not installed, has no real italic, or (on Windows)
 * shares its file with other fonts. Windows and Linux only. */
uint64_t blood_ui_desktop_font_file(
    const uint8_t *family, uint64_t family_len, uint32_t weight, uint32_t italic, uint8_t *out, uint64_t cap
);

/* Decodes a PNG or JPEG image to straight-alpha RGBA8 bytes, scaled down while decoding to at most
 * `max_w` x `max_h` (or covering it when `cover != 0`, capped at 4096). Returns `BLOOD_DESKTOP_OK`
 * with a token for `blood_ui_desktop_result_copy`/`free`, byte length, decoded and source sizes. Windows only. */
int32_t blood_ui_desktop_decode_image(
    const uint8_t *path, uint64_t path_len,
    uint32_t max_w, uint32_t max_h, uint32_t cover,
    uint64_t *out_token, uint64_t *out_len,
    uint32_t *out_w, uint32_t *out_h,
    uint32_t *out_src_w, uint32_t *out_src_h
);

int32_t blood_ui_desktop_set_dock_badge(uint32_t has_label, const uint8_t *label, uint64_t label_len);

/* Opens a validated `https://`, `http://`, or `mailto:` URL in the OS handler without a shell.
 * Off-main-thread calls validate/copy synchronously and return immediately upon queueing on the main queue.
 */
int32_t blood_ui_desktop_open_url(const uint8_t *url, uint64_t url_len);

/* Reveals an existing absolute file or directory path in the system file manager without
 * executing it. `path` must be non-empty valid UTF-8 with no embedded NUL (at most
 * `BLOOD_DESKTOP_MAX_INPUT_BYTES`). macOS requires a leading `/` and returns
 * `BLOOD_DESKTOP_ERR_NO_APP` when `NSApp` is nil (before queueing off-main-thread work);
 * Windows requires a drive-letter (`C:\` or `C:/`) prefix (UNC and device prefixes `\\...` are rejected).
 * Off-main-thread calls on macOS validate/copy synchronously and return immediately upon
 * queueing on the main queue.
 */
int32_t blood_ui_desktop_reveal_file(const uint8_t *path, uint64_t path_len);

/* Opens an existing absolute file path in its default application without passing it through a
 * shell command line. On Windows, falls back to Notepad when no application is associated.
 */
int32_t blood_ui_desktop_open_file(const uint8_t *path, uint64_t path_len);

/* Posts a local user notification. Requires a bundled macOS `.app` with a bundle identifier.
 * When `has_identifier != 0`, `identifier` must be non-empty valid UTF-8 with no embedded NUL
 * (at most `BLOOD_DESKTOP_MAX_INPUT_BYTES`) and is used as the request identifier returned by
 * `blood_ui_desktop_poll_notification_click` when clicked; otherwise a UUID is generated.
 * On macOS, takes exclusive ownership of `UNUserNotificationCenter.delegate` (replacing any
 * prior delegate) when the center is non-nil. Authorization checks, permission prompts, and
 * delivery run asynchronously without blocking the caller: `BLOOD_DESKTOP_OK` indicates the
 * request passed validation and bundle checks and was queued (not that permission was granted
 * or the notification was displayed). When permission is denied, queued notifications are
 * dropped without re-prompting, and subsequent calls recheck notification settings so delivery
 * resumes once permission is restored (or re-prompts if reset to not determined). Off-main-thread
 * calls validate/copy synchronously and return immediately upon queueing on the main queue.
 */
int32_t blood_ui_desktop_notify(
    const uint8_t *title, uint64_t title_len,
    const uint8_t *body, uint64_t body_len,
    uint32_t has_subtitle, const uint8_t *subtitle, uint64_t subtitle_len,
    uint32_t has_identifier, const uint8_t *identifier, uint64_t identifier_len
);

/* Dismisses any pending or delivered local notification matching `identifier`.
 * `identifier` must be non-empty valid UTF-8 with no embedded NUL (at most
 * `BLOOD_DESKTOP_MAX_INPUT_BYTES`). On macOS, requires a bundled `.app` with a bundle
 * identifier (returning `BLOOD_DESKTOP_ERR_NO_BUNDLE` otherwise), removes matching entries
 * from the in-flight pending queue, and removes matching pending and delivered requests from
 * `UNUserNotificationCenter`. Off-main-thread calls validate/copy synchronously and return
 * immediately upon queueing on the main queue.
 */
int32_t blood_ui_desktop_dismiss_notification(const uint8_t *identifier, uint64_t identifier_len);

/* Pops the oldest clicked notification identifier from the bounded FIFO queue
 * (`BLOOD_DESKTOP_NOTIF_CLICK_CAP`, dropping oldest on overflow). `out_token` and
 * `out_len` must be non-NULL and distinct. Returns `BLOOD_DESKTOP_OK` with
 * `*out_token == 0` and `*out_len == 0` when no click is queued.
 * On macOS, requires a bundled `.app` and installs the delegate exclusively if not yet attached;
 * call before app launch finishes to capture cold-start notification clicks.
 *
 * Threading (macOS): call on the main thread during startup or while the main queue is being
 * drained; never call from a worker thread joined synchronously on an unpumped main thread.
 * Before the delegate is installed, off-main-thread calls return `BLOOD_DESKTOP_ERR_NO_APP`
 * if `NSApp` is nil, otherwise queue a single shared install on the main queue and wait up to
 * a bounded timeout, returning `BLOOD_DESKTOP_ERR_FAILED` if the main queue does not service
 * installation in time. Once installed, off-main-thread calls read the queue without waiting
 * on the main queue.
 */
int32_t blood_ui_desktop_poll_notification_click(
    uint64_t *out_token,
    uint64_t *out_len
);

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_UI_DESKTOP_ABI_H */
