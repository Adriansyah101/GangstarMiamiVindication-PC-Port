#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compat.h"
#include <GL/gl.h>
#include <SDL3/SDL.h>

#include "log.h"
#include "shims.h"
#include "glshim.h"
#include "gangstar.h"
#include "patch.h"
#include "update.h"
#include "notes_layout.h"

#define REF_W 1280.0f
#define REF_H 720.0f
#define CARD_W 940
#define CARD_H 640
#define BANNER_H 58
#define ART_Y 59
#define ART_H 167
#define BODY_X 34
#define BODY_Y 240
#define BODY_W 862
#define BODY_H 276
#define BAR_X 906
#define BAR_W 4
#define FADE_H 14
#define FOOT_Y 524
#define FOOT_END 630
#define STATUS_Y 534
#define PROG_Y 558
#define PROG_H 10
#define BTN_Y 580
#define BTN_H 40
#define NBTN 2
#define BODY_CAP 8192
#define LINE_STEP 40
#define WHEEL_STEP 60
#define RESTART_FRAMES 20

#define BTN_DARK 0x24150fu
#define TRACK 0x2a1a14u

#define PAD_A (1u << 1)
#define PAD_B (1u << 2)

extern const unsigned char gmv_art_blob[], gmv_art_blob_end[];

static const int g_btn_x[NBTN] = {220, 480}, g_btn_w[NBTN] = {240, 240};

static uint8_t *g_art;
static int g_art_tried, g_art_w, g_art_h;
static canvas g_chrome, g_card, g_body;
static int g_open, g_done, g_free, g_focus, g_drag, g_drag_off;
static int g_W, g_H, g_up0, g_up1, g_max, g_restart_wait, g_pad_dir;
static float g_s, g_scroll;
static unsigned g_pad_prev;
static uint64_t g_rep_at;
static GLuint g_tex;
static char g_foot_key[320];

static int sc(float v) { return (int)lrintf(v * g_s); }

static void art_load(void)
{
    if (g_art_tried)
        return;
    g_art_tried = 1;
    const uint8_t *b = gmv_art_blob;
    size_t n = (size_t)(gmv_art_blob_end - gmv_art_blob);
    if (n < 8 || memcmp(b, "GMVA", 4)) {
        gmv_log("[update] no cover art in this build: the patch notes use a drawn backdrop\n");
        return;
    }
    int w = b[4] | b[5] << 8, h = b[6] | b[7] << 8;
    size_t size = (size_t)w * h * 3;
    uint8_t *px = w && h ? malloc(size) : NULL;
    if (!px || upd_inflate(b + 8, n - 8, px, size) != (long)size) {
        free(px);
        gmv_log("[update] the cover art does not unpack: the patch notes use a drawn backdrop\n");
        return;
    }
    for (int y = 0; y < h; y++) {
        uint8_t *r = px + (size_t)y * w * 3;
        for (int i = 3; i < w * 3; i++)
            r[i] = (uint8_t)(r[i] + r[i - 3]);
    }
    g_art = px;
    g_art_w = w;
    g_art_h = h;
}

static float smooth(float e0, float e1, float v)
{
    float t = (v - e0) / (e1 - e0);
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    return t * t * (3.0f - 2.0f * t);
}

static void art_strip(canvas *c, int y0, int h)
{
    int w = c->w, period = sc(12) > 4 ? sc(12) : 4;
    float k = g_art ? fmaxf((float)w / g_art_w, (float)h / g_art_h) : 1.0f;
    float ox = g_art ? (g_art_w - w / k) / 2 : 0, oy = g_art ? (g_art_h - h / k) / 2 : 0;
    for (int y = 0; y < h && y0 + y < c->h; y++) {
        float v = (float)y / h;
        for (int x = 0; x < w; x++) {
            uint8_t *d = c->px + ((size_t)(y0 + y) * w + x) * 4;
            if (g_art) {
                float sx = ox + (x + 0.5f) / k - 0.5f, sy = oy + (y + 0.5f) / k - 0.5f;
                sx = sx < 0 ? 0 : sx > g_art_w - 1.001f ? g_art_w - 1.001f : sx;
                sy = sy < 0 ? 0 : sy > g_art_h - 1.001f ? g_art_h - 1.001f : sy;
                int ix = (int)sx, iy = (int)sy;
                float fx = sx - ix, fy = sy - iy;
                const uint8_t *p = g_art + ((size_t)iy * g_art_w + ix) * 3, *q = p + (size_t)g_art_w * 3;
                for (int ch = 0; ch < 3; ch++)
                    d[ch] = (uint8_t)lrintf((p[ch] * (1 - fx) + p[ch + 3] * fx) * (1 - fy) +
                                            (q[ch] * (1 - fx) + q[ch + 3] * fx) * fy);
            } else {
                uint32_t col = cv_mix(CRIMSON, ESPRESSO, 0.35f + 0.5f * v + 0.15f * (float)x / w);
                d[0] = (uint8_t)(col >> 16);
                d[1] = (uint8_t)(col >> 8);
                d[2] = (uint8_t)col;
                if ((x + y) / period % 4 == 0)
                    cv_blend(d, OFF_WHITE, 0.06f);
            }
            d[3] = 255;
            float av = 0.12f + 0.88f * smooth(0.3f, 1.0f, v), al = 0.78f * (1.0f - smooth(0.0f, 0.55f, (float)x / w));
            cv_blend(d, ESPRESSO, 1.0f - (1.0f - av) * (1.0f - al));
        }
    }
}

static void build_chrome(canvas *c)
{
    const gmv_release *r = gmv_update_release();
    char line[96];
    int t = sc(3) > 2 ? sc(3) : 2, in = sc(7);
    cv_fill(c, 0, 0, c->w, c->h, ESPRESSO, 1.0f);
    art_strip(c, sc(ART_Y), sc(ART_H));
    cv_fill(c, 0, 0, c->w, sc(BANNER_H), CRIMSON, 1.0f);
    for (int y = 0; y < sc(BANNER_H); y++)
        cv_fill(c, 0, y, c->w, y + 1, 0, 0.22f * y / sc(BANNER_H));
    cv_fill(c, 0, sc(BANNER_H), c->w, sc(BANNER_H) + 1, OFF_WHITE, 0.85f);
    snprintf(line, sizeof line, "%s  ->  %s", GMV_VERSION, r->tag);
    cv_text_mid(c, sc(28), sc(BANNER_H) / 2, line, 24 * g_s, 1, OFF_WHITE, 1.0f);
    int w = cv_text_w(r->info, (int)strlen(r->info), 14 * g_s, 0);
    cv_text_mid(c, sc(CARD_W - 28) - w, sc(BANNER_H) / 2, r->info, 14 * g_s, 0, OFF_WHITE, 0.92f);
    cv_text_mid(c, sc(BODY_X), sc(ART_Y + 92), "UPDATE AVAILABLE", 13 * g_s, 1, GOLD, 1.0f);
    cv_text_mid(c, sc(BODY_X) + sc(2), sc(ART_Y + 128) + sc(2), "PATCH NOTES", 38 * g_s, 1, 0, 0.6f);
    cv_text_mid(c, sc(BODY_X), sc(ART_Y + 128), "PATCH NOTES", 38 * g_s, 1, OFF_WHITE, 1.0f);
    cv_fill(c, sc(BODY_X), sc(ART_Y + 154), sc(BODY_X + 64), sc(ART_Y + 157), CRIMSON, 1.0f);
    cv_fill(c, sc(BODY_X), sc(FOOT_Y), sc(BAR_X + BAR_W), sc(FOOT_Y) + 1, OFF_WHITE, 0.14f);
    cv_outline(c, 0, 0, c->w, c->h, t, CRIMSON, 1.0f);
    cv_outline(c, in, in, c->w - in, c->h - in, 1, OFF_WHITE, 0.55f);
}

static int enabled(int b, int ph)
{
    if (ph == UP_DOWNLOADING)
        return b == 1;
    return ph == UP_READY || ph == UP_FAILED || ph == UP_CANCELLED;
}

static void btn_rect(int b, int *x0, int *y0, int *x1, int *y1)
{
    *x0 = sc(g_btn_x[b]);
    *y0 = sc(BTN_Y);
    *x1 = sc(g_btn_x[b] + g_btn_w[b]);
    *y1 = sc(BTN_Y + BTN_H);
}

static void button(canvas *c, int b, const char *label, int on, int focus)
{
    int x0, y0, x1, y1, primary = b == 0;
    btn_rect(b, &x0, &y0, &x1, &y1);
    float a = on ? 1.0f : 0.4f;
    if (focus && on)
        for (int r = 3; r >= 1; r--)
            cv_outline(c, x0 - sc(2 * r), y0 - sc(2 * r), x1 + sc(2 * r), y1 + sc(2 * r), sc(2) > 1 ? sc(2) : 1, GOLD,
                       0.5f / r);
    cv_fill(c, x0, y0, x1, y1, primary ? CRIMSON : BTN_DARK, a);
    if (primary)
        for (int y = y0; y < y1; y++)
            cv_fill(c, x0, y, x1, y + 1, 0, 0.25f * (y - y0) / (y1 - y0) * a);
    cv_outline(c, x0, y0, x1, y1, focus && on ? (sc(2) > 1 ? sc(2) : 1) : 1,
               primary || (focus && on) ? GOLD : PARCHMENT, (primary || (focus && on) ? 1.0f : 0.55f) * a);
    if (primary)
        cv_outline(c, x0 + sc(4), y0 + sc(4), x1 - sc(4), y1 - sc(4), 1, 0xffffffu, 0.35f * a);
    float em = 15 * g_s;
    int w = cv_text_w(label, (int)strlen(label), em, 1);
    cv_text_mid(c, (x0 + x1 - w) / 2, (y0 + y1) / 2, label, em, 1, primary ? 0xffffffu : OFF_WHITE, a);
}

static void steps(canvas *c, int ph)
{
    static const char *const name[4] = {"DOWNLOAD", "VERIFY SHA-256", "EXTRACT", "RESTART"};
    int cur = ph == UP_DOWNLOADING ? 0 : ph == UP_VERIFYING ? 1 : ph == UP_EXTRACTING ? 2 : 3;
    float em = 11 * g_s;
    int x = sc(BAR_X + BAR_W), gap = sc(18);
    for (int i = 3; i >= 0; i--) {
        int w = cv_text_w(name[i], (int)strlen(name[i]), em, 1);
        x -= w;
        cv_text_mid(c, x, sc(STATUS_Y + 8), name[i], em, 1, i == cur ? GOLD : i < cur ? OFF_WHITE : PARCHMENT,
                    i == cur ? 1.0f : i < cur ? 0.8f : 0.4f);
        x -= gap;
    }
}

static void foot_state(int ph, char *status, size_t n, float *frac, uint32_t *col)
{
    long got = 0, total = 0;
    *frac = -1.0f;
    *col = PARCHMENT;
    switch (ph) {
    case UP_DOWNLOADING:
        gmv_update_progress(&got, &total);
        if (total > 0) {
            snprintf(status, n, "Downloading   %.1f / %.1f MB", got / 1048576.0, total / 1048576.0);
            *frac = got >= total ? 1.0f : (float)got / (float)total;
        } else {
            snprintf(status, n, "Downloading   %.1f MB", got / 1048576.0);
            *frac = 0.0f;
        }
        return;
    case UP_VERIFYING:
        snprintf(status, n, "Verifying SHA-256");
        *frac = 1.0f;
        return;
    case UP_EXTRACTING:
        snprintf(status, n, "Extracting");
        *frac = 1.0f;
        return;
    case UP_STAGED:
        snprintf(status, n, "Restarting");
        *frac = 1.0f;
        return;
    case UP_FAILED:
        snprintf(status, n, "Update failed: %s", gmv_update_error());
        *col = GOLD;
        return;
    case UP_CANCELLED:
        snprintf(status, n, "Download cancelled");
        *col = GOLD;
        return;
    default:
        if (gmv_update_note()[0]) {
            snprintf(status, n, "%s", gmv_update_note());
            *col = GOLD;
        } else
            snprintf(status, n, "Wheel, arrows or D-pad: scroll    Enter or A: choose    Esc or B: later");
    }
}

static void mark(int y0, int y1)
{
    if (g_up1 < 0)
        return;
    if (g_up1 <= g_up0) {
        g_up0 = y0;
        g_up1 = y1;
        return;
    }
    g_up0 = y0 < g_up0 ? y0 : g_up0;
    g_up1 = y1 > g_up1 ? y1 : g_up1;
}

static void restore_rows(int y0, int y1)
{
    y0 = y0 < 0 ? 0 : y0;
    y1 = y1 > g_card.h ? g_card.h : y1;
    if (y1 > y0)
        memcpy(g_card.px + (size_t)y0 * g_card.w * 4, g_chrome.px + (size_t)y0 * g_card.w * 4,
               (size_t)(y1 - y0) * g_card.w * 4);
}

static void thumb(int *t0, int *t1)
{
    int vh = sc(BODY_H), th = g_body.h > vh ? vh * vh / g_body.h : vh;
    th = th < sc(30) ? sc(30) : th;
    *t0 = sc(BODY_Y) + (g_max > 0 ? (int)lrintf((vh - th) * g_scroll / g_max) : 0);
    *t1 = *t0 + th;
}

static void compose_body(void)
{
    int y0 = sc(BODY_Y), vh = sc(BODY_H), x0 = sc(BODY_X), off = (int)lrintf(g_scroll), fade = sc(FADE_H);
    restore_rows(y0, y0 + vh);
    for (int y = 0; y < vh && off + y < g_body.h && y0 + y < g_card.h; y++) {
        float f = 1.0f;
        if (off > 0 && y < fade)
            f = (float)y / fade;
        if (off < g_max && vh - y < fade)
            f = fminf(f, (float)(vh - y) / fade);
        const uint8_t *s = g_body.px + (size_t)(off + y) * g_body.w * 4;
        uint8_t *d = g_card.px + ((size_t)(y0 + y) * g_card.w + x0) * 4;
        for (int x = 0; x < g_body.w && x0 + x < g_card.w; x++)
            if (s[x * 4 + 3])
                cv_blend(d + x * 4, (uint32_t)s[x * 4] << 16 | (uint32_t)s[x * 4 + 1] << 8 | s[x * 4 + 2],
                         s[x * 4 + 3] / 255.0f * f);
    }
    if (g_max > 0) {
        int t0, t1;
        thumb(&t0, &t1);
        cv_fill(&g_card, sc(BAR_X), y0, sc(BAR_X + BAR_W), y0 + vh, PARCHMENT, 0.14f);
        cv_fill(&g_card, sc(BAR_X), t0, sc(BAR_X + BAR_W), t1, GOLD, g_drag ? 1.0f : 0.85f);
    }
    mark(y0, y0 + vh);
}

static void compose_footer(int ph, int force)
{
    char status[200], key[320];
    float frac;
    uint32_t col;
    foot_state(ph, status, sizeof status, &frac, &col);
    int busy = ph == UP_DOWNLOADING || ph == UP_VERIFYING || ph == UP_EXTRACTING || ph == UP_STAGED;
    int barw = frac >= 0 ? (int)lrintf(frac * (sc(BAR_X + BAR_W) - sc(BODY_X))) : -1;
    snprintf(key, sizeof key, "%d|%d|%d|%s", ph, g_focus, barw, status);
    if (!force && !strcmp(key, g_foot_key))
        return;
    snprintf(g_foot_key, sizeof g_foot_key, "%s", key);
    restore_rows(sc(FOOT_Y) + 1, sc(FOOT_END));
    cv_text_mid(&g_card, sc(BODY_X), sc(STATUS_Y + 8), status, 13 * g_s, ph == UP_FAILED, col, 1.0f);
    if (busy)
        steps(&g_card, ph);
    if (barw >= 0) {
        int x0 = sc(BODY_X), x1 = sc(BAR_X + BAR_W), y0 = sc(PROG_Y), y1 = sc(PROG_Y + PROG_H);
        cv_fill(&g_card, x0, y0, x1, y1, TRACK, 1.0f);
        for (int x = 0; x < barw; x++)
            cv_fill(&g_card, x0 + x, y0, x0 + x + 1, y1, cv_mix(GOLD, CRIMSON, (float)x / (x1 - x0)), 1.0f);
        cv_fill(&g_card, x0, y0, x0 + barw, y0 + (y1 - y0) / 2, 0xffffffu, 0.18f);
        cv_outline(&g_card, x0, y0, x1, y1, 1, CRIMSON, 0.9f);
    }
    button(&g_card, 0, ph == UP_FAILED ? "TRY AGAIN" : "UPDATE NOW", enabled(0, ph), g_focus == 0);
    button(&g_card, 1, ph == UP_DOWNLOADING ? "CANCEL" : "LATER", enabled(1, ph), g_focus == 1);
    mark(sc(FOOT_Y), sc(FOOT_END));
}

static void set_scroll(float v)
{
    v = v < 0 ? 0 : v > g_max ? (float)g_max : v;
    if ((int)lrintf(v) != (int)lrintf(g_scroll)) {
        g_scroll = v;
        compose_body();
    }
    g_scroll = v;
}

static int build(int W, int H)
{
    float old = g_s;
    g_s = fminf(W / REF_W, H / REF_H);
    g_s = g_s < 0.5f ? 0.5f : g_s;
    cv_free(&g_chrome);
    cv_free(&g_card);
    cv_free(&g_body);
    if (!cv_new(&g_chrome, sc(CARD_W), sc(CARD_H)) || !cv_new(&g_card, g_chrome.w, g_chrome.h))
        return 0;
    art_load();
    build_chrome(&g_chrome);
    memcpy(g_card.px, g_chrome.px, (size_t)g_card.w * g_card.h * 4);
    const char *md = gmv_update_release()->body ? gmv_update_release()->body : "";
    int h = notes_layout(md, NULL, g_s, sc(BODY_W));
    h = h < 1 ? 1 : h > BODY_CAP ? BODY_CAP : h;
    if (!cv_new(&g_body, sc(BODY_W), h))
        return 0;
    notes_layout(md, &g_body, g_s, sc(BODY_W));
    g_max = g_body.h > sc(BODY_H) ? g_body.h - sc(BODY_H) : 0;
    g_scroll = old > 0 ? g_scroll * g_s / old : 0;
    g_scroll = g_scroll > g_max ? (float)g_max : g_scroll;
    g_W = W;
    g_H = H;
    compose_body();
    compose_footer(gmv_update_poll(), 1);
    g_up0 = 0;
    g_up1 = -1;
    return 1;
}

static void close_ui(void)
{
    g_open = 0;
    g_done = 1;
    g_free = 1;
    g_drag = 0;
    gmv_input_capture(0);
    gmv_log("[update] patch notes closed\n");
}

static void act(int b)
{
    int ph = gmv_update_poll();
    if (!enabled(b, ph))
        return;
    if (b == 0) {
        gmv_update_begin();
        g_focus = 1;
    } else if (ph == UP_DOWNLOADING)
        gmv_update_cancel();
    else
        close_ui();
}

static void back(void) { act(1); }

static void focus_step(int d)
{
    int ph = gmv_update_poll();
    for (int k = 1; k <= NBTN; k++) {
        int b = ((g_focus + d * k) % NBTN + NBTN) % NBTN;
        if (enabled(b, ph)) {
            g_focus = b;
            return;
        }
    }
}

static int hit_button(float x, float y)
{
    int ph = gmv_update_poll();
    for (int b = 0; b < NBTN; b++) {
        int x0, y0, x1, y1;
        btn_rect(b, &x0, &y0, &x1, &y1);
        if (x >= x0 && x < x1 && y >= y0 && y < y1 && enabled(b, ph))
            return b;
    }
    return -1;
}

static void to_card(float wx, float wy, float *x, float *y)
{
    float d = gmv_gl_window() ? SDL_GetWindowPixelDensity(gmv_gl_window()) : 1.0f;
    d = d > 0.0f ? d : 1.0f;
    *x = wx * d - (float)((g_W - g_card.w) / 2);
    *y = wy * d - (float)((g_H - g_card.h) / 2);
}

static void drag_to(float y)
{
    int t0, t1, vh = sc(BODY_H);
    thumb(&t0, &t1);
    int room = vh - (t1 - t0);
    if (room > 0)
        set_scroll((y - g_drag_off - sc(BODY_Y)) * g_max / room);
}

static void key(const SDL_KeyboardEvent *k)
{
    float page = sc(BODY_H) * 0.9f;
    switch (k->scancode) {
    case SDL_SCANCODE_UP: set_scroll(g_scroll - sc(LINE_STEP)); break;
    case SDL_SCANCODE_DOWN: set_scroll(g_scroll + sc(LINE_STEP)); break;
    case SDL_SCANCODE_PAGEUP: set_scroll(g_scroll - page); break;
    case SDL_SCANCODE_PAGEDOWN: set_scroll(g_scroll + page); break;
    case SDL_SCANCODE_HOME: set_scroll(0); break;
    case SDL_SCANCODE_END: set_scroll((float)g_max); break;
    case SDL_SCANCODE_LEFT: focus_step(-1); break;
    case SDL_SCANCODE_RIGHT: focus_step(1); break;
    case SDL_SCANCODE_TAB: focus_step(k->mod & SDL_KMOD_SHIFT ? -1 : 1); break;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
    case SDL_SCANCODE_SPACE: act(g_focus); break;
    case SDL_SCANCODE_ESCAPE: back(); break;
    default: break;
    }
}

int gmv_update_ui_event(const void *sdl_event)
{
    const SDL_Event *e = sdl_event;
    if (!g_open)
        return 0;
    float x, y;
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        if ((e->key.scancode == SDL_SCANCODE_RETURN || e->key.scancode == SDL_SCANCODE_KP_ENTER) &&
            (e->key.mod & SDL_KMOD_ALT))
            return 0;
        if (!e->key.repeat || e->key.scancode == SDL_SCANCODE_UP || e->key.scancode == SDL_SCANCODE_DOWN ||
            e->key.scancode == SDL_SCANCODE_PAGEUP || e->key.scancode == SDL_SCANCODE_PAGEDOWN)
            key(&e->key);
        return 1;
    case SDL_EVENT_MOUSE_MOTION: {
        to_card(e->motion.x, e->motion.y, &x, &y);
        if (g_drag)
            drag_to(y);
        int b = hit_button(x, y);
        if (b >= 0)
            g_focus = b;
        return 1;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        if (e->button.button != SDL_BUTTON_LEFT)
            return 1;
        to_card(e->button.x, e->button.y, &x, &y);
        int b = hit_button(x, y), t0, t1;
        thumb(&t0, &t1);
        if (b >= 0) {
            g_focus = b;
            act(b);
        } else if (g_max > 0 && x >= sc(BAR_X - 6) && x < sc(BAR_X + BAR_W + 6) && y >= sc(BODY_Y) &&
                   y < sc(BODY_Y + BODY_H)) {
            if (y >= t0 && y < t1) {
                g_drag = 1;
                g_drag_off = (int)y - t0;
            } else
                set_scroll(g_scroll + (y < t0 ? -1.0f : 1.0f) * sc(BODY_H) * 0.9f);
        }
        return 1;
    }
    case SDL_EVENT_MOUSE_BUTTON_UP:
        g_drag = 0;
        return 1;
    case SDL_EVENT_MOUSE_WHEEL: {
        float d = e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e->wheel.y : e->wheel.y;
        set_scroll(g_scroll - d * sc(WHEEL_STEP));
        return 1;
    }
    default:
        return 0;
    }
}

static void pad_tick(void)
{
    float x, y;
    unsigned b;
    int hat;
    if (!gmv_joy_peek(&x, &y, &b, &hat)) {
        g_pad_prev = 0;
        return;
    }
    uint64_t now = SDL_GetTicks();
    int dir = (hat & 1) || y < -0.6f ? 1 : (hat & 4) || y > 0.6f ? 2 : (hat & 8) || x < -0.6f ? 3 : (hat & 2) || x > 0.6f ? 4 : 0;
    int fire = 0;
    if (dir != g_pad_dir) {
        g_pad_dir = dir;
        g_rep_at = now + 350;
        fire = dir;
    } else if (dir && dir <= 2 && now >= g_rep_at) {
        g_rep_at = now + 60;
        fire = dir;
    }
    if (fire == 1 || fire == 2)
        set_scroll(g_scroll + (fire == 1 ? -1.0f : 1.0f) * sc(LINE_STEP));
    else if (fire)
        focus_step(fire == 3 ? -1 : 1);
    unsigned press = b & ~g_pad_prev;
    g_pad_prev = b;
    if (press & PAD_A)
        act(g_focus);
    else if (press & PAD_B)
        back();
}

static void open_ui(void)
{
    float x, y;
    int hat;
    g_open = 1;
    g_focus = 0;
    g_scroll = 0;
    g_s = 0;
    g_W = g_H = 0;
    g_foot_key[0] = 0;
    g_pad_dir = 0;
    g_pad_prev = 0;
    gmv_joy_peek(&x, &y, &g_pad_prev, &hat);
    gmv_input_capture(1);
    gmv_log("[update] patch notes for %s shown on the main menu\n", gmv_update_release()->tag);
}

static void release_all(void)
{
    if (g_tex)
        glDeleteTextures(1, &g_tex);
    g_tex = 0;
    cv_free(&g_chrome);
    cv_free(&g_card);
    cv_free(&g_body);
    free(g_art);
    g_art = NULL;
    g_art_tried = 0;
    g_free = 0;
}

static void quad(float x0, float y0, float x1, float y1)
{
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0);
    glVertex2f(x0, y0);
    glTexCoord2f(1, 0);
    glVertex2f(x1, y0);
    glTexCoord2f(1, 1);
    glVertex2f(x1, y1);
    glTexCoord2f(0, 1);
    glVertex2f(x0, y1);
    glEnd();
}

static void gl_frame(int W, int H)
{
    static void(APIENTRY * active)(GLenum);
    static void(APIENTRY * use)(GLuint);
    static void(APIENTRY * equation)(GLenum);
    static const GLenum off[] = {GL_DEPTH_TEST, GL_ALPHA_TEST, GL_CULL_FACE, GL_SCISSOR_TEST, GL_STENCIL_TEST,
                                 GL_POLYGON_OFFSET_FILL, GL_COLOR_LOGIC_OP, GL_FOG, GL_LIGHTING, GL_COLOR_MATERIAL,
                                 GL_TEXTURE_GEN_S, GL_TEXTURE_GEN_T, 0x8513, 0x80A0, 0x809E,
                                 0x3000, 0x3001, 0x3002, 0x3003, 0x3004, 0x3005};
    if (!active) {
        active = (void(APIENTRY *)(GLenum))gl_real("glActiveTexture");
        use = (void(APIENTRY *)(GLuint))gl_real("glUseProgram");
        equation = (void(APIENTRY *)(GLenum))gl_real("glBlendEquation");
    }
    if (!active || !use || !equation)
        return;
    GLint prog = gmv_gl_cur_prog();
    GLenum act_unit = (GLenum)(0x84C0 + g_tf_active);
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glPushClientAttrib(GL_CLIENT_ALL_ATTRIB_BITS);
    use(0);
    for (int u = 3; u >= 0; u--) {
        active((GLenum)(0x84C0 + u));
        glDisable(GL_TEXTURE_2D);
    }
    for (size_t i = 0; i < sizeof off / sizeof *off; i++)
        glDisable(off[i]);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(0, 0, W, H);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glMatrixMode(GL_TEXTURE);
    glPushMatrix();
    glLoadIdentity();
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho(0, W, H, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glEnable(GL_BLEND);
    equation(0x8006);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    if (!g_tex) {
        glGenTextures(1, &g_tex);
        glBindTexture(GL_TEXTURE_2D, g_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
        g_up0 = 0;
        g_up1 = -1;
    }
    glBindTexture(GL_TEXTURE_2D, g_tex);
    if (g_up1 < 0) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_card.w, g_card.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, g_card.px);
        g_up0 = g_up1 = 0;
    } else if (g_up1 > g_up0) {
        int y0 = g_up0 < 0 ? 0 : g_up0, y1 = g_up1 > g_card.h ? g_card.h : g_up1;
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, g_card.w, y1 - y0, GL_RGBA, GL_UNSIGNED_BYTE,
                        g_card.px + (size_t)y0 * g_card.w * 4);
        g_up0 = g_up1 = 0;
    }

    glDisable(GL_TEXTURE_2D);
    glColor4f(0, 0, 0, 0.6f);
    quad(0, 0, (float)W, (float)H);
    int cx = (W - g_card.w) / 2, cy = (H - g_card.h) / 2;
    glColor4f(0, 0, 0, 0.45f);
    quad((float)cx + sc(6), (float)cy + sc(8), (float)(cx + g_card.w) + sc(6), (float)(cy + g_card.h) + sc(8));
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glColor4f(1, 1, 1, 1);
    quad((float)cx, (float)cy, (float)(cx + g_card.w), (float)(cy + g_card.h));

    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_TEXTURE);
    glPopMatrix();
    glPopClientAttrib();
    glPopAttrib();
    use((GLuint)prog);
    active(act_unit);
}

void gmv_update_ui_tick(void)
{
    int ph = gmv_update_poll();
    if (!g_open) {
        if (!g_done && ph == UP_READY && gmv_top_state_vtable() == MAIN_MENU_VT)
            open_ui();
        return;
    }
    if (!g_W)
        return;
    pad_tick();
    if (!g_open)
        return;
    ph = gmv_update_poll();
    if (ph != UP_STAGED)
        g_restart_wait = 0;
    else if (++g_restart_wait == RESTART_FRAMES)
        gmv_update_restart();
    if (!enabled(g_focus, gmv_update_poll()))
        focus_step(1);
}

void gmv_update_ui_draw(int w, int h)
{
    if (!g_open) {
        if (g_free)
            release_all();
        return;
    }
    if (w <= 0 || h <= 0)
        return;
    if ((w != g_W || h != g_H) && !build(w, h)) {
        gmv_log("[update] no memory for the patch notes at %dx%d\n", w, h);
        close_ui();
        return;
    }
    compose_footer(gmv_update_poll(), 0);
    gl_frame(w, h);
}
