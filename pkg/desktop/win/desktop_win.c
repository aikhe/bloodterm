// Native Windows desktop integration for `pkg/desktop` (pure C23 Win32/COM):
// - Scheme-validated external URL opening via ShellExecuteW and Explorer reveal
// - Generation-checked, SRWLOCK-guarded 64-slot result token table
// - Notifications (`toast_win.c`), custom title bar, clicks, and progress on the taskbar button
// - Taskbar badges validate inputs and return BLOOD_DESKTOP_ERR_UNSUPPORTED (require a host HWND).
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif

#include <windows.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <limits.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shtypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "../desktop_abi.h"
#include "toast_win.h"

#ifndef MB_ERR_INVALID_CHARS
#define MB_ERR_INVALID_CHARS 0x00000008u
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_TEXT_COLOR
#define DWMWA_TEXT_COLOR 36
#endif
#ifndef DWMWCP_DONOTROUND
#define DWMWCP_DONOTROUND 1
#define DWMWCP_ROUND      2
#define DWMWCP_ROUNDSMALL 3
#endif
#ifndef DWMSBT_TRANSIENTWINDOW
#define DWMSBT_TRANSIENTWINDOW 3
#endif

// ---- Bounded SRWLOCK-guarded result token table ----

#define DESKTOP_SLOT_CAP 64u

typedef struct {
    uint32_t gen;
    bool occupied;
    uint8_t *data;
    size_t len;
} desktop_slot_t;

static SRWLOCK g_slots_lock = SRWLOCK_INIT;
static desktop_slot_t g_slots[DESKTOP_SLOT_CAP];

// Takes ownership of `data` and always frees it on empty input or failure.
static bool desktop_slot_store_owned(
    uint8_t *data,
    size_t len,
    uint64_t max_len,
    uint64_t *out_token,
    uint64_t *out_len
) {
    *out_token = 0u;
    *out_len = 0u;
    if (len == 0u) {
        free(data);
        return true;
    }
    if (data == NULL || (uint64_t)len > max_len) {
        free(data);
        return false;
    }

    bool stored = false;
    uint64_t tok = 0u;
    AcquireSRWLockExclusive(&g_slots_lock);
    for (uint32_t i = 0u; i < DESKTOP_SLOT_CAP; i++) {
        if (!g_slots[i].occupied) {
            if (g_slots[i].gen == 0u) {
                g_slots[i].gen = 1u;
            }
            uint32_t gen = g_slots[i].gen;
            g_slots[i].occupied = true;
            g_slots[i].data = data;
            g_slots[i].len = len;
            tok = ((uint64_t)gen << 32u) | (uint64_t)i;
            stored = true;
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_slots_lock);

    if (!stored) {
        free(data);
        return false;
    }
    *out_token = tok;
    *out_len = (uint64_t)len;
    return true;
}

uint64_t blood_ui_desktop_result_copy(uint64_t token, uint8_t *out, uint64_t out_cap) {
    if (token == 0u || out == NULL || out_cap == 0u) return 0u;
    uint32_t idx = (uint32_t)(token & 0xffffffffu);
    uint32_t gen = (uint32_t)(token >> 32u);
    if (idx >= DESKTOP_SLOT_CAP || gen == 0u) return 0u;

    uint64_t written = 0u;
    AcquireSRWLockShared(&g_slots_lock);
    const desktop_slot_t *slot = &g_slots[idx];
    if (slot->occupied && slot->gen == gen && slot->data != NULL && (uint64_t)slot->len <= out_cap) {
        memcpy(out, slot->data, slot->len);
        written = (uint64_t)slot->len;
    }
    ReleaseSRWLockShared(&g_slots_lock);
    return written;
}

void blood_ui_desktop_result_free(uint64_t token) {
    if (token == 0u) return;
    uint32_t idx = (uint32_t)(token & 0xffffffffu);
    uint32_t gen = (uint32_t)(token >> 32u);
    if (idx >= DESKTOP_SLOT_CAP || gen == 0u) return;

    uint8_t *to_free = NULL;
    AcquireSRWLockExclusive(&g_slots_lock);
    desktop_slot_t *slot = &g_slots[idx];
    if (slot->occupied && slot->gen == gen) {
        to_free = slot->data;
        slot->occupied = false;
        slot->data = NULL;
        slot->len = 0u;
        slot->gen += 1u;
        if (slot->gen == 0u) {
            slot->gen = 1u;
        }
    }
    ReleaseSRWLockExclusive(&g_slots_lock);
    free(to_free);
}

// ---- UTF-8 / UTF-16 & dynamic buffer helpers ----

static bool desktop_validate_utf8_no_nul(const uint8_t *ptr, uint64_t len, uint64_t max_len) {
    if (len == 0u) return true;
    if (ptr == NULL || len > max_len || len > (uint64_t)SIZE_MAX || len > (uint64_t)INT_MAX) {
        return false;
    }
    if (memchr(ptr, 0, (size_t)len) != NULL) return false;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)ptr, (int)len, NULL, 0) > 0;
}

static int32_t desktop_utf8_to_wide_opt(
    const uint8_t *ptr,
    uint64_t len,
    uint64_t max_len,
    wchar_t **out_wide,
    size_t *out_wlen
) {
    *out_wide = NULL;
    if (out_wlen != NULL) *out_wlen = 0u;
    if (len == 0u) return BLOOD_DESKTOP_OK;
    if (ptr == NULL || len > max_len || len > (uint64_t)SIZE_MAX || len > (uint64_t)INT_MAX) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    if (memchr(ptr, 0, (size_t)len) != NULL) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)ptr, (int)len, NULL, 0);
    if (wlen <= 0) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    if ((size_t)wlen >= SIZE_MAX / sizeof(wchar_t)) {
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    wchar_t *buf = (wchar_t *)malloc(((size_t)wlen + 1u) * sizeof(wchar_t));
    if (buf == NULL) {
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    int got = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)ptr, (int)len, buf, wlen);
    if (got != wlen) {
        free(buf);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    buf[wlen] = L'\0';
    *out_wide = buf;
    if (out_wlen != NULL) *out_wlen = (size_t)wlen;
    return BLOOD_DESKTOP_OK;
}

static wchar_t *desktop_resolve_full_path_wide(const wchar_t *wpath, size_t *out_wlen) {
    if (out_wlen != NULL) *out_wlen = 0u;
    if (wpath == NULL || wpath[0] == L'\0') return NULL;
    DWORD need = GetFullPathNameW(wpath, 0u, NULL, NULL);
    if (need == 0u || (size_t)need > SIZE_MAX / sizeof(wchar_t)) return NULL;
    wchar_t *buf = (wchar_t *)malloc((size_t)need * sizeof(wchar_t));
    if (buf == NULL) return NULL;
    DWORD got = GetFullPathNameW(wpath, need, buf, NULL);
    if (got == 0u || got >= need) {
        free(buf);
        return NULL;
    }
    buf[got] = L'\0';
    if (out_wlen != NULL) *out_wlen = (size_t)got;
    return buf;
}

// ---- COM apartment helper ----

typedef struct {
    bool need_uninit;
    bool ok;
} desktop_com_scope_t;

static desktop_com_scope_t desktop_com_enter(void) {
    desktop_com_scope_t scope = { false, false };
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(hr)) {
        scope.need_uninit = true;
        scope.ok = true;
    } else if (hr == RPC_E_CHANGED_MODE) {
        scope.need_uninit = false;
        scope.ok = true;
    }
    return scope;
}

static void desktop_com_leave(desktop_com_scope_t scope) {
    if (scope.need_uninit) {
        CoUninitialize();
    }
}

// ---- URL validation & opening ----

static uint8_t desktop_ascii_lower(uint8_t b) {
    return (b >= (uint8_t)'A' && b <= (uint8_t)'Z') ? (uint8_t)(b + 32u) : b;
}

static int desktop_hex_value(uint8_t b) {
    if (b >= (uint8_t)'0' && b <= (uint8_t)'9') return (int)(b - (uint8_t)'0');
    if (b >= (uint8_t)'a' && b <= (uint8_t)'f') return 10 + (int)(b - (uint8_t)'a');
    if (b >= (uint8_t)'A' && b <= (uint8_t)'F') return 10 + (int)(b - (uint8_t)'A');
    return -1;
}

static bool desktop_has_ascii_iprefix(const uint8_t *ptr, size_t len, const char *prefix, size_t plen) {
    if (len < plen) return false;
    for (size_t i = 0u; i < plen; i++) {
        if (desktop_ascii_lower(ptr[i]) != (uint8_t)prefix[i]) return false;
    }
    return true;
}

static bool desktop_is_rfc3986_userinfo_byte(uint8_t b) {
    if (b < 64u) {
        return (UINT64_C(0x2fff7fd200000000) & (UINT64_C(1) << b)) != 0u;
    }
    if (b < 128u) {
        return (UINT64_C(0x47fffffe87fffffe) & (UINT64_C(1) << (b - 64u))) != 0u;
    }
    return false;
}

static bool desktop_is_forbidden_host_decoded(uint8_t b) {
    return b <= 0x20u || b == 0x7fu ||
           b == (uint8_t)'#' || b == (uint8_t)'/' || b == (uint8_t)':' ||
           b == (uint8_t)'<' || b == (uint8_t)'>' || b == (uint8_t)'?' ||
           b == (uint8_t)'@' || b == (uint8_t)'[' || b == (uint8_t)'\\' ||
           b == (uint8_t)']' || b == (uint8_t)'^' || b == (uint8_t)'|';
}

static bool desktop_scan_pct_byte(const uint8_t *ptr, size_t i, size_t limit, uint8_t *out) {
    if (limit - i < 3u) return false;
    int hi = desktop_hex_value(ptr[i + 1u]);
    int lo = desktop_hex_value(ptr[i + 2u]);
    if (hi < 0 || lo < 0) return false;
    *out = (uint8_t)(((unsigned)hi << 4u) | (unsigned)lo);
    return true;
}

static bool desktop_scan_ipv4_tail(const uint8_t *ptr, size_t from, size_t close) {
    size_t i = from;
    for (int oct = 0; oct < 4; oct++) {
        if (i >= close || ptr[i] < (uint8_t)'0' || ptr[i] > (uint8_t)'9') return false;
        uint8_t b0 = ptr[i++];
        uint32_t v = (uint32_t)(b0 - (uint8_t)'0');
        if (b0 == (uint8_t)'0') {
            if (i < close && ptr[i] >= (uint8_t)'0' && ptr[i] <= (uint8_t)'9') return false;
        } else {
            while (i < close && ptr[i] >= (uint8_t)'0' && ptr[i] <= (uint8_t)'9') {
                v = v * 10u + (uint32_t)(ptr[i++] - (uint8_t)'0');
                if (v > 255u) return false;
            }
        }
        if (oct < 3) {
            if (i >= close || ptr[i] != (uint8_t)'.') return false;
            i++;
        }
    }
    return i == close;
}

static bool desktop_scan_ipv6_host(const uint8_t *ptr, size_t inner_start, size_t close) {
    size_t i = inner_start;
    uint32_t groups = 0u;
    bool seen_dc = false;
    if (i < close && ptr[i] == (uint8_t)':') {
        if (i + 1u >= close || ptr[i + 1u] != (uint8_t)':') return false;
        seen_dc = true;
        i += 2u;
    }
    while (i < close) {
        size_t gstart = i;
        uint32_t hlen = 0u;
        while (i < close && desktop_hex_value(ptr[i]) >= 0) {
            if (hlen == 4u) return false;
            hlen++;
            i++;
        }
        if (i < close && ptr[i] == (uint8_t)'.') {
            if (!desktop_scan_ipv4_tail(ptr, gstart, close)) return false;
            groups += 2u;
            break;
        }
        if (hlen == 0u) return false;
        groups++;
        if (i == close) break;
        if (ptr[i] != (uint8_t)':') return false;
        i++;
        if (i == close) return false;
        if (ptr[i] == (uint8_t)':') {
            if (seen_dc) return false;
            seen_dc = true;
            i++;
            if (i < close && ptr[i] == (uint8_t)':') return false;
        }
    }
    return seen_dc ? (groups <= 7u) : (groups == 8u);
}

static bool desktop_scan_bracket_host(const uint8_t *ptr, size_t host_start, size_t auth_end, size_t *out_end) {
    size_t inner_start = host_start + 1u;
    size_t close = inner_start;
    while (close < auth_end && ptr[close] != (uint8_t)']') {
        close++;
    }
    if (close >= auth_end || close == inner_start) return false;
    uint8_t head = ptr[inner_start];
    if (head == (uint8_t)'v' || head == (uint8_t)'V') {
        size_t i = inner_start + 1u;
        while (i < close && ptr[i] != (uint8_t)'.') {
            if (desktop_hex_value(ptr[i]) < 0) return false;
            i++;
        }
        if (i == inner_start + 1u || i + 1u >= close) return false;
        for (size_t j = i + 1u; j < close; j++) {
            if (!desktop_is_rfc3986_userinfo_byte(ptr[j])) return false;
        }
    } else if (!desktop_scan_ipv6_host(ptr, inner_start, close)) {
        return false;
    }
    *out_end = close + 1u;
    return true;
}

static bool desktop_url_authority_valid(const uint8_t *ptr, size_t auth_start, size_t auth_end) {
    size_t at_sign = auth_end;
    for (size_t i = auth_start; i < auth_end; i++) {
        if (ptr[i] == (uint8_t)'@') {
            if (at_sign < auth_end) return false;
            at_sign = i;
        }
    }
    if (at_sign < auth_end) {
        size_t i = auth_start;
        while (i < at_sign) {
            uint8_t b = ptr[i];
            if (b == (uint8_t)'%') {
                uint8_t dec = 0u;
                if (!desktop_scan_pct_byte(ptr, i, at_sign, &dec)) return false;
                i += 3u;
            } else if (b >= 128u || desktop_is_rfc3986_userinfo_byte(b)) {
                i++;
            } else {
                return false;
            }
        }
    }
    size_t host_start = (at_sign < auth_end) ? (at_sign + 1u) : auth_start;
    if (host_start >= auth_end) return false;
    size_t host_end = host_start;
    if (ptr[host_start] == (uint8_t)'[') {
        if (!desktop_scan_bracket_host(ptr, host_start, auth_end, &host_end)) return false;
    } else {
        size_t i = host_start;
        bool prev_c2 = false;
        while (i < auth_end && ptr[i] != (uint8_t)':') {
            uint8_t b = ptr[i];
            uint8_t dec = b;
            if (b == (uint8_t)'%') {
                if (!desktop_scan_pct_byte(ptr, i, auth_end, &dec)) return false;
                if (desktop_is_forbidden_host_decoded(dec)) return false;
                i += 3u;
            } else if (b >= 128u || desktop_is_rfc3986_userinfo_byte(b)) {
                i++;
            } else {
                return false;
            }
            if (prev_c2 && dec >= 0x80u && dec <= 0x9fu) return false;
            prev_c2 = (dec == 0xc2u);
        }
        host_end = i;
    }
    if (host_end == host_start) return false;
    if (host_end < auth_end) {
        if (ptr[host_end] != (uint8_t)':') return false;
        uint32_t port = 0u;
        for (size_t i = host_end + 1u; i < auth_end; i++) {
            uint8_t b = ptr[i];
            if (b < (uint8_t)'0' || b > (uint8_t)'9') return false;
            if (port > 6553u || (port == 6553u && b > (uint8_t)'5')) return false;
            port = port * 10u + (uint32_t)(b - (uint8_t)'0');
        }
    }
    return true;
}

static bool desktop_url_syntax_valid(const uint8_t *ptr, uint64_t len) {
    if (ptr == NULL || len == 0u || len > BLOOD_DESKTOP_MAX_URL_BYTES || len > (uint64_t)SIZE_MAX) {
        return false;
    }
    size_t n = (size_t)len;
    for (size_t i = 0u; i < n; i++) {
        uint8_t b = ptr[i];
        if (b <= 0x20u || b == 0x7fu || b == (uint8_t)'\\') return false;
        if (b == 0xc2u && i + 1u < n && ptr[i + 1u] >= 0x80u && ptr[i + 1u] <= 0x9fu) return false;
    }
    size_t auth_start = 0u;
    if (desktop_has_ascii_iprefix(ptr, n, "https://", 8u)) {
        auth_start = 8u;
    } else if (desktop_has_ascii_iprefix(ptr, n, "http://", 7u)) {
        auth_start = 7u;
    } else if (desktop_has_ascii_iprefix(ptr, n, "mailto:", 7u)) {
        if (n <= 7u || ptr[7] == (uint8_t)'/') return false;
        size_t path_end = 7u;
        while (path_end < n && ptr[path_end] != (uint8_t)'?' && ptr[path_end] != (uint8_t)'#') {
            path_end++;
        }
        bool has_path = (path_end > 7u);
        bool has_query = false;
        if (path_end < n && ptr[path_end] == (uint8_t)'?') {
            size_t q_start = path_end + 1u;
            size_t q_end = q_start;
            while (q_end < n && ptr[q_end] != (uint8_t)'#') {
                q_end++;
            }
            has_query = (q_end > q_start);
        }
        return has_path || has_query;
    } else {
        return false;
    }
    size_t auth_end = auth_start;
    while (auth_end < n && ptr[auth_end] != (uint8_t)'/' && ptr[auth_end] != (uint8_t)'?' && ptr[auth_end] != (uint8_t)'#') {
        auth_end++;
    }
    return desktop_url_authority_valid(ptr, auth_start, auth_end);
}

int32_t blood_ui_desktop_open_url(const uint8_t *url, uint64_t url_len) {
    if (!desktop_url_syntax_valid(url, url_len)) {
        return BLOOD_DESKTOP_ERR_INVALID_URL;
    }
    wchar_t *wurl = NULL;
    int32_t wrc = desktop_utf8_to_wide_opt(url, url_len, BLOOD_DESKTOP_MAX_URL_BYTES, &wurl, NULL);
    if (wrc == BLOOD_DESKTOP_ERR_INVALID_ARG) return BLOOD_DESKTOP_ERR_INVALID_URL;
    if (wrc != BLOOD_DESKTOP_OK || wurl == NULL) return BLOOD_DESKTOP_ERR_FAILED;

    desktop_com_scope_t com = desktop_com_enter();
    if (!com.ok) {
        free(wurl);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    HINSTANCE res = ShellExecuteW(NULL, L"open", wurl, NULL, NULL, SW_SHOWNORMAL);
    desktop_com_leave(com);
    free(wurl);
    return ((INT_PTR)res > 32) ? BLOOD_DESKTOP_OK : BLOOD_DESKTOP_ERR_FAILED;
}

static bool desktop_win_is_absolute_path(const uint8_t *ptr, uint64_t len) {
    if (ptr == NULL || len < 3u) return false;
    uint8_t b0 = ptr[0];
    bool is_alpha = (b0 >= (uint8_t)'A' && b0 <= (uint8_t)'Z') ||
                    (b0 >= (uint8_t)'a' && b0 <= (uint8_t)'z');
    return is_alpha && ptr[1] == (uint8_t)':' &&
           (ptr[2] == (uint8_t)'\\' || ptr[2] == (uint8_t)'/');
}

static int32_t desktop_win_resolve_abs_path(const uint8_t *path, uint64_t path_len, wchar_t **out_full, size_t *out_len) {
    *out_full = NULL;
    if (out_len) *out_len = 0u;
    if (path_len == 0u || !desktop_win_is_absolute_path(path, path_len)) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    wchar_t *wpath = NULL;
    size_t wlen = 0u;
    int32_t wrc = desktop_utf8_to_wide_opt(path, path_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, &wpath, &wlen);
    if (wrc != BLOOD_DESKTOP_OK) {
        return wrc;
    }
    if (wpath == NULL) {
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    for (size_t i = 0u; i < wlen; i++) {
        if (wpath[i] == L'/') {
            wpath[i] = L'\\';
        }
    }
    size_t full_len = 0u;
    wchar_t *full = desktop_resolve_full_path_wide(wpath, &full_len);
    free(wpath);
    if (full == NULL) {
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    bool full_is_drive = full_len >= 3u &&
                         ((full[0] >= L'A' && full[0] <= L'Z') ||
                          (full[0] >= L'a' && full[0] <= L'z')) &&
                         full[1] == L':' &&
                         full[2] == L'\\';
    if (!full_is_drive) {
        free(full);
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    *out_full = full;
    if (out_len) *out_len = full_len;
    return BLOOD_DESKTOP_OK;
}

int32_t blood_ui_desktop_reveal_file(const uint8_t *path, uint64_t path_len) {
    wchar_t *full = NULL;
    int32_t rc = desktop_win_resolve_abs_path(path, path_len, &full, NULL);
    if (rc != BLOOD_DESKTOP_OK) {
        return rc;
    }
    desktop_com_scope_t com = desktop_com_enter();
    if (!com.ok) {
        free(full);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(full);
    free(full);
    if (pidl == NULL) {
        desktop_com_leave(com);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0u, NULL, 0u);
    ILFree(pidl);
    desktop_com_leave(com);
    return SUCCEEDED(hr) ? BLOOD_DESKTOP_OK : BLOOD_DESKTOP_ERR_FAILED;
}

// Whether an app is set for the file's type. Without one, ShellExecuteEx would ask "How do you want to open this file?".
static bool desktop_win_has_app(const wchar_t *file) {
    DWORD len = 0u;
    HRESULT hr = AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_COMMAND, PathFindExtensionW(file), L"open", NULL, &len);
    return SUCCEEDED(hr) && len > 1u;
}

// Opens a file with the app set for its type, or with Notepad when there is none.
int32_t blood_ui_desktop_open_file(const uint8_t *path, uint64_t path_len) {
    wchar_t *full = NULL;
    size_t full_len = 0u;
    int32_t rc = desktop_win_resolve_abs_path(path, path_len, &full, &full_len);
    if (rc != BLOOD_DESKTOP_OK) return rc;
    DWORD attrs = GetFileAttributesW(full);
    desktop_com_scope_t com = desktop_com_enter();
    // A file name can't hold quotes, so an existing path is safe to quote.
    size_t quoted_len = full_len + 3u;
    wchar_t *quoted = (wchar_t *)malloc(quoted_len * sizeof(wchar_t));
    // The full path, so a notepad.exe in the current folder is never run instead.
    wchar_t notepad[MAX_PATH + 16];
    UINT dir_len = GetSystemDirectoryW(notepad, MAX_PATH);
    bool ok = false;
    if (com.ok && quoted && dir_len > 0u && dir_len < MAX_PATH && attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
        (void)swprintf(quoted, quoted_len, L"\"%ls\"", full);
        wcscpy(notepad + dir_len, L"\\notepad.exe");
        bool has_app = desktop_win_has_app(full);
        SHELLEXECUTEINFOW sei = {
            .cbSize = sizeof(sei),
            .fMask = SEE_MASK_FLAG_NO_UI,
            .lpVerb = L"open",
            .lpFile = has_app ? full : notepad,
            .lpParameters = has_app ? NULL : quoted,
            .nShow = SW_SHOWNORMAL,
        };
        ok = ShellExecuteExW(&sei) != FALSE;
    }
    if (com.ok) desktop_com_leave(com);
    free(quoted);
    free(full);
    return ok ? BLOOD_DESKTOP_OK : BLOOD_DESKTOP_ERR_FAILED;
}

// ---- App icon ----

// The class icon covers later windows. The window's own icon is what tells the taskbar to redraw,
// as it may already have saved a blank one.
static BOOL CALLBACK desktop_set_icon(HWND hwnd, LPARAM icons) {
    const HICON *pair = (const HICON *)icons;
    (void)SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)pair[0]);
    (void)SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)pair[1]);
    (void)SetClassLongPtrW(hwnd, GCLP_HICON, (LONG_PTR)pair[0]);
    (void)SetClassLongPtrW(hwnd, GCLP_HICONSM, (LONG_PTR)pair[1]);
    return TRUE;
}

// Shows the icon stored in the executable (resource 1) on this thread's windows, and on later
// windows of the same class. Does nothing when the executable has no icon.
void blood_ui_desktop_use_app_icon(void) {
    HINSTANCE app = GetModuleHandleW(NULL);
    HICON icons[2] = {
        (HICON)LoadImageW(app, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED),
        (HICON)LoadImageW(app, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED),
    };
    if (icons[0] && icons[1]) (void)EnumThreadWindows(GetCurrentThreadId(), desktop_set_icon, (LPARAM)icons);
}

// ---- Tabs in the title bar ----

#define DESKTOP_FRAME_PROP L"BloodDesktopFrame"
#define DESKTOP_TOP_RESIZE_PT 5
#define DESKTOP_MAX_CLICKS 16

typedef struct {
    uint32_t button;
    LPARAM at;
} desktop_click_t;

typedef struct {
    WNDPROC inner;
    bool title_bar;
    bool see_through;
    bool light;
    bool pointer_left;
    float bar_h, drag_left, drag_right, keep_left, keep_right;
    desktop_click_t clicks[DESKTOP_MAX_CLICKS];
    uint32_t click_count;
    bool style_set;
    uint32_t corners;
    uint32_t has_border;
    uint32_t border_rgb;
    uint32_t has_caption;
    uint32_t caption_rgb;
    uint32_t blur;
    bool has_win11_backdrop;
    bool in_size_move;
    bool swca_set;
    int swca_state;
    uint32_t swca_grad;
} desktop_frame_t;

static UINT desktop_window_dpi(HWND hwnd) {
    UINT dpi = GetDpiForWindow(hwnd);
    return dpi < 48u ? 96u : dpi;
}

// The title bar is only ours to hide while the window has one, which it does not in fullscreen.
static bool desktop_draws_own_bar(HWND hwnd, const desktop_frame_t *f) {
    return !f->title_bar && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION;
}

static LRESULT desktop_bar_hit(HWND hwnd, const desktop_frame_t *f, LPARAM lp) {
    POINT at = { (short)LOWORD(lp), (short)HIWORD(lp) };
    RECT client;
    if (!ScreenToClient(hwnd, &at) || !GetClientRect(hwnd, &client)) return HTCLIENT;
    float scale = (float)desktop_window_dpi(hwnd) / 96.0f;
    LONG grip = (LONG)(DESKTOP_TOP_RESIZE_PT * scale);
    if (!IsZoomed(hwnd) && at.y < grip) {
        if (at.x < grip) return HTTOPLEFT;
        return at.x >= client.right - grip ? HTTOPRIGHT : HTTOP;
    }
    bool drags = (float)at.y < f->bar_h * scale && (float)at.x >= f->drag_left * scale
        && (float)at.x < (float)client.right - f->drag_right * scale
        && !((float)at.x >= f->keep_left * scale && (float)at.x < (float)client.right - f->keep_right * scale);
    return drags ? HTCAPTION : HTCLIENT;
}

// Windows paints a solid strip behind the buttons it draws, so a see-through window has none.
static bool desktop_has_native_buttons(const desktop_frame_t *f) {
    return !f->title_bar && !f->see_through;
}

typedef struct {
    int state;
    int flags;
    uint32_t gradient;
    int anim;
} desktop_accent_t;

typedef struct {
    int attr;
    const void *data;
    size_t size;
} desktop_comp_attr_t;

typedef BOOL (WINAPI *desktop_swca_fn)(HWND, const desktop_comp_attr_t *);

// Applies Windows 10 blur/acrylic via SetWindowCompositionAttribute when DWM system backdrops
// are unavailable. Mica is unsupported on Windows 10 and falls back to plain transparency.
// Acrylic steps down to plain blur while dragging/resizing so Windows 10 stays smooth.
static void desktop_apply_blur(HWND hwnd, desktop_frame_t *f) {
    if (f->has_win11_backdrop) return;
    int state = 0;
    uint32_t grad = 0u;
    if (f->blur == 1u) {
        state = 3; // ACCENT_ENABLE_BLURBEHIND
    } else if (f->blur == 2u) {
        if (f->in_size_move) {
            state = 3;
        } else {
            state = 4; // ACCENT_ENABLE_ACRYLICBLURBEHIND
            grad = 0x01000000u;
        }
    }
    if (!f->swca_set && state == 0) return;
    if (f->swca_set && f->swca_state == state && f->swca_grad == grad) return;
    static desktop_swca_fn swca;
    static bool looked_up;
    if (!looked_up) {
        looked_up = true;
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        if (u32) swca = (desktop_swca_fn)(void *)GetProcAddress(u32, "SetWindowCompositionAttribute");
    }
    if (!swca) return;
    desktop_accent_t accent = { .state = state, .flags = 0, .gradient = grad, .anim = 0 };
    desktop_comp_attr_t attr = { .attr = 19, .data = &accent, .size = sizeof(accent) };
    if (swca(hwnd, &attr)) {
        f->swca_set = true;
        f->swca_state = state;
        f->swca_grad = grad;
    }
}

// Lets Windows draw its buttons behind the app's bar, and configures Windows 11 caption colors and backdrops.
static void desktop_extend_frame(HWND hwnd, desktop_frame_t *f) {
    COLORREF behind = f->title_bar ? DWMWA_COLOR_DEFAULT : f->light ? RGB(255, 255, 255) : RGB(0, 0, 0);
    COLORREF text = DWMWA_COLOR_DEFAULT;
    if (f->title_bar) {
        if (f->has_caption) {
            behind = RGB((f->caption_rgb >> 16u) & 0xFFu, (f->caption_rgb >> 8u) & 0xFFu, f->caption_rgb & 0xFFu);
            text = f->light ? RGB(17, 17, 17) : RGB(242, 242, 242);
        } else if (f->blur != 0u) {
            // The blur would show through the title bar too, so that gets Windows' usual colors.
            behind = f->light ? RGB(243, 243, 243) : RGB(32, 32, 32);
        }
    }
    (void)DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &behind, sizeof(behind));
    (void)DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &text, sizeof(text));
    int backdrop = f->title_bar ? DWMSBT_MAINWINDOW : DWMSBT_NONE;
    if (f->blur == 3u) backdrop = DWMSBT_MAINWINDOW;
    else if (f->blur == 1u || f->blur == 2u) backdrop = DWMSBT_TRANSIENTWINDOW;
    HRESULT sb_hr = DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
    f->has_win11_backdrop = SUCCEEDED(sb_hr);
    // The blur covers the window without this. Extending the frame would draw a second set of buttons.
    MARGINS over = { 0, 0, !desktop_has_native_buttons(f) ? 0 : (int)(f->bar_h * (float)desktop_window_dpi(hwnd) / 96.0f), 0 };
    (void)DwmExtendFrameIntoClientArea(hwnd, &over);
}

// Leaves a sliver of a maximized window's edge free for a taskbar that hides itself, or the taskbar
// can't be brought back.
static void desktop_spare_hidden_taskbar(RECT *area) {
    MONITORINFO mon = { .cbSize = sizeof(mon) };
    if (!GetMonitorInfoW(MonitorFromRect(area, MONITOR_DEFAULTTONEAREST), &mon)) return;
    static const UINT edges[] = { ABE_LEFT, ABE_RIGHT, ABE_BOTTOM };
    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); i++) {
        APPBARDATA bar = { .cbSize = sizeof(bar), .uEdge = edges[i], .rc = mon.rcMonitor };
        if (!SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &bar)) continue;
        if (edges[i] == ABE_LEFT) area->left += 2;
        else if (edges[i] == ABE_RIGHT) area->right -= 2;
        else area->bottom -= 2;
    }
}

// Keeps a right or middle click for the app, then moves the pointer in place to wake it.
static LRESULT desktop_keep_click(HWND hwnd, desktop_frame_t *f, uint32_t button, WPARAM wp, LPARAM lp) {
    if (f->click_count < DESKTOP_MAX_CLICKS) f->clicks[f->click_count++] = (desktop_click_t){ button, lp };
    return CallWindowProcW(f->inner, hwnd, WM_MOUSEMOVE, wp, lp);
}

static LRESULT CALLBACK desktop_frame_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    desktop_frame_t *f = (desktop_frame_t *)GetPropW(hwnd, DESKTOP_FRAME_PROP);
    if (!f) return DefWindowProcW(hwnd, msg, wp, lp);
    WNDPROC inner = f->inner;
    bool own_bar = desktop_draws_own_bar(hwnd, f);
    LRESULT button = 0;
    if (own_bar && !f->see_through && DwmDefWindowProc(hwnd, msg, wp, lp, &button)) return button;
    switch (msg) {
        case WM_NCCALCSIZE: {
            if (!wp || !own_bar) break;
            // Keeps the side and bottom resize borders. Windows only runs its buttons when the content
            // starts at the very top, even while a maximized window hangs over the screen edge.
            RECT *area = &((NCCALCSIZE_PARAMS *)lp)->rgrc[0];
            LONG top = area->top;
            LRESULT res = CallWindowProcW(inner, hwnd, msg, wp, lp);
            if (res != 0) return res;
            area->top = top;
            if (IsZoomed(hwnd)) desktop_spare_hidden_taskbar(area);
            return 0;
        }
        case WM_NCACTIVATE:
            // Keeps the color behind the buttons the same when the window loses focus.
            if (own_bar) return DefWindowProcW(hwnd, msg, TRUE, lp);
            break;
        case WM_DPICHANGED: {
            LRESULT res = CallWindowProcW(inner, hwnd, msg, wp, lp);
            desktop_extend_frame(hwnd, f);
            return res;
        }
        case WM_ENTERSIZEMOVE:
            f->in_size_move = true;
            if (f->blur == 2u && !f->has_win11_backdrop) desktop_apply_blur(hwnd, f);
            break;
        case WM_EXITSIZEMOVE:
            f->in_size_move = false;
            if (f->blur == 2u && !f->has_win11_backdrop) desktop_apply_blur(hwnd, f);
            break;
        case WM_NCHITTEST: {
            LRESULT res = CallWindowProcW(inner, hwnd, msg, wp, lp);
            return res == HTCLIENT && own_bar ? desktop_bar_hit(hwnd, f, lp) : res;
        }
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
            return desktop_keep_click(hwnd, f, BLOOD_DESKTOP_CLICK_RIGHT | BLOOD_DESKTOP_CLICK_DOWN, wp, lp);
        case WM_RBUTTONUP:
            return desktop_keep_click(hwnd, f, BLOOD_DESKTOP_CLICK_RIGHT, wp, lp);
        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK:
            return desktop_keep_click(hwnd, f, BLOOD_DESKTOP_CLICK_MIDDLE | BLOOD_DESKTOP_CLICK_DOWN, wp, lp);
        case WM_MBUTTONUP:
            return desktop_keep_click(hwnd, f, BLOOD_DESKTOP_CLICK_MIDDLE, wp, lp);
        case WM_MOUSEMOVE:
            f->pointer_left = false;
            break;
        case WM_MOUSELEAVE: {
            // Reports the pointer as outside once, so a hovered tab does not stay lit. A drag that leaves
            // the window keeps its own position.
            LRESULT res = CallWindowProcW(inner, hwnd, msg, wp, lp);
            if (!f->pointer_left && own_bar && GetCapture() != hwnd) {
                f->pointer_left = true;
                (void)CallWindowProcW(inner, hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(-1, -1));
            }
            return res;
        }
        case WM_NCDESTROY:
            (void)RemovePropW(hwnd, DESKTOP_FRAME_PROP);
            free(f);
            break;
        default:
            break;
    }
    return CallWindowProcW(inner, hwnd, msg, wp, lp);
}

static BOOL CALLBACK desktop_find_unadopted(HWND hwnd, LPARAM found) {
    // Without this style the app's pixels are opaque and would cover the native buttons.
    bool see_through = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) != 0;
    bool has_bar = (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION;
    if (!see_through || !has_bar || GetPropW(hwnd, DESKTOP_FRAME_PROP)) return TRUE;
    *(HWND *)found = hwnd;
    return FALSE;
}

uint64_t blood_ui_desktop_adopt_window(void) {
    HWND hwnd = NULL;
    (void)EnumThreadWindows(GetCurrentThreadId(), desktop_find_unadopted, (LPARAM)&hwnd);
    if (!hwnd) return 0u;
    desktop_frame_t *f = (desktop_frame_t *)calloc(1u, sizeof(*f));
    if (!f) return 0u;
    f->title_bar = true;
    f->inner = (WNDPROC)GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
    if (!f->inner || !SetPropW(hwnd, DESKTOP_FRAME_PROP, f)) {
        free(f);
        return 0u;
    }
    (void)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)desktop_frame_proc);
    return (uint64_t)(uintptr_t)hwnd;
}

void blood_ui_desktop_window_frame(uint64_t window, uint32_t title_bar, uint32_t see_through, uint32_t light, float bar_h, float drag_left, float drag_right, float keep_left, float keep_right) {
    HWND hwnd = (HWND)(uintptr_t)window;
    desktop_frame_t *f = hwnd ? (desktop_frame_t *)GetPropW(hwnd, DESKTOP_FRAME_PROP) : NULL;
    if (!f) return;
    f->bar_h = bar_h;
    f->drag_left = drag_left;
    f->drag_right = drag_right;
    f->keep_left = keep_left;
    f->keep_right = keep_right;
    bool show = title_bar != 0u, was_shown = f->title_bar;
    f->title_bar = show;
    f->see_through = see_through != 0u;
    bool repaint = f->light != (light != 0u) && !show;
    f->light = light != 0u;
    desktop_extend_frame(hwnd, f);
    if (repaint) {
        // Windows 10 keeps the old color behind its buttons until the window's active state changes.
        (void)DefWindowProcW(hwnd, WM_NCACTIVATE, FALSE, 0);
        (void)DefWindowProcW(hwnd, WM_NCACTIVATE, TRUE, 0);
    }
    if (was_shown == show) return;
    UINT flags = SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED;
    RECT frame = { 0 }, outer = { 0 };
    DWORD style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
    DWORD ex_style = (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (IsZoomed(hwnd) || IsIconic(hwnd) || (style & WS_CAPTION) != WS_CAPTION
        || !AdjustWindowRectExForDpi(&frame, style, FALSE, ex_style, desktop_window_dpi(hwnd)) || !GetWindowRect(hwnd, &outer)) {
        flags |= SWP_NOSIZE;
    }
    LONG bar = show ? -frame.top : frame.top;
    (void)SetWindowPos(hwnd, NULL, 0, 0, outer.right - outer.left, outer.bottom - outer.top + bar, flags);
}

// Applies Windows 11 corner rounding/border/caption colors via DWM and behind-window blur backdrops.
void blood_ui_desktop_window_style(uint64_t window, uint32_t corners, uint32_t has_border, uint32_t border_rgb, uint32_t has_caption, uint32_t caption_rgb, uint32_t blur) {
    HWND hwnd = (HWND)(uintptr_t)window;
    desktop_frame_t *f = hwnd ? (desktop_frame_t *)GetPropW(hwnd, DESKTOP_FRAME_PROP) : NULL;
    if (!hwnd) return;
    if (f && f->style_set && f->corners == corners && f->has_border == has_border && f->border_rgb == border_rgb
        && f->has_caption == has_caption && f->caption_rgb == caption_rgb && f->blur == blur) {
        return;
    }
    if (!f || !f->style_set || f->corners != corners || f->has_border != has_border || f->border_rgb != border_rgb) {
        DWORD pref = corners == 1u ? (DWORD)DWMWCP_ROUNDSMALL
            : corners == 2u ? (DWORD)DWMWCP_DONOTROUND
            : (DWORD)DWMWCP_ROUND;
        (void)DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref));
        COLORREF border = has_border
            ? RGB((border_rgb >> 16u) & 0xFFu, (border_rgb >> 8u) & 0xFFu, border_rgb & 0xFFu)
            : DWMWA_COLOR_DEFAULT;
        (void)DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
    }
    if (f) {
        bool blur_changed = !f->style_set || f->blur != blur;
        bool caption_changed = !f->style_set || f->has_caption != has_caption || f->caption_rgb != caption_rgb;
        f->style_set = true;
        f->corners = corners;
        f->has_border = has_border;
        f->border_rgb = border_rgb;
        f->has_caption = has_caption;
        f->caption_rgb = caption_rgb;
        f->blur = blur;
        if (blur_changed || caption_changed) {
            desktop_extend_frame(hwnd, f);
            if (blur_changed) desktop_apply_blur(hwnd, f);
        }
    }
}

void blood_ui_desktop_window_minimize(uint64_t window) {
    (void)PostMessageW((HWND)(uintptr_t)window, WM_SYSCOMMAND, SC_MINIMIZE, 0);
}

void blood_ui_desktop_window_maximize(uint64_t window) {
    HWND hwnd = (HWND)(uintptr_t)window;
    (void)PostMessageW(hwnd, WM_SYSCOMMAND, IsZoomed(hwnd) ? SC_RESTORE : SC_MAXIMIZE, 0);
}

// Places the window at (x, y), clamping into the nearest monitor's work area when the requested
// position would put the window off every screen or its top bar above the work area.
void blood_ui_desktop_window_position(uint64_t window, int32_t x, int32_t y) {
    HWND hwnd = (HWND)(uintptr_t)window;
    RECT outer;
    if (!hwnd || !GetWindowRect(hwnd, &outer)) return;
    LONG w = outer.right - outer.left;
    LONG h = outer.bottom - outer.top;
    if (w <= 0 || h <= 0) return;
    RECT want = { (LONG)x, (LONG)y, (LONG)x + w, (LONG)y + h };
    HMONITOR on = MonitorFromRect(&want, MONITOR_DEFAULTTONULL);
    bool visible = false;
    if (on) {
        MONITORINFO mi = { .cbSize = sizeof(mi) };
        if (GetMonitorInfoW(on, &mi)) {
            RECT inter;
            if (IntersectRect(&inter, &want, &mi.rcWork)
                && (inter.right - inter.left) >= 48
                && (inter.bottom - inter.top) >= 32
                && want.top >= mi.rcWork.top) {
                visible = true;
            }
        }
    }
    if (!visible) {
        HMONITOR near_mon = MonitorFromRect(&want, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = { .cbSize = sizeof(mi) };
        if (near_mon && GetMonitorInfoW(near_mon, &mi)) {
            LONG max_x = mi.rcWork.right - w;
            LONG max_y = mi.rcWork.bottom - h;
            if (max_x < mi.rcWork.left) max_x = mi.rcWork.left;
            if (max_y < mi.rcWork.top) max_y = mi.rcWork.top;
            if ((LONG)x < mi.rcWork.left) x = (int32_t)mi.rcWork.left;
            else if ((LONG)x > max_x) x = (int32_t)max_x;
            if ((LONG)y < mi.rcWork.top) y = (int32_t)mi.rcWork.top;
            else if ((LONG)y > max_y) y = (int32_t)max_y;
        }
    }
    (void)SetWindowPos(hwnd, NULL, (int)x, (int)y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void blood_ui_desktop_window_activate(uint64_t window) {
    HWND hwnd = (HWND)(uintptr_t)window;
    if (IsIconic(hwnd)) (void)ShowWindow(hwnd, SW_RESTORE);
    // Windows refuses when it thinks the user is busy elsewhere, so the taskbar button blinks instead.
    if (!SetForegroundWindow(hwnd)) (void)FlashWindow(hwnd, TRUE);
}

void blood_ui_desktop_window_progress(uint64_t window, uint32_t state, uint32_t percent) {
    static ITaskbarList3 *taskbar;
    static const TBPFLAG flags[] = { TBPF_NOPROGRESS, TBPF_NORMAL, TBPF_INDETERMINATE, TBPF_PAUSED, TBPF_ERROR };
    HWND hwnd = (HWND)(uintptr_t)window;
    if (state >= ARRAYSIZE(flags)) return;
    if (!taskbar && FAILED(CoCreateInstance(&CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskbarList3, (void **)&taskbar))) return;
    if (flags[state] != TBPF_NOPROGRESS && flags[state] != TBPF_INDETERMINATE) (void)ITaskbarList3_SetProgressValue(taskbar, hwnd, percent, 100u);
    (void)ITaskbarList3_SetProgressState(taskbar, hwnd, flags[state]);
}

uint32_t blood_ui_desktop_window_click(uint64_t window, float *out_x, float *out_y) {
    HWND hwnd = (HWND)(uintptr_t)window;
    desktop_frame_t *f = hwnd ? (desktop_frame_t *)GetPropW(hwnd, DESKTOP_FRAME_PROP) : NULL;
    if (!f || !out_x || !out_y || f->click_count == 0u) return 0u;
    desktop_click_t click = f->clicks[0];
    f->click_count -= 1u;
    memmove(f->clicks, f->clicks + 1, f->click_count * sizeof(f->clicks[0]));
    float scale = (float)desktop_window_dpi(hwnd) / 96.0f;
    *out_x = (float)(short)LOWORD(click.at) / scale;
    *out_y = (float)(short)HIWORD(click.at) / scale;
    return click.button;
}

float blood_ui_desktop_window_overhang(uint64_t window) {
    HWND hwnd = (HWND)(uintptr_t)window;
    const desktop_frame_t *f = hwnd ? (const desktop_frame_t *)GetPropW(hwnd, DESKTOP_FRAME_PROP) : NULL;
    RECT outer;
    MONITORINFO mon = { .cbSize = sizeof(mon) };
    if (!f || !desktop_draws_own_bar(hwnd, f) || !IsZoomed(hwnd) || !GetWindowRect(hwnd, &outer)
        || !GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mon) || outer.top >= mon.rcMonitor.top) return 0.0f;
    return (float)(mon.rcMonitor.top - outer.top) * 96.0f / (float)desktop_window_dpi(hwnd);
}

// ---- Unsupported desktop integrations ----

int32_t blood_ui_desktop_set_dock_badge(uint32_t has_label, const uint8_t *label, uint64_t label_len) {
    if (has_label == 0u && label_len != 0u) return BLOOD_DESKTOP_ERR_INVALID_ARG;
    if (has_label != 0u && !desktop_validate_utf8_no_nul(label, label_len, BLOOD_DESKTOP_MAX_INPUT_BYTES)) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    // Taskbar overlay badges (ITaskbarList3::SetOverlayIcon) require a host HWND / TrayHost.
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_notify(
    const uint8_t *title, uint64_t title_len,
    const uint8_t *body, uint64_t body_len,
    uint32_t has_subtitle, const uint8_t *subtitle, uint64_t subtitle_len,
    uint32_t has_identifier, const uint8_t *identifier, uint64_t identifier_len
) {
    if (has_subtitle == 0u && subtitle_len != 0u) return BLOOD_DESKTOP_ERR_INVALID_ARG;
    if (has_identifier == 0u && identifier_len != 0u) return BLOOD_DESKTOP_ERR_INVALID_ARG;
    if (has_identifier != 0u && identifier_len == 0u) return BLOOD_DESKTOP_ERR_INVALID_ARG;
    if (!desktop_validate_utf8_no_nul(title, title_len, BLOOD_DESKTOP_MAX_INPUT_BYTES) ||
        !desktop_validate_utf8_no_nul(body, body_len, BLOOD_DESKTOP_MAX_INPUT_BYTES)) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    if (has_subtitle != 0u && !desktop_validate_utf8_no_nul(subtitle, subtitle_len, BLOOD_DESKTOP_MAX_INPUT_BYTES)) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    if (has_identifier != 0u && !desktop_validate_utf8_no_nul(identifier, identifier_len, BLOOD_DESKTOP_MAX_INPUT_BYTES)) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    wchar_t *wide_title = NULL;
    wchar_t *wide_body = NULL;
    int32_t rc = desktop_utf8_to_wide_opt(title, title_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, &wide_title, NULL);
    if (rc == BLOOD_DESKTOP_OK) rc = desktop_utf8_to_wide_opt(body, body_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, &wide_body, NULL);
    if (rc == BLOOD_DESKTOP_OK && !desktop_toast_show(wide_title ? wide_title : L"", wide_body ? wide_body : L"", identifier, (size_t)identifier_len)) {
        rc = BLOOD_DESKTOP_ERR_FAILED;
    }
    free(wide_title);
    free(wide_body);
    return rc;
}

int32_t blood_ui_desktop_dismiss_notification(const uint8_t *identifier, uint64_t identifier_len) {
    if (identifier_len == 0u || !desktop_validate_utf8_no_nul(identifier, identifier_len, BLOOD_DESKTOP_MAX_INPUT_BYTES)) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    return desktop_toast_hide(identifier, (size_t)identifier_len) ? BLOOD_DESKTOP_OK : BLOOD_DESKTOP_ERR_FAILED;
}

int32_t blood_ui_desktop_poll_notification_click(uint64_t *out_token, uint64_t *out_len) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    uint8_t *id = NULL;
    size_t len = 0u;
    if (!desktop_toast_take_click(&id, &len)) return BLOOD_DESKTOP_OK;
    return desktop_slot_store_owned(id, len, BLOOD_DESKTOP_MAX_INPUT_BYTES, out_token, out_len) ? BLOOD_DESKTOP_OK : BLOOD_DESKTOP_ERR_FAILED;
}

// ---- Background image decoding (WIC PNG / JPEG) ----

#define DESKTOP_MAX_IMAGE_DIM   4096u
#define DESKTOP_MAX_SRC_DIM     32768u
#define DESKTOP_MAX_IMAGE_BYTES (64uLL * 1024uLL * 1024uLL)

static void desktop_compute_decode_size(
    uint32_t src_w, uint32_t src_h,
    uint32_t max_w, uint32_t max_h, uint32_t cover,
    uint32_t *out_w, uint32_t *out_h
) {
    uint32_t cap_w = (max_w == 0u || max_w > DESKTOP_MAX_IMAGE_DIM) ? DESKTOP_MAX_IMAGE_DIM : max_w;
    uint32_t cap_h = (max_h == 0u || max_h > DESKTOP_MAX_IMAGE_DIM) ? DESKTOP_MAX_IMAGE_DIM : max_h;
    double sx = (double)cap_w / (double)src_w;
    double sy = (double)cap_h / (double)src_h;
    double s = cover ? (sx > sy ? sx : sy) : (sx < sy ? sx : sy);
    if (s > 1.0) s = 1.0;
    uint32_t dst_w = (uint32_t)((double)src_w * s + 0.5);
    uint32_t dst_h = (uint32_t)((double)src_h * s + 0.5);
    if (dst_w < 1u) dst_w = 1u;
    if (dst_h < 1u) dst_h = 1u;
    if (dst_w > DESKTOP_MAX_IMAGE_DIM || dst_h > DESKTOP_MAX_IMAGE_DIM) {
        double c = (double)DESKTOP_MAX_IMAGE_DIM / (double)(dst_w > dst_h ? dst_w : dst_h);
        dst_w = (uint32_t)((double)dst_w * c + 0.5);
        dst_h = (uint32_t)((double)dst_h * c + 0.5);
        if (dst_w < 1u) dst_w = 1u;
        if (dst_h < 1u) dst_h = 1u;
    }
    *out_w = dst_w;
    *out_h = dst_h;
}

int32_t blood_ui_desktop_decode_image(
    const uint8_t *path, uint64_t path_len,
    uint32_t max_w, uint32_t max_h, uint32_t cover,
    uint64_t *out_token, uint64_t *out_len,
    uint32_t *out_w, uint32_t *out_h,
    uint32_t *out_src_w, uint32_t *out_src_h
) {
    if (out_token) *out_token = 0u;
    if (out_len) *out_len = 0u;
    if (out_w) *out_w = 0u;
    if (out_h) *out_h = 0u;
    if (out_src_w) *out_src_w = 0u;
    if (out_src_h) *out_src_h = 0u;
    if (!path || path_len == 0u || !out_token || !out_len || !out_w || !out_h || !out_src_w || !out_src_h) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    wchar_t *wpath = NULL;
    int32_t wrc = desktop_utf8_to_wide_opt(path, path_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, &wpath, NULL);
    if (wrc != BLOOD_DESKTOP_OK || !wpath) return wrc != BLOOD_DESKTOP_OK ? wrc : BLOOD_DESKTOP_ERR_INVALID_ARG;

    desktop_com_scope_t com = desktop_com_enter();
    if (!com.ok) {
        free(wpath);
        return BLOOD_DESKTOP_ERR_FAILED;
    }

    int32_t rc = BLOOD_DESKTOP_ERR_FAILED;
    IWICImagingFactory *factory = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapScaler *scaler = NULL;
    IWICFormatConverter *conv = NULL;
    uint8_t *rgba = NULL;

    HRESULT hr = CoCreateInstance(
        &CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&factory
    );
    if (FAILED(hr) || !factory) goto done;

    hr = IWICImagingFactory_CreateDecoderFromFilename(
        factory, wpath, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder
    );
    if (FAILED(hr) || !decoder) goto done;

    GUID container = { 0 };
    hr = IWICBitmapDecoder_GetContainerFormat(decoder, &container);
    if (FAILED(hr) || (!IsEqualGUID(&container, &GUID_ContainerFormatPng) && !IsEqualGUID(&container, &GUID_ContainerFormatJpeg))) {
        goto done;
    }

    hr = IWICBitmapDecoder_GetFrame(decoder, 0u, &frame);
    if (FAILED(hr) || !frame) goto done;

    UINT src_w = 0u, src_h = 0u;
    hr = IWICBitmapFrameDecode_GetSize(frame, &src_w, &src_h);
    if (FAILED(hr) || src_w == 0u || src_h == 0u || src_w > DESKTOP_MAX_SRC_DIM || src_h > DESKTOP_MAX_SRC_DIM) {
        goto done;
    }

    uint32_t dst_w = 0u, dst_h = 0u;
    desktop_compute_decode_size((uint32_t)src_w, (uint32_t)src_h, max_w, max_h, cover, &dst_w, &dst_h);

    IWICBitmapSource *source = (IWICBitmapSource *)frame;
    if (dst_w != src_w || dst_h != src_h) {
        hr = IWICImagingFactory_CreateBitmapScaler(factory, &scaler);
        if (FAILED(hr) || !scaler) goto done;
        hr = IWICBitmapScaler_Initialize(scaler, source, dst_w, dst_h, WICBitmapInterpolationModeFant);
        if (FAILED(hr)) goto done;
        source = (IWICBitmapSource *)scaler;
    }

    hr = IWICImagingFactory_CreateFormatConverter(factory, &conv);
    if (FAILED(hr) || !conv) goto done;
    hr = IWICFormatConverter_Initialize(
        conv, source, &GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom
    );
    if (FAILED(hr)) goto done;

    uint64_t bytes = (uint64_t)dst_w * (uint64_t)dst_h * 4uLL;
    if (bytes == 0u || bytes > DESKTOP_MAX_IMAGE_BYTES || bytes > (uint64_t)UINT_MAX) goto done;
    rgba = (uint8_t *)malloc((size_t)bytes);
    if (!rgba) goto done;

    hr = IWICFormatConverter_CopyPixels(conv, NULL, dst_w * 4u, (UINT)bytes, rgba);
    if (FAILED(hr)) goto done;

    uint64_t tok = 0u, stored_len = 0u;
    bool ok = desktop_slot_store_owned(rgba, (size_t)bytes, DESKTOP_MAX_IMAGE_BYTES, &tok, &stored_len);
    rgba = NULL;
    if (!ok) goto done;

    *out_token = tok;
    *out_len = stored_len;
    *out_w = dst_w;
    *out_h = dst_h;
    *out_src_w = (uint32_t)src_w;
    *out_src_h = (uint32_t)src_h;
    rc = BLOOD_DESKTOP_OK;

done:
    free(rgba);
    if (conv) IWICFormatConverter_Release(conv);
    if (scaler) IWICBitmapScaler_Release(scaler);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (factory) IWICImagingFactory_Release(factory);
    desktop_com_leave(com);
    free(wpath);
    return rc;
}
