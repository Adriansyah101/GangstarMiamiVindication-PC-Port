#include "compat.h"
#include <stdint.h>
#include <string.h>

#include "layout.h"
#include "log.h"
#include "shims.h"
#include "gangstar.h"
#include "patch.h"

/* 0x53d1e0(fs, name): open at 0x53d202, read at 0x53d206 */
#define DF_SITE 0x0053d204u

__attribute__((cdecl, force_align_arg_pointer, noreturn))
static void gmv_data_file_missing(const char *name)
{
    const char *path;
    int err;
    long open_files;
    gmv_fopen_info(&path, &err, &open_files);
    int ours = name && strstr(path, name);
    const char *why = ours ? strerror(err) : "reason unknown";
    gmv_log("[data] the game cannot open its data file %s: %s (%s)\n", name, why, ours ? path : "no failed open of it");
    gmv_fatal(1, "The game's data file %s could not be opened (%s).\n\nThe copy of " GMV_GAME_NAME ".app is not complete, or "
              "its files may not be read by your user. Copy the whole " GMV_GAME_NAME ".app folder again, with "
              "everything in Contents/Resources/_packMac.", name, why);
}

void apply_data_file_guard(void)
{
    /* mov ebx,eax; mov eax,[eax]; mov eax,[eax+0x20] */
    static const unsigned char expect[7] = { 0x89, 0xc3, 0x8b, 0x00, 0x8b, 0x40, 0x20 };
    if (memcmp((const void *)(uintptr_t)DF_SITE, expect, sizeof expect)) {
        gmv_log("[gamepatch] data file load at 0x%08x not the expected bytes; missing files are not named\n", DF_SITE);
        return;
    }
    unsigned char *tr = tramp_new(64);
    if (!tr)
        return;
    uint32_t fn = (uint32_t)(uintptr_t)&gmv_data_file_missing;
    size_t o = 0;
    tr[o++] = 0x85; tr[o++] = 0xc0; tr[o++] = 0x75; tr[o++] = 10;   /* test eax,eax; jnz +10 */
    tr[o++] = 0xff; tr[o++] = 0x75; tr[o++] = 0x0c;                 /* push [ebp+0xc] */
    tr[o++] = 0xb8; memcpy(tr + o, &fn, 4); o += 4;                 /* mov eax,fn */
    tr[o++] = 0xff; tr[o++] = 0xd0;                                 /* call eax */
    if (tramp_install(DF_SITE, tr, o, sizeof expect))
        gmv_log("[gamepatch] a data file of the game that cannot be opened is named and stops the game (0x%08x)\n",
                DF_SITE);
}
