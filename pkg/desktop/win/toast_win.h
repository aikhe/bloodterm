// Windows notifications. Text is UTF-16. `id` replaces the earlier notification with the same id
// and comes back when the user clicks the notification.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

// Returns once the notification is queued. Windows can take a moment to show the first one.
bool desktop_toast_show(const wchar_t *title, const wchar_t *body, const uint8_t *id, size_t id_len);
bool desktop_toast_hide(const uint8_t *id, size_t id_len);
// Takes the id of the oldest clicked notification. Returns false when there is none. Free `*out_id`.
bool desktop_toast_take_click(uint8_t **out_id, size_t *out_len);
