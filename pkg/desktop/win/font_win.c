// Finds installed fonts with DirectWrite: the fixed-width families, and the file of one weight and style.
// Windows ships no C header for DirectWrite, so methods are called by their position in the interface.
#include <initguid.h>
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include <wchar.h>

#include "../desktop_abi.h"

#define CALL(object, slot, result, ...) ((result(WINAPI *)(void *, ##__VA_ARGS__))(*(void ***)(object))[slot])
#define NAME_CAP 256

enum { STRETCH_NORMAL = 5, STYLE_ITALIC = 2, SIMULATED_ITALIC = 2 };

typedef struct {
    INT32 left;
    UINT32 advance;
    INT32 right, top;
    UINT32 advance_y;
    INT32 bottom, origin_y;
} glyph_metrics_t;

DEFINE_GUID(IID_factory, 0xb859ee5a, 0xd838, 0x4b5b, 0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48);
DEFINE_GUID(IID_local_loader, 0xb2d9f3ec, 0xc9fe, 0x4a11, 0xa2, 0xec, 0xd8, 0x62, 0x08, 0xf7, 0xc0, 0xa2);

HRESULT WINAPI DWriteCreateFactory(int type, REFIID iid, void **factory);

static void release(void *object) {
    if (object) CALL(object, 2, ULONG)(object);
}

// Returns the installed fonts. Looking for ones added since the last call takes about 30 ms.
static void *open_collection(BOOL refresh) {
    void *factory = NULL, *fonts = NULL;
    if (FAILED(DWriteCreateFactory(0, &IID_factory, &factory))) return NULL;
    if (FAILED(CALL(factory, 3, HRESULT, void **, BOOL)(factory, &fonts, refresh))) fonts = NULL;
    release(factory);
    return fonts;
}

static void *open_face(void *family, UINT32 weight, UINT32 style, bool *simulated) {
    void *font = NULL, *face = NULL;
    if (FAILED(CALL(family, 7, HRESULT, UINT32, UINT32, UINT32, void **)(family, weight, STRETCH_NORMAL, style, &font))) return NULL;
    *simulated = (CALL(font, 10, UINT32)(font) & SIMULATED_ITALIC) != 0 || (style != 0 && CALL(font, 6, UINT32)(font) == 0);
    if (FAILED(CALL(font, 13, HRESULT, void **)(font, &face))) face = NULL;
    release(font);
    return face;
}

static bool is_fixed_width(void *family) {
    static const UINT32 letters[4] = {'i', 'M', '0', '.'};
    UINT16 glyphs[4] = {0};
    glyph_metrics_t m[4] = {0};
    bool simulated;
    void *face = open_face(family, 400, 0, &simulated);
    if (!face) return false;
    bool ok = !CALL(face, 7, BOOL)(face) && SUCCEEDED(CALL(face, 11, HRESULT, const UINT32 *, UINT32, UINT16 *)(face, letters, 4, glyphs))
        && glyphs[0] && glyphs[1] && glyphs[2] && glyphs[3]
        && SUCCEEDED(CALL(face, 10, HRESULT, const UINT16 *, UINT32, glyph_metrics_t *, BOOL)(face, glyphs, 4, m, FALSE))
        && m[0].advance == m[1].advance && m[1].advance == m[2].advance && m[2].advance == m[3].advance;
    release(face);
    return ok;
}

static bool family_name(void *family, wchar_t *name) {
    void *names = NULL;
    UINT32 index = 0;
    BOOL found = FALSE;
    if (FAILED(CALL(family, 6, HRESULT, void **)(family, &names))) return false;
    if (FAILED(CALL(names, 4, HRESULT, const wchar_t *, UINT32 *, BOOL *)(names, L"en-us", &index, &found)) || !found) index = 0;
    bool ok = SUCCEEDED(CALL(names, 8, HRESULT, UINT32, wchar_t *, UINT32)(names, index, name, NAME_CAP));
    release(names);
    return ok;
}

uint64_t blood_ui_desktop_font_families(uint8_t *out, uint64_t cap) {
    void *fonts = open_collection(TRUE);
    if (!fonts) return 0;
    uint64_t n = 0;
    UINT32 count = CALL(fonts, 3, UINT32)(fonts);
    for (UINT32 i = 0; i < count; i++) {
        void *family = NULL;
        wchar_t name[NAME_CAP];
        char utf8[NAME_CAP * 3];
        if (FAILED(CALL(fonts, 4, HRESULT, UINT32, void **)(fonts, i, &family))) continue;
        int len = is_fixed_width(family) && family_name(family, name)
            ? WideCharToMultiByte(CP_UTF8, 0, name, (int)wcslen(name), utf8, sizeof(utf8), NULL, NULL) : 0;
        release(family);
        if (len <= 0 || n + (uint64_t)len + 1 > cap) continue;
        if (n > 0) out[n++] = 0;
        memcpy(out + n, utf8, (size_t)len);
        n += (uint64_t)len;
    }
    release(fonts);
    return n;
}

static bool face_path(void *face, wchar_t *path, UINT32 cap) {
    void *file = NULL, *loader = NULL, *local = NULL;
    const void *key = NULL;
    UINT32 files = 1, key_size = 0;
    // A file with several fonts can't be opened by its path alone.
    if (CALL(face, 5, UINT32)(face) != 0) return false;
    if (FAILED(CALL(face, 4, HRESULT, UINT32 *, void **)(face, &files, &file)) || !file) return false;
    bool ok = SUCCEEDED(CALL(file, 3, HRESULT, const void **, UINT32 *)(file, &key, &key_size))
        && SUCCEEDED(CALL(file, 4, HRESULT, void **)(file, &loader))
        && SUCCEEDED(CALL(loader, 0, HRESULT, REFIID, void **)(loader, &IID_local_loader, &local))
        && SUCCEEDED(CALL(local, 5, HRESULT, const void *, UINT32, wchar_t *, UINT32)(local, key, key_size, path, cap));
    release(local);
    release(loader);
    release(file);
    return ok;
}

uint64_t blood_ui_desktop_font_file(const uint8_t *family, uint64_t len, uint32_t weight, uint32_t italic, uint8_t *out, uint64_t cap) {
    wchar_t name[NAME_CAP], path[MAX_PATH * 4];
    if (!family || len == 0 || len >= NAME_CAP) return 0;
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)family, (int)len, name, NAME_CAP - 1);
    if (n <= 0) return 0;
    name[n] = 0;
    void *fonts = open_collection(FALSE), *found = NULL, *face = NULL;
    UINT32 index = 0;
    BOOL exists = FALSE;
    bool simulated = false;
    int size = 0;
    if (fonts && SUCCEEDED(CALL(fonts, 5, HRESULT, const wchar_t *, UINT32 *, BOOL *)(fonts, name, &index, &exists)) && exists
        && SUCCEEDED(CALL(fonts, 4, HRESULT, UINT32, void **)(fonts, index, &found))) {
        face = open_face(found, weight, italic ? STYLE_ITALIC : 0, &simulated);
        if (face && !simulated && face_path(face, path, ARRAYSIZE(path))) {
            size = WideCharToMultiByte(CP_UTF8, 0, path, (int)wcslen(path), (char *)out, (int)cap, NULL, NULL);
        }
    }
    release(face);
    release(found);
    release(fonts);
    return size > 0 ? (uint64_t)size : 0;
}
