#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "layout.h"
#include "log.h"
#include "platform.h"
#include "shims.h"
#include "update.h"

#define API_URL "https://api.github.com/repos/Adriansyah101/GangstarMiamiVindication-PC-Port/releases/latest"
#define API_ACCEPT "application/vnd.github+json"
#define ANY_ACCEPT "application/octet-stream"
#define CHECK_MS 6000
#define DOWNLOAD_MS 20000
#define JSON_CAP (1u << 20)
#define BODY_CAP (64u << 10)
#define SUMS_CAP 16384
#define ASSET_PREFIX "GangstarMV-PC-Port-"
#define SUMS_NAME "SHA256SUMS.txt"
#define PATH_ROOM 200

#ifdef _WIN32
#define ASSET_SUFFIX "-Windows-x86.zip"
#else
#define ASSET_SUFFIX "-Linux-x86.tar.gz"
#endif

static const char *const g_keep[] = {
    GMV_GAME_NAME GMV_EXE_SUFFIX, "gmv_patch.bin",
#ifdef _WIN32
    "SDL3.dll",
#endif
    "FIXES.txt", "IMPORTANT.TXT", "README.md", "PATCHNOTES.md", "CHANGELOG.md", "LICENSE",
    "add-on/WHAT GOES HERE.txt", "custom radio/WHAT GOES HERE.txt",
};
#define NKEEP (sizeof g_keep / sizeof *g_keep)
#define NREQUIRED 2
_Static_assert(NKEEP <= 32, "gmv_update_restart tracks g_keep in 32-bit masks");

static gmv_release g_rel;
static int g_phase, g_logged = -1;
static volatile long g_got, g_total;
static volatile int g_cancel;
static char g_err[160], g_note[96], g_dir[GMV_PATH_MAX];

static void set_phase(int p) { __atomic_store_n(&g_phase, p, __ATOMIC_RELEASE); }
static int phase_now(void) { return __atomic_load_n(&g_phase, __ATOMIC_ACQUIRE); }

__attribute__((format(printf, 1, 2))) static void fail(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_err, sizeof g_err, fmt, ap);
    va_end(ap);
    set_phase(UP_FAILED);
}

static int join(char *out, size_t n, const char *dir, const char *name)
{
    int r = snprintf(out, n, "%s" GMV_SEP "%s", dir, name);
    return r >= 0 && (size_t)r < n;
}

static int path_in(char *out, size_t n, const char *name) { return join(out, n, g_dir, name); }

static int old_name(char *out, size_t n, const char *old, const char *keep)
{
    char flat[64];
    size_t k = 0;
    for (; keep[k] && k + 1 < sizeof flat; k++)
        flat[k] = keep[k] == '/' ? '_' : keep[k];
    flat[k] = 0;
    return join(out, n, old, flat);
}

static int version_parts(const char *s, long v[3])
{
    if (*s == 'v' || *s == 'V')
        s++;
    for (int k = 0; k < 3; k++) {
        char *end;
        if (!isdigit((unsigned char)*s))
            return 0;
        v[k] = strtol(s, &end, 10);
        s = end;
        if (k < 2 && *s++ != '.')
            return 0;
    }
    return 1;
}

static int newer(const char *tag, const char *than)
{
    long a[3], b[3];
    if (!version_parts(tag, a) || !version_parts(than, b))
        return 0;
    for (int k = 0; k < 3; k++)
        if (a[k] != b[k])
            return a[k] > b[k];
    return 0;
}

typedef struct {
    const char *p, *end;
} js;

static void ws(js *j)
{
    while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r'))
        j->p++;
}

static int hexval(const char *p)
{
    int v = 0;
    for (int k = 0; k < 4; k++) {
        int c = tolower((unsigned char)p[k]);
        if (!isxdigit(c))
            return -1;
        v = v << 4 | (isdigit(c) ? c - '0' : c - 'a' + 10);
    }
    return v;
}

static size_t put_utf8(char *o, uint32_t c)
{
    if (c < 0x80)
        return o[0] = (char)c, 1;
    if (c < 0x800)
        return o[0] = (char)(0xc0 | c >> 6), o[1] = (char)(0x80 | (c & 0x3f)), 2;
    if (c < 0x10000)
        return o[0] = (char)(0xe0 | c >> 12), o[1] = (char)(0x80 | (c >> 6 & 0x3f)), o[2] = (char)(0x80 | (c & 0x3f)), 3;
    return o[0] = (char)(0xf0 | c >> 18), o[1] = (char)(0x80 | (c >> 12 & 0x3f)), o[2] = (char)(0x80 | (c >> 6 & 0x3f)),
           o[3] = (char)(0x80 | (c & 0x3f)), 4;
}

static int jstr(js *j, char *out, size_t cap)
{
    size_t n = 0;
    ws(j);
    if (j->p >= j->end || *j->p != '"')
        return 0;
    j->p++;
    while (j->p < j->end && *j->p != '"') {
        char tmp[4];
        size_t tl = 1;
        uint32_t c = (unsigned char)*j->p++;
        tmp[0] = (char)c;
        if (c == '\\') {
            if (j->p >= j->end)
                return 0;
            char e = *j->p++;
            if (e == 'u') {
                int v = j->end - j->p >= 4 ? hexval(j->p) : -1;
                if (v < 0)
                    return 0;
                j->p += 4;
                c = (uint32_t)v;
                if (c >= 0xd800 && c < 0xdc00 && j->end - j->p >= 6 && j->p[0] == '\\' && j->p[1] == 'u') {
                    int lo = hexval(j->p + 2);
                    if (lo >= 0xdc00 && lo < 0xe000) {
                        c = 0x10000 + ((c - 0xd800) << 10) + (uint32_t)(lo - 0xdc00);
                        j->p += 6;
                    }
                }
                tl = put_utf8(tmp, c);
            } else
                tmp[0] = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == 'b' ? '\b' : e == 'f' ? '\f' : e;
        }
        if (out && n + tl < cap) {
            memcpy(out + n, tmp, tl);
            n += tl;
        }
    }
    if (j->p >= j->end)
        return 0;
    j->p++;
    if (out && cap)
        out[n] = 0;
    return 1;
}

typedef int (*item_fn)(js *j, void *ctx);
typedef int (*member_fn)(js *j, const char *key, void *ctx);

static int jlist(js *j, char open, item_fn fn, void *ctx)
{
    char close = open == '{' ? '}' : ']';
    ws(j);
    if (j->p >= j->end || *j->p++ != open)
        return 0;
    ws(j);
    if (j->p < j->end && *j->p == close)
        return j->p++, 1;
    for (;;) {
        if (!fn(j, ctx))
            return 0;
        ws(j);
        if (j->p >= j->end)
            return 0;
        if (*j->p != ',')
            return *j->p++ == close;
        j->p++;
    }
}

typedef struct {
    member_fn fn;
    void *ctx;
} members;

static int member(js *j, void *ctx)
{
    const members *m = ctx;
    char key[48];
    if (!jstr(j, key, sizeof key))
        return 0;
    ws(j);
    return j->p < j->end && *j->p++ == ':' && m->fn(j, key, m->ctx);
}

static int jobject(js *j, member_fn fn, void *ctx)
{
    members m = {fn, ctx};
    return jlist(j, '{', member, &m);
}

static int jskip(js *j, int depth);

static int skip_item(js *j, void *ctx) { return jskip(j, *(const int *)ctx); }

static int skip_member(js *j, const char *key, void *ctx)
{
    (void)key;
    return skip_item(j, ctx);
}

static int jskip(js *j, int depth)
{
    ws(j);
    if (j->p >= j->end || depth > 32)
        return 0;
    int inner = depth + 1;
    if (*j->p == '"')
        return jstr(j, NULL, 0);
    if (*j->p == '{')
        return jobject(j, skip_member, &inner);
    if (*j->p == '[')
        return jlist(j, '[', skip_item, &inner);
    while (j->p < j->end && !strchr(",}] \t\r\n", *j->p))
        j->p++;
    return 1;
}

typedef struct {
    char name[128], url[512];
    long size;
} asset;

static int asset_member(js *j, const char *key, void *ctx)
{
    asset *a = ctx;
    if (!strcmp(key, "name"))
        return jstr(j, a->name, sizeof a->name);
    if (!strcmp(key, "browser_download_url"))
        return jstr(j, a->url, sizeof a->url);
    if (!strcmp(key, "size")) {
        ws(j);
        a->size = strtol(j->p, NULL, 10);
    }
    return jskip(j, 1);
}

static int has_suffix(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && !strcmp(s + a - b, suf);
}

static int asset_item(js *j, void *ctx)
{
    gmv_release *r = ctx;
    asset a = {"", "", 0};
    if (!jobject(j, asset_member, &a))
        return 0;
    if (!strncmp(a.name, ASSET_PREFIX, strlen(ASSET_PREFIX)) && has_suffix(a.name, ASSET_SUFFIX) &&
        !strncmp(a.url, "https://", 8)) {
        snprintf(r->name, sizeof r->name, "%s", a.name);
        snprintf(r->url, sizeof r->url, "%s", a.url);
        r->size = a.size;
    } else if (!strcmp(a.name, SUMS_NAME) && !strncmp(a.url, "https://", 8))
        snprintf(r->sums_url, sizeof r->sums_url, "%s", a.url);
    return 1;
}

static int release_member(js *j, const char *key, void *ctx)
{
    gmv_release *r = ctx;
    if (!strcmp(key, "tag_name"))
        return jstr(j, r->tag, sizeof r->tag);
    if (!strcmp(key, "published_at")) {
        char d[40];
        if (!jstr(j, d, sizeof d))
            return 0;
        snprintf(r->date, sizeof r->date, "%.10s", d);
        return 1;
    }
    if (!strcmp(key, "body")) {
        free(r->body);
        r->body = malloc(BODY_CAP);
        return r->body && jstr(j, r->body, BODY_CAP);
    }
    if (!strcmp(key, "assets"))
        return jlist(j, '[', asset_item, r);
    return jskip(j, 1);
}

static char *read_text(const char *path, size_t cap)
{
    FILE *f = gmv_fopen(path, "rb");
    if (!f)
        return NULL;
    char *t = malloc(cap + 1);
    size_t n = t ? fread(t, 1, cap, f) : 0;
    fclose(f);
    if (t)
        t[n] = 0;
    return t;
}

static void check_job(void)
{
    char path[GMV_PATH_MAX];
    int r = path_in(path, sizeof path, "release.json") ? gmv_http_get(API_URL, API_ACCEPT, path, CHECK_MS, NULL, &g_cancel)
                                                       : -1;
    if (r) {
        if (r > 0)
            snprintf(g_note, sizeof g_note, "GitHub answered %d", r);
        else
            snprintf(g_note, sizeof g_note, "%s",
                     r == GMV_HTTP_NO_CLIENT ? "curl is not installed" : "no answer from GitHub");
        set_phase(UP_NONE);
        return;
    }
    char *t = read_text(path, JSON_CAP);
    gmv_remove(path);
    js j = {t, t ? t + strlen(t) : NULL};
    int ok = t && jobject(&j, release_member, &g_rel);
    free(t);
    if (!ok || !g_rel.tag[0]) {
        snprintf(g_note, sizeof g_note, "unreadable answer from GitHub");
        set_phase(UP_NONE);
    } else if (!newer(g_rel.tag, GMV_VERSION)) {
        snprintf(g_note, sizeof g_note, "the latest release is %s", g_rel.tag);
        set_phase(UP_NONE);
    } else if (!g_rel.url[0] || !g_rel.sums_url[0]) {
        snprintf(g_note, sizeof g_note, "%s has no " GMV_PLATFORM_OS " archive or " SUMS_NAME, g_rel.tag);
        set_phase(UP_NONE);
    } else {
        snprintf(g_rel.info, sizeof g_rel.info, "RELEASED %s   |   %.1f MB", g_rel.date, g_rel.size / 1048576.0);
        set_phase(UP_READY);
    }
}

static int sums_digest(const char *sums, const char *name, char hex[65])
{
    for (const char *l = sums; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
        const char *e = l + strcspn(l, "\r\n"), *sp = l;
        while (sp < e && isxdigit((unsigned char)*sp))
            sp++;
        if (sp - l != 64 || sp >= e)
            continue;
        const char *nm = sp;
        while (nm < e && (*nm == ' ' || *nm == '*' || *nm == '\t'))
            nm++;
        if ((size_t)(e - nm) == strlen(name) && !memcmp(nm, name, (size_t)(e - nm))) {
            for (int i = 0; i < 64; i++)
                hex[i] = (char)tolower((unsigned char)l[i]);
            hex[64] = 0;
            return 1;
        }
    }
    return 0;
}

static void download_job(void)
{
    char sums_path[GMV_PATH_MAX], part[GMV_PATH_MAX], arch[GMV_PATH_MAX], stage[GMV_PATH_MAX], want[65], got[65];
    char part_name[sizeof g_rel.name + 8];
    snprintf(part_name, sizeof part_name, "%s.part", g_rel.name);
    if (!path_in(sums_path, sizeof sums_path, SUMS_NAME) || !path_in(arch, sizeof arch, g_rel.name) ||
        !path_in(part, sizeof part, part_name) || !path_in(stage, sizeof stage, "staging")) {
        fail("the game's folder path is too long");
        return;
    }
    g_total = g_rel.size;
    int r = gmv_http_get(g_rel.sums_url, ANY_ACCEPT, sums_path, DOWNLOAD_MS, NULL, &g_cancel);
    char *sums = r ? NULL : read_text(sums_path, SUMS_CAP);
    gmv_remove(sums_path);
    int listed = sums && sums_digest(sums, g_rel.name, want);
    free(sums);
    if (r == GMV_HTTP_CANCELLED) {
        set_phase(UP_CANCELLED);
        return;
    }
    if (!listed) {
        fail("could not get %s", SUMS_NAME);
        return;
    }
    r = gmv_http_get(g_rel.url, ANY_ACCEPT, part, DOWNLOAD_MS, &g_got, &g_cancel);
    if (r || !gmv_replace(part, arch)) {
        gmv_remove(part);
        if (r == GMV_HTTP_CANCELLED)
            set_phase(UP_CANCELLED);
        else
            fail("the download stopped");
        return;
    }
    set_phase(UP_VERIFYING);
    if (!upd_sha256_file(arch, got) || strcmp(got, want)) {
        gmv_remove(arch);
        fail("its SHA-256 does not match %s", SUMS_NAME);
        return;
    }
    set_phase(UP_EXTRACTING);
    gmv_mkdir(stage);
    char why[120];
    int ok = upd_extract(arch, stage, g_keep, NKEEP, NREQUIRED, why, sizeof why);
    gmv_remove(arch);
    if (!ok) {
        fail("%s", why);
        return;
    }
    set_phase(UP_STAGED);
}

static void clear_dirs(void)
{
    char p[GMV_PATH_MAX], old[GMV_PATH_MAX], stage[GMV_PATH_MAX];
    if (!path_in(old, sizeof old, "old") || !path_in(stage, sizeof stage, "staging"))
        return;
    for (size_t i = 0; i < NKEEP; i++) {
        if (old_name(p, sizeof p, old, g_keep[i]))
            gmv_remove(p);
        if (join(p, sizeof p, stage, g_keep[i]))
            gmv_remove(p);
    }
}

static void (*g_job)(void) = download_job;

#if GMV_DEV
#include <SDL3/SDL.h>

#define SIM_BYTES 14890000L
#define SIM_DL_MS 4000
#define SIM_STEP_MS 1500
#define SIM_TICK_MS 50

static int g_preview;

static void sim_job(void)
{
    g_total = SIM_BYTES;
    for (int t = 0; t < SIM_DL_MS; t += SIM_TICK_MS) {
        if (g_cancel) {
            set_phase(UP_CANCELLED);
            return;
        }
        g_got = (long)(SIM_BYTES / (double)SIM_DL_MS * t);
        SDL_Delay(SIM_TICK_MS);
    }
    g_got = SIM_BYTES;
    set_phase(UP_VERIFYING);
    SDL_Delay(SIM_STEP_MS);
    set_phase(UP_EXTRACTING);
    SDL_Delay(SIM_STEP_MS);
    set_phase(UP_STAGED);
    SDL_Delay(SIM_STEP_MS);
    snprintf(g_note, sizeof g_note, "Preview: nothing was downloaded or installed");
    set_phase(UP_READY);
}

static int preview_start(void)
{
    char dir[GMV_PATH_MAX], path[GMV_PATH_MAX];
    char *t = NULL;
    if (!gmv_env_on(gmv_dbgenv("GMV_UPDATE_PREVIEW")))
        return 0;
    gmv_exe_dir(dir, sizeof dir);
    for (int up = 0; up < 4 && !t; up++) {
        if (join(path, sizeof path, dir, "PATCHNOTES.md"))
            t = read_text(path, BODY_CAP * 4);
        char *cut = strrchr(dir, GMV_SEP[0]);
        if (!cut)
            break;
        *cut = 0;
    }
    char *s = t ? strstr(t, "\n## V") : NULL;
    if (!s) {
        free(t);
        gmv_log("[update] no release check in a test run: GMV_UPDATE_PREVIEW found no PATCHNOTES.md with a ## V "
                "section next to the exe or above it\n");
        return 1;
    }
    s++;
    char *e = strstr(s + 4, "\n## ");
    if (e)
        *e = 0;
    long v[3] = {1, 0, 0};
    version_parts(GMV_VERSION, v);
    time_t now = time(NULL);
    snprintf(g_rel.tag, sizeof g_rel.tag, "V%ld.%ld.%ld", v[0], v[1], v[2] + 1);
    strftime(g_rel.date, sizeof g_rel.date, "%Y-%m-%d", localtime(&now));
    snprintf(g_rel.info, sizeof g_rel.info, "PREVIEW   |   %s", g_rel.date);
    snprintf(g_rel.name, sizeof g_rel.name, "preview");
    g_rel.size = SIM_BYTES;
    g_rel.body = _strdup(s + strcspn(s, "\n"));
    free(t);
    if (!g_rel.body)
        return 1;
    g_preview = 1;
    g_job = sim_job;
    gmv_log("[update] no release check in a test run: GMV_UPDATE_PREVIEW shows %s from the local PATCHNOTES.md\n",
            g_rel.tag);
    set_phase(UP_READY);
    return 1;
}
#else
enum { g_preview = 0 };
static int preview_start(void) { return 0; }
#endif

void gmv_update_start(void)
{
    char exe[GMV_PATH_MAX], cache[GMV_PATH_MAX];
    gmv_exe_dir(exe, sizeof exe);
    if (strlen(exe) + PATH_ROOM >= sizeof g_dir || !join(cache, sizeof cache, exe, "cache") ||
        !join(g_dir, sizeof g_dir, cache, "update")) {
        gmv_log("[update] no release check: the game's folder path is too long\n");
        return;
    }
    clear_dirs();
    if (preview_start())
        return;
    if (gmv_env_on(gmv_dbgenv("GMV_DISABLE_UPDATE_CHECK"))) {
        gmv_log("[update] no release check in a test run\n");
        return;
    }
    gmv_mkdir(cache);
    gmv_mkdir(g_dir);
    set_phase(UP_CHECKING);
    if (!gmv_thread_run(check_job, 0)) {
        snprintf(g_note, sizeof g_note, "no thread for the check");
        set_phase(UP_NONE);
    }
}

int gmv_update_poll(void)
{
    int p = phase_now();
    if (p == g_logged)
        return p;
    g_logged = p;
    if (p == UP_CHECKING)
        gmv_log("[update] asking GitHub for the latest release (in the background)\n");
    else if (p == UP_NONE)
        gmv_log("[update] nothing to offer: %s\n", g_note);
    else if (p == UP_READY)
        gmv_log("[update] %s is out (%s, %ld bytes); it is offered on the main menu\n", g_rel.tag, g_rel.name, g_rel.size);
    else if (p == UP_DOWNLOADING)
        gmv_log("[update] downloading %s\n", g_rel.name);
    else if (p == UP_STAGED)
        gmv_log("[update] SHA-256 matches %s; the files are ready\n", SUMS_NAME);
    else if (p == UP_FAILED)
        gmv_log("[update] update failed: %s\n", g_err);
    else if (p == UP_CANCELLED)
        gmv_log("[update] download cancelled\n");
    return p;
}

const gmv_release *gmv_update_release(void) { return &g_rel; }

void gmv_update_progress(long *got, long *total)
{
    *got = g_got;
    *total = g_total;
}

const char *gmv_update_error(void) { return g_err; }

const char *gmv_update_note(void) { return g_note; }

void gmv_update_begin(void)
{
    int p = phase_now();
    if (p != UP_READY && p != UP_FAILED && p != UP_CANCELLED)
        return;
    g_cancel = 0;
    g_got = 0;
    g_err[0] = 0;
    g_note[0] = 0;
    set_phase(UP_DOWNLOADING);
    if (!gmv_thread_run(g_job, 0))
        fail("no thread for the download");
}

void gmv_update_cancel(void) { g_cancel = 1; }

void gmv_update_restart(void)
{
    char exe_dir[GMV_PATH_MAX], stage[GMV_PATH_MAX], old[GMV_PATH_MAX], from[GMV_PATH_MAX], to[GMV_PATH_MAX];
    char kept[GMV_PATH_MAX];
    unsigned moved = 0, placed = 0;
    size_t i;
    if (g_preview)
        return;
    gmv_exe_dir(exe_dir, sizeof exe_dir);
    if (!path_in(stage, sizeof stage, "staging") || !path_in(old, sizeof old, "old")) {
        fail("the game's folder path is too long");
        gmv_update_poll();
        return;
    }
    gmv_mkdir(old);
    for (i = 0; i < NKEEP; i++) {
        const char *slash = strchr(g_keep[i], '/');
        if (slash) {
            char sub[32];
            size_t dl = (size_t)(slash - g_keep[i]);
            if (dl >= sizeof sub)
                break;
            memcpy(sub, g_keep[i], dl);
            sub[dl] = 0;
            if (!join(kept, sizeof kept, exe_dir, sub))
                break;
            gmv_mkdir(kept);
        }
        if (!join(from, sizeof from, stage, g_keep[i]) || !join(to, sizeof to, exe_dir, g_keep[i]) ||
            !old_name(kept, sizeof kept, old, g_keep[i]))
            break;
        if (!gmv_is_file(from))
            continue;
        if (gmv_is_file(to)) {
            if (!gmv_replace(to, kept))
                break;
            moved |= 1u << i;
        }
        if (!gmv_replace(from, to))
            break;
        placed |= 1u << i;
    }
    if (i == NKEEP && join(to, sizeof to, exe_dir, GMV_GAME_NAME GMV_EXE_SUFFIX)) {
        gmv_log("[update] %s installed; starting it\n", g_rel.tag);
        log_close();
        if (gmv_spawn(to))
            gmv_exit(0);
        snprintf(g_err, sizeof g_err, "installed, but it could not be started: start it again by hand");
        set_phase(UP_FAILED);
        return;
    }
    unsigned long why = gmv_last_error();
    for (size_t k = 0; k <= i && k < NKEEP; k++) {
        if (!join(to, sizeof to, exe_dir, g_keep[k]) || !old_name(kept, sizeof kept, old, g_keep[k]))
            continue;
        if (placed & (1u << k))
            gmv_remove(to);
        if (moved & (1u << k))
            gmv_replace(kept, to);
    }
    snprintf(g_err, sizeof g_err, "could not replace %s (error %lu); the old files are back",
             i < NKEEP ? g_keep[i] : "the files", why);
    set_phase(UP_FAILED);
    gmv_update_poll();
}
