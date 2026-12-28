/* Cross-platform stub for `pkg/ui_desktop` on Linux and Windows. */
#include "desktop_abi.h"

#include <stddef.h>

static void stub_clear_out(uint64_t *out_token, uint64_t *out_len) {
    if (out_token != NULL) *out_token = 0;
    if (out_len != NULL) *out_len = 0;
}

uint64_t blood_ui_desktop_result_copy(uint64_t token, uint8_t *out, uint64_t out_cap) {
    (void)token;
    (void)out;
    (void)out_cap;
    return 0;
}

void blood_ui_desktop_result_free(uint64_t token) {
    (void)token;
}

int32_t blood_ui_desktop_set_dock_badge(uint32_t has_label, const uint8_t *label, uint64_t label_len) {
    (void)has_label;
    (void)label;
    (void)label_len;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_open_url(const uint8_t *url, uint64_t url_len) {
    (void)url;
    (void)url_len;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_reveal_file(const uint8_t *path, uint64_t path_len) {
    (void)path;
    (void)path_len;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_open_file(const uint8_t *path, uint64_t path_len) {
    (void)path;
    (void)path_len;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_notify(
    const uint8_t *title, uint64_t title_len,
    const uint8_t *body, uint64_t body_len,
    uint32_t has_subtitle, const uint8_t *subtitle, uint64_t subtitle_len,
    uint32_t has_identifier, const uint8_t *identifier, uint64_t identifier_len
) {
    (void)title; (void)title_len;
    (void)body; (void)body_len;
    (void)has_subtitle; (void)subtitle; (void)subtitle_len;
    (void)has_identifier; (void)identifier; (void)identifier_len;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_dismiss_notification(const uint8_t *identifier, uint64_t identifier_len) {
    (void)identifier;
    (void)identifier_len;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_poll_notification_click(uint64_t *out_token, uint64_t *out_len) {
    stub_clear_out(out_token, out_len);
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

void blood_ui_desktop_window_position(uint64_t window, int32_t x, int32_t y) {
    (void)window; (void)x; (void)y;
}

void blood_ui_desktop_window_style(uint64_t window, uint32_t corners, uint32_t has_border, uint32_t border_rgb, uint32_t has_caption, uint32_t caption_rgb, uint32_t blur) {
    (void)window; (void)corners; (void)has_border; (void)border_rgb; (void)has_caption; (void)caption_rgb; (void)blur;
}

int32_t blood_ui_desktop_decode_image(
    const uint8_t *path, uint64_t path_len,
    uint32_t max_w, uint32_t max_h, uint32_t cover,
    uint64_t *out_token, uint64_t *out_len,
    uint32_t *out_w, uint32_t *out_h,
    uint32_t *out_src_w, uint32_t *out_src_h
) {
    (void)path; (void)path_len; (void)max_w; (void)max_h; (void)cover;
    stub_clear_out(out_token, out_len);
    if (out_w != NULL) *out_w = 0u;
    if (out_h != NULL) *out_h = 0u;
    if (out_src_w != NULL) *out_src_w = 0u;
    if (out_src_h != NULL) *out_src_h = 0u;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}
