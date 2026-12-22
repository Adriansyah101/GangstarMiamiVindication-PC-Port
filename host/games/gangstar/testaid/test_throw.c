#include "compat.h"
#include <SDL3/SDL_events.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "layout.h"
#include "log.h"
#include "shims.h"
#include "gangstar.h"
#include "patch.h"

#define TH_EQUIP      0x000f5fb4u
#define TH_INFOS      0x7f4u
#define TH_SLOTS      16
#define TH_TYPE       0x38u
#define TH_CLIP       0x44u
#define TH_RESERVE    0x40u           /* 0x7f4 +0x40[11] */
#define TH_AMMOS      11
#define TH_LOCKED     0xa1u
#define TH_SETTLE_MS  3000
#define TH_AIM_MS     1500
#define TH_HOLD_MS    700
#define TH_REST_MS    7000
#define TH_ROCKET_AIM_MS  4000
#define TH_ROCKET_REST_MS 12000
#define TH_IDS        0x140
#define TH_WEAPON0    0xce
#define TH_WEAPON1    0xfb
#define TH_BLAST_RET  0x0009e507u

/* push ebp; mov ebp,esp; push ebx; push edi */
static const uint32_t th_play[2] = { 0x0005fd5au, 0x0005fee8u };

/* fire sound: 0x872e8 */
static const struct { const char *name; int type; uint32_t fire, blast; } th_plan[] = {
    { "grenade", 12, 0xdf, 0xde }, { "molotov", 13, 0xef, 0xee }, { "rocket", 11, 0xf2, 0xf0 },
};
#define TH_ROCKET     2

static int th_mode = -1, th_step, th_phase;
static DWORD th_at, th_t0;
static volatile LONG th_count[TH_IDS];

__attribute__((cdecl, force_align_arg_pointer))
static void th_sound(uint32_t id, const float *pos, uint32_t from, const uint32_t *ebp)
{
    if (id < TH_IDS)
        InterlockedIncrement(&th_count[id]);
    if (th_phase && id >= TH_WEAPON0 && id <= TH_WEAPON1)
        gmv_log("[throw] %5u ms sound 0x%x at %.0f %.0f %.0f from 0x%06x via 0x%06x this 0x%08x vtable 0x%06x\n",
                (unsigned)(GetTickCount() - th_t0), id, pos ? pos[0] : 0.0f, pos ? pos[1] : 0.0f, pos ? pos[2] : 0.0f,
                from, from == TH_BLAST_RET ? ebp[1] : 0, from == TH_BLAST_RET ? ebp[2] : 0,
                from == TH_BLAST_RET && ebp[2] ? ms_rd(ebp[2]) : 0);
}

static int th_hook(uint32_t fn)
{
    static const unsigned char expect[5] = { 0x55, 0x89, 0xe5, 0x53, 0x57 };
    if (memcmp((const void *)(uintptr_t)fn, expect, sizeof expect))
        return 0;
    unsigned char *tr = tramp_new(64);
    if (!tr)
        return 0;
    static const unsigned char args[] = { 0x55, 0xff, 0x74, 0x24, 0x04, 0xff, 0x74, 0x24, 0x14,
                                          0xff, 0x74, 0x24, 0x14, 0xb8 };
    size_t o = sizeof args;
    uint32_t f = (uint32_t)(uintptr_t)&th_sound;
    memcpy(tr, args, sizeof args);
    memcpy(tr + o, &f, 4); o += 4;
    static const unsigned char call[] = { 0xff, 0xd0, 0x83, 0xc4, 0x10 };
    memcpy(tr + o, call, sizeof call); o += sizeof call;
    return tramp_install(fn, tr, o, sizeof expect);
}

static void th_button(int down)
{
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.button = SDL_BUTTON_LEFT;
    e.button.down = down != 0;
    e.button.clicks = 1;
    SDL_PushEvent(&e);
}

static int th_equip(uint32_t p, int type)
{
    uint32_t infos = ms_rd(p + TH_INFOS);
    for (int i = 0; infos && i < TH_SLOTS; i++) {
        uint32_t w = ms_rd(infos + 4 * i);
        if (!w || (int)ms_rd(w + TH_TYPE) != type)
            continue;
        *(unsigned char *)(uintptr_t)(w + TH_LOCKED) = 0;
        for (int a = 0; a < TH_AMMOS; a++)
            *(int32_t *)(uintptr_t)(infos + TH_RESERVE + 4 * a) = 9;
        if (!ms_rd(w + TH_CLIP))
            *(int32_t *)(uintptr_t)(w + TH_CLIP) = 1;
        ((void (*)(uint32_t, int))(uintptr_t)TH_EQUIP)(p, i);
        return i;
    }
    return -1;
}

static void th_report(int kind)
{
    int n = (int)th_count[th_plan[kind].blast], t = (int)th_count[th_plan[kind].fire];
    gmv_log("[throw] %s: %d thrown, blast sound 0x%x started %d times: %s\n", th_plan[kind].name, t,
            th_plan[kind].blast, n, !n ? "FAIL (no blast)" : n > t ? "FAIL (the blast ran again)" : "PASS");
}

__attribute__((cdecl, force_align_arg_pointer, noinline))
void gmv_test_throw_tick(void)
{
    if (th_mode < 0) {
        const char *e = gmv_dbgenv("GMV_TEST_THROW");
        th_mode = e ? atoi(e) : 0;
        if (th_mode)
            gmv_log("[throw] test aid: %d rounds of a grenade and a molotov, then a rocket; play functions hooked: %d %d\n", th_mode,
                    th_hook(th_play[0]), th_hook(th_play[1]));
    }
    int rocket_step = th_mode * TH_ROCKET;
    if (th_mode <= 0 || th_step > rocket_step)
        return;
    DWORD now = GetTickCount();
    uint32_t mgr = mr_mgr(), p = ms_rd(MR_PLAYER);
    if (!mgr || !p || pointer_shown() || (int)ms_rd(mgr + 4) != -1 || ms_rd(p + 4 + 0x558)) {
        th_at = now;
        return;
    }
    int kind = th_step == rocket_step ? TH_ROCKET : th_step % TH_ROCKET;
    DWORD age = now - th_at;
    static const DWORD wait[2][4] = { { TH_SETTLE_MS, TH_AIM_MS, TH_HOLD_MS, TH_REST_MS },
                                      { TH_SETTLE_MS, TH_ROCKET_AIM_MS, TH_HOLD_MS, TH_ROCKET_REST_MS } };
    if (age < wait[kind == TH_ROCKET][th_phase])
        return;
    th_at = now;
    if (th_phase == 0) {
        th_t0 = now;
        for (int i = 0; i < TH_IDS; i++)
            th_count[i] = 0;
        gmv_log("[throw] step %d: %s in slot %d\n", th_step, th_plan[kind].name, th_equip(p, th_plan[kind].type));
    } else if (th_phase == 3) {
        th_report(kind);
        if (++th_step > rocket_step)
            gmv_log("[throw] done\n");
    } else
        th_button(th_phase == 1);
    th_phase = (th_phase + 1) % 4;
}
