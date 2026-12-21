#ifndef GMV_NOTES_LAYOUT_H
#define GMV_NOTES_LAYOUT_H

#include <stdint.h>

#define ESPRESSO 0x140c09u
#define CRIMSON 0xc92a1du
#define OFF_WHITE 0xf4ece1u
#define GOLD 0xe5a93cu
#define PARCHMENT 0xcbb89du

typedef struct {
    int w, h;
    uint8_t *px;
} canvas;

void cv_blend(uint8_t *d, uint32_t rgb, float a);
int cv_new(canvas *c, int w, int h);
void cv_free(canvas *c);
void cv_fill(canvas *c, int x0, int y0, int x1, int y1, uint32_t rgb, float a);
void cv_outline(canvas *c, int x0, int y0, int x1, int y1, int t, uint32_t rgb, float a);
int cv_text_w(const char *s, int n, float em, int bold);
void cv_text_mid(canvas *c, int tx, int mid, const char *s, float em, int bold, uint32_t rgb, float a);
uint32_t cv_mix(uint32_t a, uint32_t b, float t);
int notes_layout(const char *md, canvas *c, float s, int w);

#endif
