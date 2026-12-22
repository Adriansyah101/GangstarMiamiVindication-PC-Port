#ifndef _WIN32
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include "shims.h"

size_t gmv_ff_read(int fd, void *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        ssize_t k = read(fd, (char *)buf + got, n - got);
        if (k > 0)
            got += (size_t)k;
        else if (k < 0 && errno == EINTR)
            continue;
        else
            break;
    }
    return got;
}

int gmv_ff_stop(int pid, int fd)
{
    if (fd >= 0)
        close(fd);
    if (pid <= 0)
        return -1;
    int st = 0;
    if (waitpid(pid, &st, WNOHANG) == 0) {
        kill(pid, SIGTERM);
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
            ;
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

char *gmv_ff_output(const char *const *argv)
{
    int fd, pid = gmv_tool_start(argv, &fd);
    if (pid < 0)
        return NULL;
    size_t cap = 4096, len = 0;
    char *s = malloc(cap);
    while (s) {
        size_t k = gmv_ff_read(fd, s + len, cap - 1 - len);
        len += k;
        if (len < cap - 1)
            break;
        char *t = realloc(s, cap * 2);
        if (!t) {
            free(s);
            s = NULL;
            break;
        }
        s = t;
        cap *= 2;
    }
    if (gmv_ff_stop(pid, fd) != 0) {
        free(s);
        errno = EIO;
        return NULL;
    }
    if (s)
        s[len] = 0;
    return s;
}
#endif
