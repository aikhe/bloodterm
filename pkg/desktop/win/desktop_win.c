// Native Windows desktop integration for `pkg/ui_desktop` (pure C23 Win32/COM):
// - Modal IFileOpenDialog / IFileSaveDialog (with COBJMACROS)
// - Scheme-validated external URL opening via ShellExecuteW
// - Clipboard CF_HDROP (DROPFILES) and PNG read/write
// - Generation-checked, SRWLOCK-guarded 64-slot result token table
// - Notifications (`toast_win.c`) and progress on the taskbar button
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
#include <limits.h>
#include <objbase.h>
#include <shellapi.h>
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
#ifndef WC_ERR_INVALID_CHARS
#define WC_ERR_INVALID_CHARS 0x00000080u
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

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} desktop_buf_t;

static bool desktop_buf_append_path_wide(desktop_buf_t *b, const wchar_t *wpath, size_t wlen) {
    if (wpath == NULL || wlen == 0u || wlen > (size_t)INT_MAX) return false;
    if (wmemchr(wpath, L'\0', wlen) != NULL) return false;
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wpath, (int)wlen, NULL, 0, NULL, NULL);
    if (n <= 0 || (uint64_t)n > BLOOD_DESKTOP_MAX_INPUT_BYTES) return false;

    size_t ulen = (size_t)n;
    size_t sep = (b->len > 0u) ? 1u : 0u;
    if ((uint64_t)ulen > BLOOD_DESKTOP_MAX_RESULT_BYTES ||
        (uint64_t)sep > BLOOD_DESKTOP_MAX_RESULT_BYTES - (uint64_t)ulen ||
        (uint64_t)b->len > BLOOD_DESKTOP_MAX_RESULT_BYTES - (uint64_t)ulen - (uint64_t)sep) {
        return false;
    }
    size_t need = b->len + sep + ulen;
    if (need > b->cap) {
        size_t new_cap = (b->cap == 0u) ? 256u : b->cap;
        while (new_cap < need) {
            if (new_cap >= (size_t)BLOOD_DESKTOP_MAX_RESULT_BYTES / 2u) {
                new_cap = (size_t)BLOOD_DESKTOP_MAX_RESULT_BYTES;
                break;
            }
            new_cap *= 2u;
        }
        uint8_t *next = (uint8_t *)realloc(b->data, new_cap);
        if (next == NULL) return false;
        b->data = next;
        b->cap = new_cap;
    }
    uint8_t *dst = b->data + b->len + sep;
    int got = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wpath, (int)wlen, (char *)dst, n, NULL, NULL);
    if (got != n || memchr(dst, 0, ulen) != NULL) return false;
    if (sep > 0u) {
        b->data[b->len] = 0u;
    }
    b->len = need;
    return true;
}

typedef struct {
    wchar_t *data;
    size_t len;
    size_t cap;
} desktop_wbuf_t;

static bool desktop_wbuf_append(desktop_wbuf_t *b, const wchar_t *src, size_t n) {
    if (n > SIZE_MAX - b->len) return false;
    size_t need = b->len + n;
    if (need > b->cap) {
        size_t new_cap = (b->cap == 0u) ? 256u : b->cap;
        while (new_cap < need) {
            if (new_cap > SIZE_MAX / 2u) {
                new_cap = need;
                break;
            }
            new_cap *= 2u;
        }
        if (new_cap > SIZE_MAX / sizeof(wchar_t)) return false;
        wchar_t *next = (wchar_t *)realloc(b->data, new_cap * sizeof(wchar_t));
        if (next == NULL) return false;
        b->data = next;
        b->cap = new_cap;
    }
    if (n > 0u) {
        memcpy(b->data + b->len, src, n * sizeof(wchar_t));
        b->len = need;
    }
    return true;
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

int32_t blood_ui_desktop_reveal_file(const uint8_t *path, uint64_t path_len) {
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

// ---- Extension filter parsing for IFileOpenDialog / IFileSaveDialog ----

typedef struct {
    COMDLG_FILTERSPEC *specs;
    UINT count;
    wchar_t **owned;
    size_t owned_count;
    wchar_t *first_ext;
} desktop_ext_filters_t;

static void desktop_ext_filters_free(desktop_ext_filters_t *f) {
    if (f == NULL) return;
    for (size_t i = 0u; i < f->owned_count; i++) {
        free(f->owned[i]);
    }
    free(f->owned);
    free(f->specs);
    free(f->first_ext);
    memset(f, 0, sizeof(*f));
}

static bool desktop_ext_filters_push_owned(desktop_ext_filters_t *f, wchar_t *s, size_t *cap) {
    if (f->owned_count == *cap) {
        size_t next_cap = (*cap == 0u) ? 8u : (*cap * 2u);
        if (next_cap < *cap || next_cap > SIZE_MAX / sizeof(wchar_t *)) return false;
        wchar_t **next = (wchar_t **)realloc(f->owned, next_cap * sizeof(wchar_t *));
        if (next == NULL) return false;
        f->owned = next;
        *cap = next_cap;
    }
    f->owned[f->owned_count++] = s;
    return true;
}

static int32_t desktop_parse_extensions_wide(const uint8_t *ptr, uint64_t len, desktop_ext_filters_t *out) {
    memset(out, 0, sizeof(*out));
    if (len == 0u) return BLOOD_DESKTOP_OK;
    if (ptr == NULL || len > BLOOD_DESKTOP_MAX_INPUT_BYTES || len > (uint64_t)SIZE_MAX) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    size_t n = (size_t)len;
    if (memchr(ptr, 0, n) != NULL) return BLOOD_DESKTOP_ERR_INVALID_ARG;

    // Validate all segments up front so invalid UTF-8/bytes always report INVALID_ARG.
    size_t ext_count = 0u;
    size_t start = 0u;
    while (start <= n) {
        size_t end = start;
        while (end < n && ptr[end] != (uint8_t)'\n') {
            end++;
        }
        size_t seg_len = end - start;
        if (seg_len == 0u) return BLOOD_DESKTOP_ERR_INVALID_ARG;
        for (size_t i = start; i < end; i++) {
            uint8_t b = ptr[i];
            if (b <= 0x20u || b == 0x7fu || b == (uint8_t)'.' ||
                b == (uint8_t)'/' || b == (uint8_t)'\\' ||
                b == (uint8_t)';' || b == (uint8_t)'*' || b == (uint8_t)'?') {
                return BLOOD_DESKTOP_ERR_INVALID_ARG;
            }
        }
        if (!desktop_validate_utf8_no_nul(ptr + start, (uint64_t)seg_len, BLOOD_DESKTOP_MAX_INPUT_BYTES)) {
            return BLOOD_DESKTOP_ERR_INVALID_ARG;
        }
        ext_count++;
        if (end == n) break;
        start = end + 1u;
    }
    if (ext_count == 0u || ext_count > (size_t)(UINT_MAX - 1u)) {
        return BLOOD_DESKTOP_ERR_FAILED;
    }

    size_t owned_cap = 0u;
    desktop_wbuf_t combined = { 0 };
    start = 0u;
    size_t idx = 0u;
    while (start <= n) {
        size_t end = start;
        while (end < n && ptr[end] != (uint8_t)'\n') {
            end++;
        }
        wchar_t *wext = NULL;
        size_t wlen = 0u;
        int32_t rc = desktop_utf8_to_wide_opt(ptr + start, (uint64_t)(end - start), BLOOD_DESKTOP_MAX_INPUT_BYTES, &wext, &wlen);
        if (rc != BLOOD_DESKTOP_OK || wext == NULL) {
            free(wext);
            free(combined.data);
            desktop_ext_filters_free(out);
            return (rc == BLOOD_DESKTOP_ERR_INVALID_ARG) ? rc : BLOOD_DESKTOP_ERR_FAILED;
        }
        if (wlen > (SIZE_MAX / sizeof(wchar_t)) - 3u) {
            free(wext);
            free(combined.data);
            desktop_ext_filters_free(out);
            return BLOOD_DESKTOP_ERR_FAILED;
        }
        wchar_t *pat = (wchar_t *)malloc((wlen + 3u) * sizeof(wchar_t));
        if (pat == NULL) {
            free(wext);
            free(combined.data);
            desktop_ext_filters_free(out);
            return BLOOD_DESKTOP_ERR_FAILED;
        }
        pat[0] = L'*';
        pat[1] = L'.';
        memcpy(pat + 2u, wext, (wlen + 1u) * sizeof(wchar_t));
        if (idx == 0u) {
            out->first_ext = wext;
        } else {
            free(wext);
        }
        if (!desktop_ext_filters_push_owned(out, pat, &owned_cap)) {
            free(pat);
            free(combined.data);
            desktop_ext_filters_free(out);
            return BLOOD_DESKTOP_ERR_FAILED;
        }
        if (ext_count > 1u) {
            if (idx > 0u) {
                const wchar_t semi = L';';
                if (!desktop_wbuf_append(&combined, &semi, 1u)) {
                    free(combined.data);
                    desktop_ext_filters_free(out);
                    return BLOOD_DESKTOP_ERR_FAILED;
                }
            }
            if (!desktop_wbuf_append(&combined, pat, wlen + 2u)) {
                free(combined.data);
                desktop_ext_filters_free(out);
                return BLOOD_DESKTOP_ERR_FAILED;
            }
        }
        idx++;
        if (end == n) break;
        start = end + 1u;
    }

    size_t spec_count = (ext_count == 1u) ? 1u : (ext_count + 1u);
    out->specs = (COMDLG_FILTERSPEC *)calloc(spec_count, sizeof(COMDLG_FILTERSPEC));
    if (out->specs == NULL) {
        free(combined.data);
        desktop_ext_filters_free(out);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    if (ext_count == 1u) {
        out->specs[0].pszName = out->owned[0];
        out->specs[0].pszSpec = out->owned[0];
    } else {
        const wchar_t nul = L'\0';
        if (!desktop_wbuf_append(&combined, &nul, 1u) ||
            !desktop_ext_filters_push_owned(out, combined.data, &owned_cap)) {
            free(combined.data);
            desktop_ext_filters_free(out);
            return BLOOD_DESKTOP_ERR_FAILED;
        }
        wchar_t *all_spec = combined.data;
        combined.data = NULL;
        out->specs[0].pszName = L"Supported files";
        out->specs[0].pszSpec = all_spec;
        for (size_t i = 0u; i < ext_count; i++) {
            out->specs[i + 1u].pszName = out->owned[i];
            out->specs[i + 1u].pszSpec = out->owned[i];
        }
    }
    free(combined.data);
    out->count = (UINT)spec_count;
    return BLOOD_DESKTOP_OK;
}

static IShellItem *desktop_shell_item_for_dir(const wchar_t *wdir) {
    if (wdir == NULL) return NULL;
    wchar_t *full = desktop_resolve_full_path_wide(wdir, NULL);
    const wchar_t *target = (full != NULL) ? full : wdir;
    IShellItem *folder = NULL;
    HRESULT hr = SHCreateItemFromParsingName(target, NULL, &IID_IShellItem, (void **)&folder);
    free(full);
    if (FAILED(hr)) return NULL;
    return folder;
}

// ---- File dialogs ----

int32_t blood_ui_desktop_open_files(
    const uint8_t *title, uint64_t title_len,
    const uint8_t *prompt, uint64_t prompt_len,
    const uint8_t *dir, uint64_t dir_len,
    const uint8_t *exts_nl, uint64_t exts_nl_len,
    uint32_t flags,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    if ((flags & ~(BLOOD_DESKTOP_OPEN_FILES | BLOOD_DESKTOP_OPEN_DIRS | BLOOD_DESKTOP_OPEN_MULTI)) != 0u) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    if ((flags & (BLOOD_DESKTOP_OPEN_FILES | BLOOD_DESKTOP_OPEN_DIRS)) == 0u) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }

    wchar_t *wtitle = NULL;
    wchar_t *wprompt = NULL;
    wchar_t *wdir = NULL;
    desktop_ext_filters_t filters = { 0 };
    int32_t status = BLOOD_DESKTOP_ERR_FAILED;

    int32_t rc = desktop_utf8_to_wide_opt(title, title_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, &wtitle, NULL);
    if (rc != BLOOD_DESKTOP_OK) { status = rc; goto cleanup_args; }
    rc = desktop_utf8_to_wide_opt(prompt, prompt_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, &wprompt, NULL);
    if (rc != BLOOD_DESKTOP_OK) { status = rc; goto cleanup_args; }
    rc = desktop_utf8_to_wide_opt(dir, dir_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, &wdir, NULL);
    if (rc != BLOOD_DESKTOP_OK) { status = rc; goto cleanup_args; }
    rc = desktop_parse_extensions_wide(exts_nl, exts_nl_len, &filters);
    if (rc != BLOOD_DESKTOP_OK) { status = rc; goto cleanup_args; }

    // IFileOpenDialog cannot select both files and folders in one modal dialog;
    // return Unsupported before initializing COM rather than dropping directories.
    bool want_files = (flags & BLOOD_DESKTOP_OPEN_FILES) != 0u;
    bool want_dirs = (flags & BLOOD_DESKTOP_OPEN_DIRS) != 0u;
    if (want_files && want_dirs) {
        status = BLOOD_DESKTOP_ERR_UNSUPPORTED;
        goto cleanup_args;
    }

    desktop_com_scope_t com = desktop_com_enter();
    if (!com.ok) goto cleanup_args;

    IFileOpenDialog *dlg = NULL;
    IShellItemArray *results = NULL;
    desktop_buf_t encoded = { 0 };
    HRESULT hr = CoCreateInstance(
        &CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&dlg
    );
    if (FAILED(hr) || dlg == NULL) goto cleanup_com;

    DWORD opts = 0u;
    if (FAILED(IFileOpenDialog_GetOptions(dlg, &opts))) goto cleanup_com;
    opts |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST;
    bool pick_folders = want_dirs && !want_files;
    if (pick_folders) {
        opts |= FOS_PICKFOLDERS;
    } else {
        opts |= FOS_FILEMUSTEXIST;
    }
    if ((flags & BLOOD_DESKTOP_OPEN_MULTI) != 0u) {
        opts |= FOS_ALLOWMULTISELECT;
    }
    if (FAILED(IFileOpenDialog_SetOptions(dlg, opts))) goto cleanup_com;
    if (wtitle != NULL && FAILED(IFileOpenDialog_SetTitle(dlg, wtitle))) goto cleanup_com;
    if (wprompt != NULL && FAILED(IFileOpenDialog_SetOkButtonLabel(dlg, wprompt))) goto cleanup_com;
    if (wdir != NULL) {
        IShellItem *folder = desktop_shell_item_for_dir(wdir);
        if (folder != NULL) {
            (void)IFileOpenDialog_SetFolder(dlg, folder);
            IShellItem_Release(folder);
        }
    }
    if (!pick_folders && filters.count > 0u) {
        if (FAILED(IFileOpenDialog_SetFileTypes(dlg, filters.count, filters.specs))) goto cleanup_com;
    }

    hr = IFileOpenDialog_Show(dlg, NULL);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        status = BLOOD_DESKTOP_CANCELLED;
        goto cleanup_com;
    }
    if (FAILED(hr)) goto cleanup_com;

    hr = IFileOpenDialog_GetResults(dlg, &results);
    if (FAILED(hr) || results == NULL) goto cleanup_com;
    DWORD count = 0u;
    if (FAILED(IShellItemArray_GetCount(results, &count))) goto cleanup_com;
    for (DWORD i = 0u; i < count; i++) {
        IShellItem *item = NULL;
        if (FAILED(IShellItemArray_GetItemAt(results, i, &item)) || item == NULL) goto cleanup_com;
        PWSTR wpath = NULL;
        hr = IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &wpath);
        IShellItem_Release(item);
        if (FAILED(hr) || wpath == NULL) {
            CoTaskMemFree(wpath);
            goto cleanup_com;
        }
        bool ok = desktop_buf_append_path_wide(&encoded, wpath, wcslen(wpath));
        CoTaskMemFree(wpath);
        if (!ok) goto cleanup_com;
    }

    if (desktop_slot_store_owned(encoded.data, encoded.len, BLOOD_DESKTOP_MAX_RESULT_BYTES, out_token, out_len)) {
        encoded.data = NULL;
        status = BLOOD_DESKTOP_OK;
    } else {
        encoded.data = NULL;
    }

cleanup_com:
    free(encoded.data);
    if (results != NULL) IShellItemArray_Release(results);
    if (dlg != NULL) IFileOpenDialog_Release(dlg);
    desktop_com_leave(com);
cleanup_args:
    desktop_ext_filters_free(&filters);
    free(wdir);
    free(wprompt);
    free(wtitle);
    return status;
}

int32_t blood_ui_desktop_save_file(
    const uint8_t *title, uint64_t title_len,
    const uint8_t *prompt, uint64_t prompt_len,
    const uint8_t *dir, uint64_t dir_len,
    const uint8_t *default_name, uint64_t default_name_len,
    const uint8_t *exts_nl, uint64_t exts_nl_len,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;

    wchar_t *wtitle = NULL;
    wchar_t *wprompt = NULL;
    wchar_t *wdir = NULL;
    wchar_t *wname = NULL;
    desktop_ext_filters_t filters = { 0 };
    int32_t status = BLOOD_DESKTOP_ERR_FAILED;

    int32_t rc = desktop_utf8_to_wide_opt(title, title_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, &wtitle, NULL);
    if (rc != BLOOD_DESKTOP_OK) { status = rc; goto cleanup_args; }
    rc = desktop_utf8_to_wide_opt(prompt, prompt_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, &wprompt, NULL);
    if (rc != BLOOD_DESKTOP_OK) { status = rc; goto cleanup_args; }
    rc = desktop_utf8_to_wide_opt(dir, dir_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, &wdir, NULL);
    if (rc != BLOOD_DESKTOP_OK) { status = rc; goto cleanup_args; }
    rc = desktop_utf8_to_wide_opt(default_name, default_name_len, BLOOD_DESKTOP_MAX_INPUT_BYTES, &wname, NULL);
    if (rc != BLOOD_DESKTOP_OK) { status = rc; goto cleanup_args; }
    rc = desktop_parse_extensions_wide(exts_nl, exts_nl_len, &filters);
    if (rc != BLOOD_DESKTOP_OK) { status = rc; goto cleanup_args; }

    desktop_com_scope_t com = desktop_com_enter();
    if (!com.ok) goto cleanup_args;

    IFileSaveDialog *dlg = NULL;
    IShellItem *item = NULL;
    desktop_buf_t encoded = { 0 };
    HRESULT hr = CoCreateInstance(
        &CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileSaveDialog, (void **)&dlg
    );
    if (FAILED(hr) || dlg == NULL) goto cleanup_com;

    DWORD opts = 0u;
    if (FAILED(IFileSaveDialog_GetOptions(dlg, &opts))) goto cleanup_com;
    opts |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST | FOS_OVERWRITEPROMPT;
    if (FAILED(IFileSaveDialog_SetOptions(dlg, opts))) goto cleanup_com;
    if (wtitle != NULL && FAILED(IFileSaveDialog_SetTitle(dlg, wtitle))) goto cleanup_com;
    if (wprompt != NULL && FAILED(IFileSaveDialog_SetOkButtonLabel(dlg, wprompt))) goto cleanup_com;
    if (wdir != NULL) {
        IShellItem *folder = desktop_shell_item_for_dir(wdir);
        if (folder != NULL) {
            (void)IFileSaveDialog_SetFolder(dlg, folder);
            IShellItem_Release(folder);
        }
    }
    if (wname != NULL && FAILED(IFileSaveDialog_SetFileName(dlg, wname))) goto cleanup_com;
    if (filters.count > 0u) {
        if (FAILED(IFileSaveDialog_SetFileTypes(dlg, filters.count, filters.specs))) goto cleanup_com;
        if (filters.first_ext != NULL) {
            (void)IFileSaveDialog_SetDefaultExtension(dlg, filters.first_ext);
        }
    }

    hr = IFileSaveDialog_Show(dlg, NULL);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        status = BLOOD_DESKTOP_CANCELLED;
        goto cleanup_com;
    }
    if (FAILED(hr)) goto cleanup_com;

    hr = IFileSaveDialog_GetResult(dlg, &item);
    if (FAILED(hr) || item == NULL) goto cleanup_com;
    PWSTR wpath = NULL;
    hr = IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &wpath);
    if (FAILED(hr) || wpath == NULL) {
        CoTaskMemFree(wpath);
        goto cleanup_com;
    }
    bool ok = desktop_buf_append_path_wide(&encoded, wpath, wcslen(wpath)) && encoded.len > 0u;
    CoTaskMemFree(wpath);
    if (!ok) goto cleanup_com;

    if (desktop_slot_store_owned(encoded.data, encoded.len, BLOOD_DESKTOP_MAX_RESULT_BYTES, out_token, out_len)) {
        encoded.data = NULL;
        status = BLOOD_DESKTOP_OK;
    } else {
        encoded.data = NULL;
    }

cleanup_com:
    free(encoded.data);
    if (item != NULL) IShellItem_Release(item);
    if (dlg != NULL) IFileSaveDialog_Release(dlg);
    desktop_com_leave(com);
cleanup_args:
    desktop_ext_filters_free(&filters);
    free(wname);
    free(wdir);
    free(wprompt);
    free(wtitle);
    return status;
}

// ---- Clipboard file lists (CF_HDROP) & PNG ----

static int32_t desktop_parse_dropfiles_wide(const uint8_t *payload, size_t avail, desktop_buf_t *out) {
    size_t wavail = avail / sizeof(wchar_t);
    size_t pos = 0u;
    wchar_t *scratch = NULL;
    size_t scratch_cap = 0u;
    int32_t rc = BLOOD_DESKTOP_OK;
    while (pos < wavail) {
        size_t start = pos;
        size_t limit = wavail - start;
        if (limit > (size_t)BLOOD_DESKTOP_MAX_INPUT_BYTES + 1u) {
            limit = (size_t)BLOOD_DESKTOP_MAX_INPUT_BYTES + 1u;
        }
        size_t wlen = 0u;
        bool found_nul = false;
        while (wlen < limit) {
            wchar_t ch = L'\0';
            memcpy(&ch, payload + (start + wlen) * sizeof(wchar_t), sizeof(wchar_t));
            if (ch == L'\0') {
                found_nul = true;
                break;
            }
            wlen++;
        }
        if (wlen == 0u) break;
        if (!found_nul) {
            rc = BLOOD_DESKTOP_ERR_FAILED;
            break;
        }
        if (wlen > scratch_cap) {
            if (wlen > SIZE_MAX / sizeof(wchar_t)) {
                rc = BLOOD_DESKTOP_ERR_FAILED;
                break;
            }
            wchar_t *next = (wchar_t *)realloc(scratch, wlen * sizeof(wchar_t));
            if (next == NULL) {
                rc = BLOOD_DESKTOP_ERR_FAILED;
                break;
            }
            scratch = next;
            scratch_cap = wlen;
        }
        memcpy(scratch, payload + start * sizeof(wchar_t), wlen * sizeof(wchar_t));
        if (!desktop_buf_append_path_wide(out, scratch, wlen)) {
            rc = BLOOD_DESKTOP_ERR_FAILED;
            break;
        }
        pos = start + wlen + 1u;
    }
    free(scratch);
    return rc;
}

static int32_t desktop_parse_dropfiles_ansi(const uint8_t *payload, size_t avail, desktop_buf_t *out) {
    size_t pos = 0u;
    while (pos < avail) {
        size_t limit = avail - pos;
        if (limit > (size_t)BLOOD_DESKTOP_MAX_INPUT_BYTES + 1u) {
            limit = (size_t)BLOOD_DESKTOP_MAX_INPUT_BYTES + 1u;
        }
        const uint8_t *nul = (const uint8_t *)memchr(payload + pos, 0, limit);
        if (nul == NULL) return BLOOD_DESKTOP_ERR_FAILED;
        size_t slen = (size_t)(nul - (payload + pos));
        if (slen == 0u) break;
        if (slen > (size_t)INT_MAX) return BLOOD_DESKTOP_ERR_FAILED;
        int wlen = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, (const char *)(payload + pos), (int)slen, NULL, 0);
        if (wlen <= 0 || (size_t)wlen > SIZE_MAX / sizeof(wchar_t)) return BLOOD_DESKTOP_ERR_FAILED;
        wchar_t *wbuf = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
        if (wbuf == NULL) return BLOOD_DESKTOP_ERR_FAILED;
        int got = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, (const char *)(payload + pos), (int)slen, wbuf, wlen);
        bool ok = (got == wlen) && desktop_buf_append_path_wide(out, wbuf, (size_t)wlen);
        free(wbuf);
        if (!ok) return BLOOD_DESKTOP_ERR_FAILED;
        pos += slen + 1u;
    }
    return BLOOD_DESKTOP_OK;
}

int32_t blood_ui_desktop_clipboard_read_files(uint64_t *out_token, uint64_t *out_len) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    if (!OpenClipboard(NULL)) return BLOOD_DESKTOP_ERR_FAILED;

    HANDLE hdrop = GetClipboardData(CF_HDROP);
    if (hdrop == NULL) {
        CloseClipboard();
        return BLOOD_DESKTOP_OK;
    }

    int32_t status = BLOOD_DESKTOP_ERR_FAILED;
    desktop_buf_t encoded = { 0 };
    SIZE_T gsize = GlobalSize(hdrop);
    if (gsize >= sizeof(DROPFILES)) {
        const uint8_t *raw = (const uint8_t *)GlobalLock(hdrop);
        if (raw != NULL) {
            DROPFILES df;
            memcpy(&df, raw, sizeof(df));
            if (df.pFiles >= sizeof(DROPFILES) && (SIZE_T)df.pFiles <= gsize) {
                const uint8_t *payload = raw + df.pFiles;
                size_t avail = (size_t)(gsize - (SIZE_T)df.pFiles);
                status = (df.fWide != 0)
                    ? desktop_parse_dropfiles_wide(payload, avail, &encoded)
                    : desktop_parse_dropfiles_ansi(payload, avail, &encoded);
            }
            GlobalUnlock(hdrop);
        }
    }
    CloseClipboard();

    if (status != BLOOD_DESKTOP_OK) {
        free(encoded.data);
        return status;
    }
    if (!desktop_slot_store_owned(encoded.data, encoded.len, BLOOD_DESKTOP_MAX_RESULT_BYTES, out_token, out_len)) {
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    return BLOOD_DESKTOP_OK;
}

// EmptyClipboard requires a non-NULL clipboard owner HWND for SetClipboardData to succeed.
// Once SetClipboardData receives a concrete HGLOBAL, the OS owns it past DestroyWindow.
static int32_t desktop_clipboard_write_hmem(UINT fmt, HGLOBAL hmem) {
    HWND owner = CreateWindowExW(0u, L"STATIC", L"", 0u, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
    if (owner == NULL) {
        GlobalFree(hmem);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    int32_t status = BLOOD_DESKTOP_ERR_FAILED;
    if (OpenClipboard(owner)) {
        if (EmptyClipboard() && SetClipboardData(fmt, hmem) != NULL) {
            status = BLOOD_DESKTOP_OK;
        } else {
            GlobalFree(hmem);
        }
        CloseClipboard();
    } else {
        GlobalFree(hmem);
    }
    DestroyWindow(owner);
    return status;
}

int32_t blood_ui_desktop_clipboard_write_files(const uint8_t *paths_nul, uint64_t paths_nul_len) {
    if (paths_nul == NULL || paths_nul_len == 0u ||
        paths_nul_len > BLOOD_DESKTOP_MAX_RESULT_BYTES || paths_nul_len > (uint64_t)SIZE_MAX) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    size_t n = (size_t)paths_nul_len;

    // Validate all segments up front so invalid UTF-8 or empty segments return INVALID_ARG.
    size_t start = 0u;
    while (start <= n) {
        const uint8_t *nul = (start < n) ? (const uint8_t *)memchr(paths_nul + start, 0, n - start) : NULL;
        size_t end = (nul != NULL) ? (size_t)(nul - paths_nul) : n;
        size_t seg_len = end - start;
        if (seg_len == 0u || (uint64_t)seg_len > BLOOD_DESKTOP_MAX_INPUT_BYTES) {
            return BLOOD_DESKTOP_ERR_INVALID_ARG;
        }
        if (!desktop_validate_utf8_no_nul(paths_nul + start, (uint64_t)seg_len, BLOOD_DESKTOP_MAX_INPUT_BYTES)) {
            return BLOOD_DESKTOP_ERR_INVALID_ARG;
        }
        if (end == n) break;
        start = end + 1u;
    }

    desktop_wbuf_t wbuf = { 0 };
    start = 0u;
    while (start <= n) {
        const uint8_t *nul = (start < n) ? (const uint8_t *)memchr(paths_nul + start, 0, n - start) : NULL;
        size_t end = (nul != NULL) ? (size_t)(nul - paths_nul) : n;
        wchar_t *wraw = NULL;
        int32_t rc = desktop_utf8_to_wide_opt(paths_nul + start, (uint64_t)(end - start), BLOOD_DESKTOP_MAX_INPUT_BYTES, &wraw, NULL);
        if (rc != BLOOD_DESKTOP_OK || wraw == NULL) {
            free(wraw);
            free(wbuf.data);
            return (rc == BLOOD_DESKTOP_ERR_INVALID_ARG) ? rc : BLOOD_DESKTOP_ERR_FAILED;
        }
        size_t rlen = 0u;
        wchar_t *wfull = desktop_resolve_full_path_wide(wraw, &rlen);
        free(wraw);
        if (wfull == NULL || rlen == 0u || !desktop_wbuf_append(&wbuf, wfull, rlen + 1u)) {
            free(wfull);
            free(wbuf.data);
            return BLOOD_DESKTOP_ERR_FAILED;
        }
        free(wfull);
        if (end == n) break;
        start = end + 1u;
    }
    const wchar_t tail_nul = L'\0';
    if (!desktop_wbuf_append(&wbuf, &tail_nul, 1u) ||
        wbuf.len > SIZE_MAX / sizeof(wchar_t)) {
        free(wbuf.data);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    size_t wbytes = wbuf.len * sizeof(wchar_t);
    if (sizeof(DROPFILES) > SIZE_MAX - wbytes) {
        free(wbuf.data);
        return BLOOD_DESKTOP_ERR_FAILED;
    }

    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (SIZE_T)(sizeof(DROPFILES) + wbytes));
    if (hmem == NULL) {
        free(wbuf.data);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    uint8_t *dst = (uint8_t *)GlobalLock(hmem);
    if (dst == NULL) {
        GlobalFree(hmem);
        free(wbuf.data);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    DROPFILES df = { 0 };
    df.pFiles = (DWORD)sizeof(DROPFILES);
    df.fWide = TRUE;
    memcpy(dst, &df, sizeof(df));
    memcpy(dst + sizeof(DROPFILES), wbuf.data, wbytes);
    GlobalUnlock(hmem);
    free(wbuf.data);

    return desktop_clipboard_write_hmem(CF_HDROP, hmem);
}

int32_t blood_ui_desktop_clipboard_read_png(uint64_t *out_token, uint64_t *out_len) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    UINT fmt = RegisterClipboardFormatW(L"PNG");
    if (fmt == 0u) return BLOOD_DESKTOP_ERR_FAILED;
    if (!OpenClipboard(NULL)) return BLOOD_DESKTOP_ERR_FAILED;

    HANDLE hdata = GetClipboardData(fmt);
    if (hdata == NULL) {
        CloseClipboard();
        return BLOOD_DESKTOP_OK;
    }
    SIZE_T gsize = GlobalSize(hdata);
    if (gsize == 0u) {
        CloseClipboard();
        return BLOOD_DESKTOP_OK;
    }
    if ((uint64_t)gsize > BLOOD_DESKTOP_MAX_CLIPBOARD_PNG_BYTES) {
        CloseClipboard();
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    const void *src = GlobalLock(hdata);
    if (src == NULL) {
        CloseClipboard();
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    uint8_t *copy = (uint8_t *)malloc((size_t)gsize);
    if (copy == NULL) {
        GlobalUnlock(hdata);
        CloseClipboard();
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    memcpy(copy, src, (size_t)gsize);
    GlobalUnlock(hdata);
    CloseClipboard();

    if (!desktop_slot_store_owned(copy, (size_t)gsize, BLOOD_DESKTOP_MAX_CLIPBOARD_PNG_BYTES, out_token, out_len)) {
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    return BLOOD_DESKTOP_OK;
}

int32_t blood_ui_desktop_clipboard_write_png(const uint8_t *png, uint64_t png_len) {
    if (png == NULL || png_len == 0u ||
        png_len > BLOOD_DESKTOP_MAX_CLIPBOARD_PNG_BYTES || png_len > (uint64_t)SIZE_MAX) {
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    UINT fmt = RegisterClipboardFormatW(L"PNG");
    if (fmt == 0u) return BLOOD_DESKTOP_ERR_FAILED;

    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)png_len);
    if (hmem == NULL) return BLOOD_DESKTOP_ERR_FAILED;
    void *dst = GlobalLock(hmem);
    if (dst == NULL) {
        GlobalFree(hmem);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    memcpy(dst, png, (size_t)png_len);
    GlobalUnlock(hmem);

    return desktop_clipboard_write_hmem(fmt, hmem);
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
    float bar_h, drag_left, drag_right;
    desktop_click_t clicks[DESKTOP_MAX_CLICKS];
    uint32_t click_count;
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
        && (float)at.x < (float)client.right - f->drag_right * scale;
    return drags ? HTCAPTION : HTCLIENT;
}

// Windows paints a solid strip behind the buttons it draws, so a see-through window has none.
static bool desktop_has_native_buttons(const desktop_frame_t *f) {
    return !f->title_bar && !f->see_through;
}

// Lets Windows draw its buttons behind the app's bar. Windows 10 paints black or white behind them, and
// Windows 11 a gray, with its backdrop below, unless told otherwise. Windows 10 ignores both settings.
static void desktop_extend_frame(HWND hwnd, const desktop_frame_t *f) {
    COLORREF behind = f->title_bar ? DWMWA_COLOR_DEFAULT : f->light ? RGB(255, 255, 255) : RGB(0, 0, 0);
    (void)DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &behind, sizeof(behind));
    int backdrop = desktop_has_native_buttons(f) ? DWMSBT_NONE : DWMSBT_MAINWINDOW;
    (void)DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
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
            // Reports the pointer as outside once, so a hovered tab does not stay lit.
            LRESULT res = CallWindowProcW(inner, hwnd, msg, wp, lp);
            if (!f->pointer_left && own_bar) {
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

void blood_ui_desktop_window_frame(uint64_t window, uint32_t title_bar, uint32_t see_through, uint32_t light, float bar_h, float drag_left, float drag_right) {
    HWND hwnd = (HWND)(uintptr_t)window;
    desktop_frame_t *f = hwnd ? (desktop_frame_t *)GetPropW(hwnd, DESKTOP_FRAME_PROP) : NULL;
    if (!f) return;
    f->bar_h = bar_h;
    f->drag_left = drag_left;
    f->drag_right = drag_right;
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

void blood_ui_desktop_window_minimize(uint64_t window) {
    (void)PostMessageW((HWND)(uintptr_t)window, WM_SYSCOMMAND, SC_MINIMIZE, 0);
}

void blood_ui_desktop_window_maximize(uint64_t window) {
    HWND hwnd = (HWND)(uintptr_t)window;
    (void)PostMessageW(hwnd, WM_SYSCOMMAND, IsZoomed(hwnd) ? SC_RESTORE : SC_MAXIMIZE, 0);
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
