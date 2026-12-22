#ifndef _WIN32
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/personality.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#include "layout.h"
#include "log.h"
#include "platform.h"
#include "shims.h"

int main(int argc, char **argv)
{
    return gmv_main(argc, argv);
}

void gmv_exe_dir(char *out, size_t n)
{
    ssize_t got = readlink("/proc/self/exe", out, n - 1);
    if (got <= 0)
        got = 0;
    out[got] = 0;
    char *s = strrchr(out, '/');
    if (s)
        *s = 0;
    else
        snprintf(out, n, ".");
}

FILE *gmv_fopen(const char *path, const char *mode)
{
    return fopen(path, mode);
}

int gmv_mkdir(const char *path)
{
    return !mkdir(path, 0755) || errno == EEXIST;
}

int gmv_remove(const char *path)
{
    return !unlink(path);
}

int gmv_rename(const char *from, const char *to)
{
    struct stat st;
    if (!stat(to, &st)) {
        errno = EEXIST;
        return 0;
    }
    return !rename(from, to);
}

int gmv_replace(const char *from, const char *to)
{
    return !rename(from, to);
}

int gmv_is_file(const char *path)
{
    struct stat st;
    return !stat(path, &st) && !S_ISDIR(st.st_mode);
}

int gmv_full_path(const char *path, char *out, size_t n)
{
    char full[PATH_MAX];
    if (!realpath(path, full) || strlen(full) >= n)
        return 0;
    strcpy(out, full);
    return 1;
}

unsigned long gmv_last_error(void)
{
    return (unsigned long)errno;
}

int gmv_protect(uint32_t addr, uint32_t size, int prot)
{
    static const int unix_prot[] = {PROT_NONE, PROT_READ, PROT_READ | PROT_WRITE, PROT_READ | PROT_EXEC};
    return !mprotect((void *)(uintptr_t)addr, size, unix_prot[prot]);
}

int gmv_readable(const void *p, size_t n)
{
    static __thread char buf[4096];
    const char *a = p;
    while (n) {
        size_t k = n < sizeof buf ? n : sizeof buf;
        struct iovec to = {buf, k}, from = {(void *)a, k};
        if (process_vm_readv(getpid(), &to, 1, &from, 1, 0) != (ssize_t)k)
            return 0;
        a += k;
        n -= k;
    }
    return 1;
}

void gmv_secure_zero(void *p, size_t n)
{
    explicit_bzero(p, n);
}

int gmv_module_of(uint32_t addr, char *name, size_t n, uint32_t *base)
{
    Dl_info info;
    if (!dladdr((const void *)(uintptr_t)addr, &info) || !info.dli_fname)
        return 0;
    snprintf(name, n, "%s", info.dli_fname);
    *base = (uint32_t)(uintptr_t)info.dli_fbase;
    return 1;
}

uint32_t gmv_thread_id(void)
{
    return (uint32_t)syscall(SYS_gettid);
}

static void *thread_start(void *fn)
{
    ((void (*)(void))fn)();
    return NULL;
}

int gmv_thread_run(void (*fn)(void), int wait)
{
    pthread_t t;
    if (pthread_create(&t, NULL, thread_start, (void *)fn))
        return 0;
    if (wait)
        pthread_join(t, NULL);
    else
        pthread_detach(t);
    return 1;
}

void gmv_sleep_forever(void)
{
    for (;;)
        pause();
}

void gmv_exit(int code)
{
    _exit(code);
}

extern bool SDL_ShowSimpleMessageBox(unsigned flags, const char *title, const char *message, void *window)
    __attribute__((weak));

#define ALERT_COLS 76

static void wrap_text(char *s)
{
    char *start = s, *space = NULL;
    for (; *s; s++) {
        if (*s == '\n') {
            start = s + 1;
            space = NULL;
        } else if (*s == ' ')
            space = s;
        if (space && s - start >= ALERT_COLS) {
            *space = '\n';
            start = space + 1;
            space = NULL;
        }
    }
}

void gmv_alert(const char *text, int on_top)
{
    char box[2048];
    (void)on_top;
    fprintf(stderr, "%s\n", text);
    snprintf(box, sizeof box, "%s", text);
    wrap_text(box);
    if (SDL_ShowSimpleMessageBox)
        SDL_ShowSimpleMessageBox(0x10u , GMV_GAME_NAME, box, NULL);
}

int gmv_tool_start(const char *const *argv, int *fd)
{
    int p[2], err;
    pid_t pid;
    posix_spawn_file_actions_t fa;
    *fd = -1;
    if (pipe2(p, O_CLOEXEC))
        return -1;
    if ((err = posix_spawn_file_actions_init(&fa)) != 0) {
        close(p[0]);
        close(p[1]);
        errno = err;
        return -1;
    }
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, p[1], 1);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    size_t n = 0, k = 0;
    while (environ[n])
        n++;
    char *env[n + 1];
    for (size_t i = 0; i < n; i++)
        if (strncmp(environ[i], "LD_LIBRARY_PATH=", 16) && strncmp(environ[i], "LD_PRELOAD=", 11))
            env[k++] = environ[i];
    env[k] = NULL;
    err = posix_spawnp(&pid, argv[0], &fa, NULL, (char *const *)argv, env);
    posix_spawn_file_actions_destroy(&fa);
    close(p[1]);
    if (err) {
        close(p[0]);
        errno = err;
        return -1;
    }
    *fd = p[0];
    return (int)pid;
}

int gmv_http_get(const char *url, const char *accept, const char *path, int timeout_ms, volatile long *got,
                 volatile int *cancel)
{
    char secs[16], head[160], code[8];
    snprintf(secs, sizeof secs, "%d", (timeout_ms + 999) / 1000);
    snprintf(head, sizeof head, "Accept: %s", accept);
    char *argv[] = {"curl", "-sSL", "--proto", "=https", "--proto-redir", "=https", "--connect-timeout", secs,
                    "--speed-limit", "1", "--speed-time", secs, "-A", "GangstarMV-PC-Port", "-H", head, "-w",
                    "%{http_code}", "-o", (char *)path, (char *)url, NULL};
    int status = 0, r, out;
    if (strncmp(url, "https://", 8))
        return GMV_HTTP_FAILED;
    pid_t pid = gmv_tool_start((const char *const *)argv, &out);
    if (pid < 0)
        return errno == ENOENT ? GMV_HTTP_NO_CLIENT : GMV_HTTP_FAILED;
    for (;;) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid)
            break;
        if (w < 0 && errno != EINTR) {
            status = -1;
            break;
        }
        if (*cancel) {
            kill(pid, SIGTERM);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
                ;
            close(out);
            unlink(path);
            return GMV_HTTP_CANCELLED;
        }
        struct stat st;
        if (got && !stat(path, &st))
            *got = (long)st.st_size;
        usleep(50000);
    }
    ssize_t n = read(out, code, sizeof code - 1);
    close(out);
    code[n > 0 ? n : 0] = 0;
    int http = 0;
    for (const char *c = code; *c >= '0' && *c <= '9'; c++)
        http = http * 10 + (*c - '0');
    r = status == -1 || !WIFEXITED(status) || WEXITSTATUS(status) || http <= 0 ? GMV_HTTP_FAILED
        : http == 200                                                         ? GMV_HTTP_OK
                                                                               : http;
    if (r)
        unlink(path);
    return r;
}

int gmv_spawn(const char *exe)
{
    char dir[GMV_PATH_MAX];
    char *argv[] = {(char *)exe, NULL};
    pid_t pid;
    snprintf(dir, sizeof dir, "%s", exe);
    char *cut = strrchr(dir, '/');
    if (cut) {
        *cut = 0;
        if (chdir(dir))
            return 0;
    }
    return !posix_spawn(&pid, exe, NULL, NULL, argv, environ);
}

void gmv_release_cursor(void)
{
}

void gmv_platform_early(void)
{
}

void gmv_platform_log_start(void)
{
}

/* 0x10000 */
void gmv_platform_address_space(gmv_check_fn check)
{
    void *want = (void *)(uintptr_t)GMV_RESERVE_START;
    size_t size = GMV_RESERVE_END - GMV_RESERVE_START;
    void *got = mmap(want, size, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    int err = errno;
    if (!check(got == want, "game range 0x%08x..0x%08x reserved", GMV_RESERVE_START, GMV_RESERVE_END)) {
        gmv_log("       mmap gave 0x%08x, error %d. Something holds the range, or vm.mmap_min_addr is above 0x%x "
                "(see /proc/sys/vm/mmap_min_addr), or the system forbids writable code (SELinux's execmem)\n",
                (unsigned)(uintptr_t)got, err, GMV_RESERVE_START);
        if (got != MAP_FAILED)
            munmap(got, size);
    }
    check(!(personality(0xffffffffu) & READ_IMPLIES_EXEC), "readable memory is not executable (stray jumps must fault)");
}
#endif
