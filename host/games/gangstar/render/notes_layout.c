#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "gangstar.h"
#include "notes_layout.h"

#define FIX_RED 0xd9381eu
#define TEAL 0x264348u

typedef struct {
    const char *s;
    int bold;
    uint32_t col;
} seg;

typedef struct {
    canvas *c;
    float s;
    int y, w;
} lay;

void cv_blend(uint8_t *d, uint32_t rgb, float a)
{
    if (a <= 0.0f)
        return;
    if (a > 1.0f)
        a = 1.0f;
    float oa = a + d[3] / 255.0f * (1.0f - a), k = a / oa;
    d[0] = (uint8_t)lrintf(d[0] + ((float)(rgb >> 16 & 255) - d[0]) * k);
    d[1] = (uint8_t)lrintf(d[1] + ((float)(rgb >> 8 & 255) - d[1]) * k);
    d[2] = (uint8_t)lrintf(d[2] + ((float)(rgb & 255) - d[2]) * k);
    d[3] = (uint8_t)lrintf(oa * 255.0f);
}

int cv_new(canvas *c, int w, int h)
{
    c->px = w > 0 && h > 0 && (size_t)w <= SIZE_MAX / 4 / (size_t)h ? calloc((size_t)w * h, 4) : NULL;
    c->w = c->px ? w : 0;
    c->h = c->px ? h : 0;
    return c->px != NULL;
}

void cv_free(canvas *c)
{
    free(c->px);
    memset(c, 0, sizeof *c);
}

void cv_fill(canvas *c, int x0, int y0, int x1, int y1, uint32_t rgb, float a)
{
    if (!c)
        return;
    x0 = x0 < 0 ? 0 : x0;
    y0 = y0 < 0 ? 0 : y0;
    x1 = x1 > c->w ? c->w : x1;
    y1 = y1 > c->h ? c->h : y1;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            cv_blend(c->px + ((size_t)y * c->w + x) * 4, rgb, a);
}

void cv_outline(canvas *c, int x0, int y0, int x1, int y1, int t, uint32_t rgb, float a)
{
    cv_fill(c, x0, y0, x1, y0 + t, rgb, a);
    cv_fill(c, x0, y1 - t, x1, y1, rgb, a);
    cv_fill(c, x0, y0 + t, x0 + t, y1 - t, rgb, a);
    cv_fill(c, x1 - t, y0 + t, x1, y1 - t, rgb, a);
}

int cv_text_w(const char *s, int n, float em, int bold) { return n > 0 ? gmv_text_width(s, n, em, bold) : 0; }

static void text(canvas *c, int tx, int top, const char *s, int n, float em, int bold, uint32_t rgb, float a)
{
    if (!c || n <= 0)
        return;
    int pad = (int)(em / 2), bw = cv_text_w(s, n, em, bold) + 2 * pad + (int)em, bh = (int)(em * 2) + 2;
    uint8_t *cov = gmv_text_raster(s, n, em, bold, bw, bh);
    if (!cov)
        return;
    for (int y = 0; y < bh; y++) {
        int cy = top - pad + y;
        if (cy < 0 || cy >= c->h)
            continue;
        for (int x = 0; x < bw; x++) {
            int cx = tx - pad + x;
            uint8_t v = cov[(size_t)y * bw + x];
            if (v && cx >= 0 && cx < c->w)
                cv_blend(c->px + ((size_t)cy * c->w + cx) * 4, rgb, a * v / 255.0f);
        }
    }
    free(cov);
}

static int cap_top(int mid, float em) { return mid - (int)lrintf(0.55f * em); }

void cv_text_mid(canvas *c, int tx, int mid, const char *s, float em, int bold, uint32_t rgb, float a)
{
    text(c, tx, cap_top(mid, em), s, (int)strlen(s), em, bold, rgb, a);
}

uint32_t cv_mix(uint32_t a, uint32_t b, float t)
{
    uint32_t o = 0;
    for (int k = 0; k < 24; k += 8)
        o |= (uint32_t)lrintf((float)(a >> k & 255) + ((float)(b >> k & 255) - (float)(a >> k & 255)) * t) << k;
    return o;
}

static void clean(const char *s, size_t n, char *o, size_t cap)
{
    static const struct {
        const char *from, *to;
    } sub[] = {
        {"\xe2\x86\x92", "->"}, {"\xe2\x80\x94", "-"}, {"\xe2\x80\x93", "-"}, {"\xe2\x80\xa2", "-"},
        {"\xe2\x80\xa6", "..."}, {"\xe2\x80\x98", "'"}, {"\xe2\x80\x99", "'"}, {"\xe2\x80\x9c", "\""},
        {"\xe2\x80\x9d", "\""},
    };
    size_t k = 0;
    const char *e = s + n;
    while (s < e && k + 4 < cap) {
        if (*s == '*' || *s == '`') {
            s++;
            continue;
        }
        if (*s == '[') {
            const char *close = memchr(s, ']', (size_t)(e - s));
            const char *paren = close && close + 1 < e && close[1] == '(' ? memchr(close, ')', (size_t)(e - close)) : NULL;
            if (paren) {
                clean(s + 1, (size_t)(close - s - 1), o + k, cap - k);
                k += strlen(o + k);
                s = paren + 1;
                continue;
            }
        }
        size_t i = 0;
        for (; i < sizeof sub / sizeof *sub; i++) {
            size_t fl = strlen(sub[i].from);
            if ((size_t)(e - s) >= fl && !memcmp(s, sub[i].from, fl)) {
                size_t tl = strlen(sub[i].to);
                if (k + tl + 1 >= cap)
                    break;
                memcpy(o + k, sub[i].to, tl);
                k += tl;
                s += fl;
                break;
            }
        }
        if (i == sizeof sub / sizeof *sub)
            o[k++] = *s++;
    }
    o[k] = 0;
}

static void flow(lay *L, int x0, const seg *sg, int nseg, float em, float lh)
{
    int x = x0;
    for (int k = 0; k < nseg; k++) {
        const char *p = sg[k].s, *run = NULL, *run_end = NULL;
        int run_x = 0, sp = cv_text_w(" ", 1, em, sg[k].bold);
        while (*p) {
            while (*p == ' ')
                p++;
            if (!*p)
                break;
            const char *e = p + strcspn(p, " ");
            int ww = cv_text_w(p, (int)(e - p), em, sg[k].bold), nx = x > x0 ? x + sp : x;
            if (x > x0 && nx + ww > L->w) {
                if (run)
                    text(L->c, run_x, L->y, run, (int)(run_end - run), em, sg[k].bold, sg[k].col, 1.0f);
                run = NULL;
                L->y += (int)lrintf(lh);
                nx = x0;
            }
            if (!run) {
                run = p;
                run_x = nx;
            }
            run_end = e;
            x = nx + ww;
            p = e;
        }
        if (run)
            text(L->c, run_x, L->y, run, (int)(run_end - run), em, sg[k].bold, sg[k].col, 1.0f);
    }
    L->y += (int)lrintf(lh);
}

static void badge(lay *L, const char *label)
{
    char up[96];
    size_t n = 0;
    for (; label[n] && n + 1 < sizeof up; n++)
        up[n] = (char)(label[n] >= 'a' && label[n] <= 'z' ? label[n] - 32 : label[n]);
    up[n] = 0;
    uint32_t bg = TEAL, fg = OFF_WHITE;
    if (strstr(up, "FIX"))
        bg = FIX_RED;
    else if (strstr(up, "NEW") || strstr(up, "FEATURE") || strstr(up, "ADD")) {
        bg = GOLD;
        fg = ESPRESSO;
    }
    float s = L->s, em = 12 * s;
    int h = (int)lrintf(24 * s), padx = (int)lrintf(11 * s), w = cv_text_w(up, (int)n, em, 1) + 2 * padx;
    if (L->y > 0)
        L->y += (int)lrintf(10 * s);
    cv_fill(L->c, 0, L->y, w, L->y + h, bg, 1.0f);
    cv_fill(L->c, 0, L->y, (int)lrintf(3 * s), L->y + h, 0, 0.25f);
    cv_text_mid(L->c, padx, L->y + h / 2, up, em, 1, fg, 1.0f);
    L->y += h + (int)lrintf(12 * s);
}

static void block(lay *L, int kind, char *acc)
{
    float s = L->s, em = 16 * s;
    size_t cap = strlen(acc) + 16;
    char *a = malloc(cap), *b = malloc(cap);
    if (!a || !b)
        goto done;
    if (kind == 'i') {
        const char *title = "", *rest = acc;
        char *end = !strncmp(acc, "**", 2) ? strstr(acc + 2, "**") : NULL;
        if (end) {
            *end = 0;
            title = acc + 2;
            rest = end + 2;
        }
        clean(title, strlen(title), a, cap);
        for (size_t al = strlen(a); *rest && strchr(":.,;", *rest) && al + 1 < cap; al++) {
            a[al] = *rest++;
            a[al + 1] = 0;
        }
        clean(rest, strlen(rest), b, cap);
        seg sg[2] = {{a, 1, OFF_WHITE}, {b, 0, PARCHMENT}};
        int mid = L->y + (int)lrintf(0.62f * em);
        cv_fill(L->c, (int)lrintf(3 * s), mid - (int)lrintf(3 * s), (int)lrintf(9 * s), mid + (int)lrintf(3 * s),
                CRIMSON, 1.0f);
        flow(L, (int)lrintf(22 * s), sg, 2, em, 23 * s);
        L->y += (int)lrintf(6 * s);
    } else if (kind == 'h') {
        clean(acc, strlen(acc), a, cap);
        seg sg = {a, 1, OFF_WHITE};
        L->y += L->y > 0 ? (int)lrintf(8 * s) : 0;
        flow(L, 0, &sg, 1, 20 * s, 28 * s);
        L->y += (int)lrintf(4 * s);
    } else if (kind == 'c') {
        seg sg = {acc, 0, PARCHMENT};
        flow(L, (int)lrintf(14 * s), &sg, 1, 14 * s, 20 * s);
    } else {
        clean(acc, strlen(acc), a, cap);
        seg sg = {a, 0, PARCHMENT};
        flow(L, 0, &sg, 1, em, 23 * s);
        L->y += (int)lrintf(10 * s);
    }
done:
    free(a);
    free(b);
}

int notes_layout(const char *md, canvas *c, float s, int w)
{
    lay L = {c, s, 0, w};
    size_t cap = strlen(md) + 2;
    char *acc = malloc(cap), *line = malloc(cap);
    int kind = 0, code = 0;
    size_t an = 0;
    if (!acc || !line)
        goto done;
    acc[0] = 0;
    for (const char *p = md; *p;) {
        size_t n = strcspn(p, "\n");
        memcpy(line, p, n);
        line[n] = 0;
        p += n + (p[n] == '\n');
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t'))
            line[--n] = 0;
        char *t = line + strspn(line, " \t");
        if (!strncmp(t, "```", 3) || code) {
            if (kind)
                block(&L, kind, acc);
            kind = 0;
            an = 0;
            if (!strncmp(t, "```", 3))
                code = !code;
            else
                block(&L, 'c', line);
            continue;
        }
        int is_item = (t[0] == '-' || t[0] == '*') && t[1] == ' ';
        if (!*t || !strncmp(t, "#", 1) || is_item || *t == '|') {
            if (kind)
                block(&L, kind, acc);
            kind = 0;
            an = 0;
        }
        if (!*t)
            continue;
        if (!strncmp(t, "###", 3))
            badge(&L, t + 3 + strspn(t + 3, " "));
        else if (*t == '#')
            block(&L, 'h', t + strspn(t, "# "));
        else if (*t == '|') {
            if (strspn(t, "|-: ") == strlen(t))
                continue;
            for (char *q = t; *q; q++)
                *q = *q == '|' ? ' ' : *q;
            block(&L, 'p', t);
        } else {
            const char *add = is_item ? t + 2 : t;
            if (!kind)
                kind = is_item ? 'i' : 'p';
            if (an && an + 1 < cap)
                acc[an++] = ' ';
            size_t al = strlen(add);
            if (an + al >= cap)
                al = cap - an - 1;
            memcpy(acc + an, add, al);
            an += al;
            acc[an] = 0;
        }
    }
    if (kind)
        block(&L, kind, acc);
done:
    free(acc);
    free(line);
    return L.y + (int)lrintf(8 * s);
}
