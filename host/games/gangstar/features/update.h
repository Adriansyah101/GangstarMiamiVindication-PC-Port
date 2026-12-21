#ifndef GMV_UPDATE_H
#define GMV_UPDATE_H

#include <stddef.h>
#include <stdint.h>

enum {
    UP_OFF,
    UP_CHECKING,
    UP_NONE,
    UP_READY,
    UP_DOWNLOADING,
    UP_VERIFYING,
    UP_EXTRACTING,
    UP_STAGED,
    UP_FAILED,
    UP_CANCELLED,
};

typedef struct {
    char tag[32], date[16], info[64], name[128], url[512], sums_url[512];
    long size;
    char *body;
} gmv_release;

void gmv_update_start(void);
int gmv_update_poll(void);
const gmv_release *gmv_update_release(void);
void gmv_update_progress(long *got, long *total);
const char *gmv_update_error(void);
const char *gmv_update_note(void);
void gmv_update_begin(void);
void gmv_update_cancel(void);
void gmv_update_restart(void);

int upd_sha256_file(const char *path, char hex[65]);
int upd_extract(const char *archive, const char *dir, const char *const *keep, size_t nkeep, size_t nrequired,
                char *err, size_t n);
long upd_inflate(const uint8_t *in, size_t n, uint8_t *out, size_t cap);

void gmv_update_ui_tick(void);
void gmv_update_ui_draw(int w, int h);
int gmv_update_ui_event(const void *sdl_event);

#endif
