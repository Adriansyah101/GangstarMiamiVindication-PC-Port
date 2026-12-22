#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compat.h"
#include "log.h"
#include "gangstar.h"

#ifdef _WIN32
static wchar_t *to_wide(const char *s, int len, int *wn)
{
    wchar_t *w = malloc(((size_t)len + 1) * sizeof *w);
    if (!w)
        return NULL;
    *wn = len ? MultiByteToWideChar(CP_UTF8, 0, s, len, w, len) : 0;
    return w;
}

#define FONT_CACHE 16

static HFONT font_get(float em, int bold)
{
    static struct {
        int px, bold;
        HFONT f;
    } cache[FONT_CACHE];
    static unsigned next;
    int px = (int)lrintf(em);
    for (int i = 0; i < FONT_CACHE; i++)
        if (cache[i].f && cache[i].px == px && cache[i].bold == bold)
            return cache[i].f;
    HFONT f = CreateFontW(-px, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                          CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Arial");
    if (!f)
        return NULL;
    unsigned slot = next++ % FONT_CACHE;
    if (cache[slot].f)
        DeleteObject(cache[slot].f);
    cache[slot].px = px;
    cache[slot].bold = bold;
    cache[slot].f = f;
    return f;
}

uint8_t *gmv_text_raster(const char *s, int len, float em, int bold, int bw, int bh)
{
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), bw, -bh, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {{0, 0, 0, 0}}};
    void *bits = NULL;
    int wn = 0;
    wchar_t *w = to_wide(s, len, &wn);
    HDC dc = w ? CreateCompatibleDC(NULL) : NULL;
    HBITMAP bm = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
    uint8_t *cov = bm ? malloc((size_t)bw * bh) : NULL;
    if (!cov)
        goto done;
    HGDIOBJ obm = SelectObject(dc, bm);
    HGDIOBJ of = SelectObject(dc, font_get(em, bold));
    SetTextColor(dc, RGB(255, 255, 255));
    SetBkMode(dc, TRANSPARENT);
    TextOutW(dc, (int)(em / 2), (int)(em / 2), w, wn);
    GdiFlush();
    const uint8_t *p = bits;
    for (size_t i = 0; i < (size_t)bw * bh; i++)
        cov[i] = p[i * 4 + 1];
    SelectObject(dc, of);
    SelectObject(dc, obm);
done:
    if (bm)
        DeleteObject(bm);
    if (dc)
        DeleteDC(dc);
    free(w);
    return cov;
}

int gmv_text_width(const char *s, int len, float em, int bold)
{
    int wn = 0;
    SIZE sz = {0, 0};
    wchar_t *w = to_wide(s, len, &wn);
    HDC dc = w ? CreateCompatibleDC(NULL) : NULL;
    if (dc) {
        HGDIOBJ of = SelectObject(dc, font_get(em, bold));
        GetTextExtentPoint32W(dc, w, wn, &sz);
        SelectObject(dc, of);
        DeleteDC(dc);
    }
    free(w);
    return (int)sz.cx;
}
#else
#include <dlfcn.h>
#include <ft2build.h>
#include FT_FREETYPE_H

static FT_Face g_face[2];
static FT_Error (*ft_size)(FT_Face, FT_UInt, FT_UInt);
static FT_Error (*ft_load)(FT_Face, FT_ULong, FT_Int32);

static void font_paths(char (*path)[1024])
{
    void *fc = dlopen("libfontconfig.so.1", RTLD_NOW | RTLD_LOCAL);
    if (fc) {
        void *(*init)(void) = (void *(*)(void))dlsym(fc, "FcInitLoadConfigAndFonts");
        void (*done)(void *) = (void (*)(void *))dlsym(fc, "FcConfigDestroy");
        void *(*parse)(const char *) = (void *(*)(const char *))dlsym(fc, "FcNameParse");
        int (*subst)(void *, void *, int) = (int (*)(void *, void *, int))dlsym(fc, "FcConfigSubstitute");
        void (*dflt)(void *) = (void (*)(void *))dlsym(fc, "FcDefaultSubstitute");
        void *(*match)(void *, void *, int *) = (void *(*)(void *, void *, int *))dlsym(fc, "FcFontMatch");
        int (*get)(void *, const char *, int, char **) = (int (*)(void *, const char *, int, char **))dlsym(fc, "FcPatternGetString");
        void (*destroy)(void *) = (void (*)(void *))dlsym(fc, "FcPatternDestroy");
        void *cfg = init && done && parse && subst && dflt && match && get && destroy ? init() : NULL;
        for (int bold = 0; cfg && bold < 2; bold++) {
            void *pat = parse(bold ? "Arial:bold" : "Arial");
            if (!pat)
                continue;
            int res;
            char *file = NULL;
            subst(cfg, pat, 0);
            dflt(pat);
            void *m = match(cfg, pat, &res);
            if (m && !get(m, "file", 0, &file) && file)
                snprintf(path[bold], sizeof path[bold], "%s", file);
            if (m)
                destroy(m);
            destroy(pat);
        }
        if (cfg)
            done(cfg);
        dlclose(fc);
    }
    static const char *const known[2][5] = {
        {"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
         "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf",
         "/usr/share/fonts/liberation/LiberationSans-Regular.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
         "/usr/share/fonts/TTF/DejaVuSans.ttf"},
        {"/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
         "/usr/share/fonts/liberation-sans/LiberationSans-Bold.ttf", "/usr/share/fonts/liberation/LiberationSans-Bold.ttf",
         "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"},
    };
    for (int bold = 0; bold < 2; bold++)
        for (size_t i = 0; !path[bold][0] && i < sizeof known[bold] / sizeof *known[bold]; i++)
            if (!access(known[bold][i], R_OK))
                snprintf(path[bold], sizeof path[bold], "%s", known[bold][i]);
}

static FT_Face text_face(int bold)
{
    static int tried[2], looked;
    static char paths[2][1024];
    static FT_Library lib;
    static void *ft;
    if (tried[bold])
        return g_face[bold];
    tried[bold] = 1;
    if (!looked++)
        font_paths(paths);
    const char *path = paths[bold];
    if (!ft && (ft = dlopen("libfreetype.so.6", RTLD_NOW | RTLD_LOCAL))) {
        FT_Error (*ft_init)(FT_Library *) = (FT_Error (*)(FT_Library *))dlsym(ft, "FT_Init_FreeType");
        ft_size = (FT_Error (*)(FT_Face, FT_UInt, FT_UInt))dlsym(ft, "FT_Set_Pixel_Sizes");
        ft_load = (FT_Error (*)(FT_Face, FT_ULong, FT_Int32))dlsym(ft, "FT_Load_Char");
        if (!ft_init || ft_init(&lib))
            lib = NULL;
    }
    FT_Error (*ft_face)(FT_Library, const char *, FT_Long, FT_Face *) =
        ft ? (FT_Error (*)(FT_Library, const char *, FT_Long, FT_Face *))dlsym(ft, "FT_New_Face") : NULL;
    if (!path[0] || !lib || !ft_face || !ft_size || !ft_load || ft_face(lib, path, 0, &g_face[bold])) {
        g_face[bold] = NULL;
        gmv_log("[text] no %s: drawn text is left out\n", !ft ? "libfreetype.so.6" : !path[0] ? "sans font" : "usable font");
    } else
        gmv_log("[text] %s letters in %s\n", bold ? "bold" : "regular", path);
    return g_face[bold];
}

static uint32_t next_cp(const unsigned char **p, const unsigned char *end)
{
    const unsigned char *s = *p;
    uint32_t c = *s++;
    int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
    c &= more == 3 ? 0x07 : more == 2 ? 0x0f : more == 1 ? 0x1f : 0x7f;
    while (more-- && s < end && (*s & 0xc0) == 0x80)
        c = c << 6 | (*s++ & 0x3f);
    *p = s;
    return c;
}

uint8_t *gmv_text_raster(const char *s, int len, float em, int bold, int bw, int bh)
{
    FT_Face face = text_face(bold);
    if (!face || ft_size(face, 0, (FT_UInt)lrintf(em)))
        return NULL;
    uint8_t *cov = calloc((size_t)bw * bh, 1);
    if (!cov)
        return NULL;
    int pen = (int)(em / 2), base = (int)(em / 2) + (int)(face->size->metrics.ascender >> 6);
    const unsigned char *p = (const unsigned char *)s, *end = p + len;
    while (p < end) {
        if (ft_load(face, next_cp(&p, end), FT_LOAD_RENDER))
            continue;
        FT_GlyphSlot g = face->glyph;
        if (g->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY)
            for (unsigned y = 0; y < g->bitmap.rows; y++)
                for (unsigned x = 0; x < g->bitmap.width; x++) {
                    int tx = pen + g->bitmap_left + (int)x, ty = base - g->bitmap_top + (int)y;
                    uint8_t v = g->bitmap.buffer[(int)y * g->bitmap.pitch + (int)x];
                    if (tx >= 0 && ty >= 0 && tx < bw && ty < bh && v > cov[(size_t)ty * bw + tx])
                        cov[(size_t)ty * bw + tx] = v;
                }
        pen += (int)(g->advance.x >> 6);
    }
    return cov;
}

int gmv_text_width(const char *s, int len, float em, int bold)
{
    FT_Face face = text_face(bold);
    if (!face || ft_size(face, 0, (FT_UInt)lrintf(em)))
        return 0;
    int w = 0;
    const unsigned char *p = (const unsigned char *)s, *end = p + len;
    while (p < end)
        if (!ft_load(face, next_cp(&p, end), FT_LOAD_DEFAULT))
            w += (int)(face->glyph->advance.x >> 6);
    return w;
}
#endif
