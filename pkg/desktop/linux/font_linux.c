/* Fontconfig fixed-width font discovery and face-file lookup for Linux (`pkg/desktop`).
 *
 * Implements:
 * - `blood_ui_desktop_font_families`: enumerates installed fixed-width (`FC_SPACING >= FC_DUAL`)
 *   families, sorted case-insensitively and deduplicated, separated by NUL bytes (no trailing NUL).
 * - `blood_ui_desktop_font_file`: resolves what to load for an exact installed family at the
 *   requested CSS weight (100..900) and italic flag. Rejects substitutes (different family) and
 *   synthesized italics (roman returned for italic request). The renderer opens a path at face
 *   index 0 only, so a face with another `FC_INDEX` (a named instance of a variable font, held in
 *   the upper 16 bits, or a later face of a collection) is returned as its PostScript name, which
 *   the renderer resolves to the same file and index.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <fontconfig/fontconfig.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "../desktop_abi.h"

static pthread_mutex_t g_fc_mu = PTHREAD_MUTEX_INITIALIZER;
static bool g_fc_inited = false;

static bool fc_ensure_init(void) {
    if (!g_fc_inited) {
        if (!FcInit()) {
            return false;
        }
        g_fc_inited = true;
    }
    return true;
}

static int cmp_family_ci(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    int c = strcasecmp(sa, sb);
    return c != 0 ? c : strcmp(sa, sb);
}

static int css_weight_to_fc(uint32_t weight) {
    if (weight <= 150) return FC_WEIGHT_THIN;
    if (weight <= 250) return FC_WEIGHT_EXTRALIGHT;
    if (weight <= 350) return FC_WEIGHT_LIGHT;
    if (weight <= 450) return FC_WEIGHT_REGULAR;
    if (weight <= 550) return FC_WEIGHT_MEDIUM;
    if (weight <= 650) return FC_WEIGHT_SEMIBOLD;
    if (weight <= 750) return FC_WEIGHT_BOLD;
    if (weight <= 850) return FC_WEIGHT_EXTRABOLD;
    return FC_WEIGHT_BLACK;
}

uint64_t blood_ui_desktop_font_families(uint8_t *out, uint64_t cap) {
    if (out == NULL || cap == 0) {
        return 0;
    }

    pthread_mutex_lock(&g_fc_mu);
    if (!fc_ensure_init()) {
        pthread_mutex_unlock(&g_fc_mu);
        return 0;
    }

    FcPattern *pat = FcPatternCreate();
    FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, FC_SPACING, (char *)NULL);
    FcFontSet *fs = (pat && os) ? FcFontList(NULL, pat, os) : NULL;

    char **names = NULL;
    size_t count = 0;
    size_t alloc = 0;

    if (fs != NULL) {
        for (int i = 0; i < fs->nfont; i++) {
            int spacing = FC_PROPORTIONAL;
            if (FcPatternGetInteger(fs->fonts[i], FC_SPACING, 0, &spacing) != FcResultMatch) {
                continue;
            }
            if (spacing < FC_DUAL) {
                continue;
            }
            FcChar8 *fam = NULL;
            if (FcPatternGetString(fs->fonts[i], FC_FAMILY, 0, &fam) != FcResultMatch || fam == NULL || fam[0] == '\0') {
                continue;
            }
            if (count == alloc) {
                size_t next = alloc == 0 ? 64 : alloc * 2;
                char **grown = (char **)realloc(names, next * sizeof(char *));
                if (grown == NULL) {
                    break;
                }
                names = grown;
                alloc = next;
            }
            char *dup = strdup((const char *)fam);
            if (dup != NULL) {
                names[count++] = dup;
            }
        }
    }

    if (fs != NULL) FcFontSetDestroy(fs);
    if (os != NULL) FcObjectSetDestroy(os);
    if (pat != NULL) FcPatternDestroy(pat);
    pthread_mutex_unlock(&g_fc_mu);

    if (count == 0) {
        free(names);
        return 0;
    }

    qsort(names, count, sizeof(char *), cmp_family_ci);

    uint64_t written = 0;
    const char *prev = NULL;
    for (size_t i = 0; i < count; i++) {
        if (prev != NULL && strcasecmp(prev, names[i]) == 0) {
            continue;
        }
        size_t len = strlen(names[i]);
        if (len == 0) {
            continue;
        }
        uint64_t need = (written > 0 ? 1u : 0u) + (uint64_t)len;
        if (written + need > cap) {
            break;
        }
        if (written > 0) {
            out[written++] = 0;
        }
        memcpy(out + written, names[i], len);
        written += (uint64_t)len;
        prev = names[i];
    }

    for (size_t i = 0; i < count; i++) {
        free(names[i]);
    }
    free(names);
    return written;
}

static bool pattern_has_string_ci(FcPattern *p, const char *object, const char *want) {
    FcChar8 *got = NULL;
    for (int i = 0; FcPatternGetString(p, object, i, &got) == FcResultMatch; i++) {
        if (got != NULL && strcasecmp((const char *)got, want) == 0) {
            return true;
        }
    }
    return false;
}

static bool family_is_installed(const char *name) {
    FcPattern *pat = FcPatternCreate();
    FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, (char *)NULL);
    bool found = true;
    if (pat != NULL && os != NULL && FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)name)) {
        FcFontSet *fs = FcFontList(NULL, pat, os);
        if (fs != NULL) {
            found = fs->nfont > 0;
            FcFontSetDestroy(fs);
        }
    }
    if (os != NULL) FcObjectSetDestroy(os);
    if (pat != NULL) FcPatternDestroy(pat);
    return found;
}

/* The PostScript name of `face`, or NULL when the renderer would load another face by it. It tries a
 * name as a family first, then matches FC_POSTSCRIPT_NAME among the non-variable faces. Borrowed from `face`. */
static const char *loadable_postscript_name(FcPattern *face) {
    FcChar8 *ps = NULL;
    if (FcPatternGetString(face, FC_POSTSCRIPT_NAME, 0, &ps) != FcResultMatch || ps == NULL || ps[0] == '\0'
        || strchr((const char *)ps, '/') != NULL || family_is_installed((const char *)ps)) {
        return NULL;
    }
    FcPattern *pat = FcPatternCreate();
    if (pat == NULL) {
        return NULL;
    }
    FcPatternAddString(pat, FC_POSTSCRIPT_NAME, ps);
    FcPatternAddBool(pat, FC_VARIABLE, FcFalse);
    FcDefaultSubstitute(pat);
    FcResult res = FcResultNoMatch;
    FcPattern *got = FcFontMatch(NULL, pat, &res);
    bool same = false;
    if (got != NULL && res == FcResultMatch) {
        FcChar8 *want_file = NULL, *got_file = NULL;
        int want_index = 0, got_index = 0;
        same = FcPatternGetString(face, FC_FILE, 0, &want_file) == FcResultMatch
            && FcPatternGetString(got, FC_FILE, 0, &got_file) == FcResultMatch
            && FcPatternGetInteger(face, FC_INDEX, 0, &want_index) == FcResultMatch
            && FcPatternGetInteger(got, FC_INDEX, 0, &got_index) == FcResultMatch
            && want_index == got_index
            && strcmp((const char *)want_file, (const char *)got_file) == 0;
    }
    if (got != NULL) FcPatternDestroy(got);
    FcPatternDestroy(pat);
    return same ? (const char *)ps : NULL;
}

uint64_t blood_ui_desktop_font_file(
    const uint8_t *family,
    uint64_t family_len,
    uint32_t weight,
    uint32_t italic,
    uint8_t *out,
    uint64_t cap
) {
    if (family == NULL || family_len == 0 || family_len >= 256 || out == NULL || cap == 0) {
        return 0;
    }
    if (memchr(family, 0, (size_t)family_len) != NULL) {
        return 0;
    }

    char fam_buf[256];
    memcpy(fam_buf, family, (size_t)family_len);
    fam_buf[family_len] = '\0';

    pthread_mutex_lock(&g_fc_mu);
    if (!fc_ensure_init()) {
        pthread_mutex_unlock(&g_fc_mu);
        return 0;
    }

    FcPattern *pat = FcPatternCreate();
    if (pat == NULL) {
        pthread_mutex_unlock(&g_fc_mu);
        return 0;
    }

    FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)fam_buf);
    FcPatternAddInteger(pat, FC_WEIGHT, css_weight_to_fc(weight));
    FcPatternAddInteger(pat, FC_SLANT, italic != 0 ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
    /* Prefer static faces and named instances to a variable font's whole weight range. */
    FcPatternAddBool(pat, FC_VARIABLE, FcFalse);
    FcConfigSubstitute(NULL, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);

    FcResult res = FcResultNoMatch;
    FcPattern *match = FcFontMatch(NULL, pat, &res);
    uint64_t out_len = 0;

    if (match != NULL && res == FcResultMatch) {
        /* Verify the matched face belongs to the requested family (unless generic "monospace"). */
        bool fam_ok = strcasecmp(fam_buf, "monospace") == 0 || pattern_has_string_ci(match, FC_FAMILY, fam_buf);

        int slant = FC_SLANT_ROMAN;
        (void)FcPatternGetInteger(match, FC_SLANT, 0, &slant);
        /* Fontconfig's stock rules report an upright face as oblique when they slant it with a matrix,
         * which the renderer does not apply. */
        FcMatrix *matrix = NULL;
        bool slant_ok = (italic == 0)
            || (slant >= FC_SLANT_ITALIC && FcPatternGetMatrix(match, FC_MATRIX, 0, &matrix) != FcResultMatch);

        int face_index = 0;
        (void)FcPatternGetInteger(match, FC_INDEX, 0, &face_index);

        if (fam_ok && slant_ok) {
            FcChar8 *file = NULL;
            const char *spec = NULL;
            if (face_index != 0) {
                spec = loadable_postscript_name(match);
            } else if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file != NULL && file[0] == '/') {
                spec = (const char *)file;
            }
            size_t len = spec != NULL ? strlen(spec) : 0;
            if (len > 0 && (uint64_t)len <= cap) {
                memcpy(out, spec, len);
                out_len = (uint64_t)len;
            }
        }
    }

    if (match != NULL) FcPatternDestroy(match);
    FcPatternDestroy(pat);
    pthread_mutex_unlock(&g_fc_mu);
    return out_len;
}
