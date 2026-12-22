#ifndef GMV_HOOK_H
#define GMV_HOOK_H

#include <stddef.h>
#include <stdint.h>

#define PATCH_UNDO_MAX 160
typedef struct {
    int n;
    struct { uint32_t va; unsigned n; unsigned char was[16]; } e[PATCH_UNDO_MAX];
} patch_undo;
extern patch_undo *patch_undo_now;

int patch_bytes(uint32_t va, const void *buf, size_t n);
void patch_undo_all(patch_undo *u);
void emit_jmp(unsigned char *tr, size_t *o, uint32_t dst);
int patch_jmp(uint32_t site, const void *to, size_t len);
int patch_call(uint32_t site, const void *to);
uint32_t code_call_target(uint32_t site);
unsigned char *tramp_new(size_t n);
size_t tramp_orig(unsigned char *at, uint32_t fn, size_t stolen);
int tramp_install(uint32_t site, unsigned char *tr, size_t o, size_t stolen);

#endif
