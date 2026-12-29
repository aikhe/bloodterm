/* Fontconfig fixed-width font discovery and face-file lookup for Linux (`pkg/desktop`).
 *
 * Implements:
 * - `blood_ui_desktop_font_families`: enumerates installed fixed-width (`FC_SPACING >= FC_DUAL`)
 *   families, sorted case-insensitively and deduplicated, separated by NUL bytes (no trailing NUL).
 * - `blood_ui_desktop_font_file`: resolves the single-face (`FC_INDEX == 0`) font file path for
 *   an exact installed family at the requested CSS weight (100..900) and italic flag. Rejects
 *   substitutes (different family), synthesized italics (roman returned for italic request), and
 *   non-zero collection indices because `pkg/ui/linux/text_linux.c` loads file paths at index 0.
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
    FcConfigSubstitute(NULL, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);

    FcResult res = FcResultNoMatch;
    FcPattern *match = FcFontMatch(NULL, pat, &res);
    uint64_t out_len = 0;

    if (match != NULL && res == FcResultMatch) {
        /* Verify the matched face belongs to the requested family (unless generic "monospace"). */
        bool fam_ok = (strcasecmp(fam_buf, "monospace") == 0);
        if (!fam_ok) {
            for (int idx = 0; ; idx++) {
                FcChar8 *mfam = NULL;
                if (FcPatternGetString(match, FC_FAMILY, idx, &mfam) != FcResultMatch || mfam == NULL) {
                    break;
                }
                if (strcasecmp((const char *)mfam, fam_buf) == 0) {
                    fam_ok = true;
                    break;
                }
            }
        }

        int slant = FC_SLANT_ROMAN;
        (void)FcPatternGetInteger(match, FC_SLANT, 0, &slant);
        bool slant_ok = (italic == 0) || (slant >= FC_SLANT_ITALIC);

        int face_index = 0;
        (void)FcPatternGetInteger(match, FC_INDEX, 0, &face_index);
        /* Only face index 0 can be loaded directly by path via FT_New_Face(..., 0, ...). */
        bool index_ok = (face_index == 0);

        if (fam_ok && slant_ok && index_ok) {
            FcChar8 *file = NULL;
            if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file != NULL && file[0] == '/') {
                size_t flen = strlen((const char *)file);
                if (flen > 0 && (uint64_t)flen <= cap) {
                    memcpy(out, file, flen);
                    out_len = (uint64_t)flen;
                }
            }
        }
    }

    if (match != NULL) FcPatternDestroy(match);
    FcPatternDestroy(pat);
    pthread_mutex_unlock(&g_fc_mu);
    return out_len;
}
