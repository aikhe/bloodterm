/* Tests for `font_linux.c`, built and run by `desktop_tests.blood`. Made-up faces stand in for the
 * installed fonts. With an argument, prints what each weight of that installed family resolves to. */

#include "font_linux.c"

#include <stdio.h>

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            exit(1); \
        } \
    } while (0)

static void add_face(FcFontSet *set, const char *family, const char *ps, const char *file, int index, int weight, int slant) {
    FcPattern *p = FcPatternBuild(
        NULL, FC_FAMILY, FcTypeString, family, FC_FILE, FcTypeString, file, FC_INDEX, FcTypeInteger, index,
        FC_WEIGHT, FcTypeInteger, weight, FC_SLANT, FcTypeInteger, slant, FC_VARIABLE, FcTypeBool, FcFalse,
        FC_SPACING, FcTypeInteger, FC_MONO, (char *)NULL
    );
    CHECK(p != NULL);
    if (ps != NULL) CHECK(FcPatternAddString(p, FC_POSTSCRIPT_NAME, (const FcChar8 *)ps));
    CHECK(FcFontSetAdd(set, p));
}

/* The range of weights a variable font covers, which Fontconfig lists beside its named instances. */
static void add_master(FcFontSet *set, const char *family, const char *file, int slant) {
    FcPattern *p = FcPatternBuild(
        NULL, FC_FAMILY, FcTypeString, family, FC_FILE, FcTypeString, file, FC_INDEX, FcTypeInteger, 0,
        FC_SLANT, FcTypeInteger, slant, FC_VARIABLE, FcTypeBool, FcTrue, (char *)NULL
    );
    FcRange *range = FcRangeCreateDouble(FC_WEIGHT_THIN, FC_WEIGHT_EXTRABOLD);
    CHECK(p != NULL && range != NULL && FcPatternAddRange(p, FC_WEIGHT, range));
    FcRangeDestroy(range);
    CHECK(FcFontSetAdd(set, p));
}

static const char *resolve(const char *family, uint32_t weight, uint32_t italic) {
    static char out[4097];
    uint64_t n = blood_ui_desktop_font_file((const uint8_t *)family, strlen(family), weight, italic, (uint8_t *)out, 4096);
    CHECK(n <= 4096);
    out[n] = '\0';
    return out;
}

static void expect(const char *family, uint32_t weight, uint32_t italic, const char *want) {
    const char *got = resolve(family, weight, italic);
    if (strcmp(got, want) != 0) {
        fprintf(stderr, "%s %u italic=%u: got \"%s\", want \"%s\"\n", family, weight, italic, got, want);
        exit(1);
    }
}

int main(int argc, char **argv) {
    if (argc == 2) {
        for (uint32_t italic = 0; italic < 2; italic++) {
            for (uint32_t w = 100; w <= 900; w += 100) {
                printf("%u%s\t%s\n", w, italic ? " italic" : "", resolve(argv[1], w, italic));
            }
        }
        return 0;
    }

    FcConfig *config = FcConfigCreate();
    /* What Fontconfig's own 90-synthetic.conf does. */
    static const char synthetic[] =
        "<fontconfig><match target=\"font\"><test name=\"slant\"><const>roman</const></test>"
        "<test target=\"pattern\" name=\"slant\" compare=\"not_eq\"><const>roman</const></test>"
        "<edit name=\"matrix\" mode=\"assign\"><times><name>matrix</name><matrix><double>1</double>"
        "<double>0.2</double><double>0</double><double>1</double></matrix></times></edit>"
        "<edit name=\"slant\" mode=\"assign\"><const>oblique</const></edit></match></fontconfig>";
    CHECK(config != NULL && FcConfigParseAndLoadFromMemory(config, (const FcChar8 *)synthetic, FcTrue));
    CHECK(FcConfigBuildFonts(config) && FcConfigSetCurrent(config));
    FcConfigDestroy(config);
    FcFontSet *set = FcConfigGetFonts(NULL, FcSetSystem);
    CHECK(set != NULL && set->nfont == 0);

    static const int weights[] = {
        FC_WEIGHT_THIN, FC_WEIGHT_EXTRALIGHT, FC_WEIGHT_LIGHT, FC_WEIGHT_REGULAR, FC_WEIGHT_MEDIUM,
        FC_WEIGHT_SEMIBOLD, FC_WEIGHT_BOLD, FC_WEIGHT_EXTRABOLD, FC_WEIGHT_BLACK,
    };
    /* A variable font: Regular is its default instance, the only one at index 0. */
    add_master(set, "Var Mono", "/f/var.ttf", FC_SLANT_ROMAN);
    add_master(set, "Var Mono", "/f/var-italic.ttf", FC_SLANT_ITALIC);
    for (int i = 0; i < 9; i++) {
        char ps[32];
        int index = i == 3 ? 0 : (i + 1) << 16;
        snprintf(ps, sizeof(ps), "VarMono-%d", (i + 1) * 100);
        add_face(set, "Var Mono", ps, "/f/var.ttf", index, weights[i], FC_SLANT_ROMAN);
        snprintf(ps, sizeof(ps), "VarMonoItalic-%d", (i + 1) * 100);
        add_face(set, "Var Mono", ps, "/f/var-italic.ttf", index, weights[i], FC_SLANT_ITALIC);
    }
    for (uint32_t w = 100; w <= 900; w += 100) {
        char ps[32];
        snprintf(ps, sizeof(ps), "VarMono-%u", w);
        expect("Var Mono", w, 0, w == 400 ? "/f/var.ttf" : ps);
        snprintf(ps, sizeof(ps), "VarMonoItalic-%u", w);
        expect("var mono", w, 1, w == 400 ? "/f/var-italic.ttf" : ps);
    }

    /* A collection, whose second face has only upright shapes. */
    add_face(set, "Coll A", "CollA", "/f/coll.ttc", 0, FC_WEIGHT_REGULAR, FC_SLANT_ROMAN);
    add_face(set, "Coll B", "CollB-Regular", "/f/coll.ttc", 1, FC_WEIGHT_REGULAR, FC_SLANT_ROMAN);
    expect("Coll A", 400, 0, "/f/coll.ttc");
    expect("Coll B", 400, 0, "CollB-Regular");
    expect("Coll B", 400, 1, "");
    expect("Missing", 400, 0, "");

    /* Names by which the renderer would load another face, or none. */
    add_face(set, "No Name", NULL, "/f/noname.ttc", 1, FC_WEIGHT_REGULAR, FC_SLANT_ROMAN);
    expect("No Name", 400, 0, "");
    add_face(set, "Shadowed", "Coll A", "/f/shadowed.ttc", 1, FC_WEIGHT_REGULAR, FC_SLANT_ROMAN);
    expect("Shadowed", 400, 0, "");
    add_face(set, "Twin", "CollB-Regular", "/f/twin.ttc", 2, FC_WEIGHT_REGULAR, FC_SLANT_ROMAN);
    expect("Twin", 400, 0, "");

    uint8_t small[4];
    CHECK(blood_ui_desktop_font_file((const uint8_t *)"Var Mono", 8, 700, 0, small, sizeof(small)) == 0);
    while (set->nfont > 0) FcPatternDestroy(set->fonts[--set->nfont]);
    FcFini();
    puts("font_linux_tests=ok");
    return 0;
}
