#include <windows.h>
#include <stddef.h>
#include <stdint.h>

// Copies UTF-8 text to the Windows clipboard as CF_UNICODETEXT.
// Retries briefly if another process holds the clipboard open. Returns 1 on success, 0 on failure.
int32_t bmux_win_clipboard_write(const uint8_t *utf8, size_t len) {
    if (len > 16777216ULL) return 0;
    int wlen = 1;
    if (len > 0) {
        wlen = MultiByteToWideChar(CP_UTF8, 0, (const char *)utf8, (int)len, NULL, 0);
        if (wlen <= 0) return 0;
        wlen += 1;
    }
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (size_t)wlen * sizeof(wchar_t));
    if (!mem) return 0;
    wchar_t *dst = (wchar_t *)GlobalLock(mem);
    if (!dst) {
        GlobalFree(mem);
        return 0;
    }
    if (len > 0) {
        int wrote = MultiByteToWideChar(CP_UTF8, 0, (const char *)utf8, (int)len, dst, wlen - 1);
        if (wrote <= 0) {
            GlobalUnlock(mem);
            GlobalFree(mem);
            return 0;
        }
        dst[wrote] = L'\0';
    } else {
        dst[0] = L'\0';
    }
    GlobalUnlock(mem);

    BOOL opened = FALSE;
    for (int attempt = 0; attempt < 5; attempt++) {
        if (OpenClipboard(NULL)) {
            opened = TRUE;
            break;
        }
        Sleep(10);
    }
    if (!opened) {
        GlobalFree(mem);
        return 0;
    }
    if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, mem)) {
        CloseClipboard();
        GlobalFree(mem);
        return 0;
    }
    CloseClipboard();
    return 1;
}
