#define _GNU_SOURCE
#include "prism.h"
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#ifdef PRISM_TEST
#define LABEL "TEST-SCALAR"
#else
#define LABEL "CDSP-V75"
#endif

static uint64_t us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

/* Require a nonzero known motion field. Merely opening the skel is not success. */
static int check_motion(void) {
    Request r = {PRSM, FLOW_Y, 128, 24, 3, 0};
    uint8_t prev[256*24] = {0}, cur[256*24] = {0};
    int16_t mv[120] = {0};
    uint8_t *out = (uint8_t *)mv;
    uint32_t seed = 2026;
    for (int y=0; y<24; ++y) for (int x=0; x<128; ++x) {
        seed = seed * 1664525u + 1013904223u;
        prev[y*256+MAX_R+x] = seed >> 24;
    }
    for (int y=0; y<24; ++y)
        memcpy(cur+y*256+MAX_R+2, prev+y*256+MAX_R, 126);
    uint64_t t = us();
    if (backend_flow(&r, cur, prev, out)) return -1;
    for (int i=1; i<48; ++i) {
        if (i%16 && (mv[2*i] != -32 || mv[2*i+1] != 0 || out[192+i] != 255)) {
            fprintf(stderr, "prismd: %s self-test mismatch at %d (%d,%d)\n", LABEL, i, mv[2*i], mv[2*i+1]);
            return -1;
        }
    }
    fprintf(stderr, "prismd: %s self-test dx=-32 dy=0 conf=255 rpc_us=%llu\n", LABEL, (unsigned long long)(us()-t));
    return 0;
}

#if defined(__ANDROID__) || defined(PRISM_TEST)
static int transfer(int fd, void *ptr, size_t n, int writing) {
    uint8_t *p = ptr;
    uint64_t deadline = us() + 150000;
    while (n) {
        int64_t left = (int64_t)deadline - (int64_t)us();
        struct pollfd f = {.fd=fd, .events=writing ? POLLOUT : POLLIN};
        if (left <= 0 || poll(&f, 1, (left+999)/1000) <= 0) return -1;
        ssize_t k = writing ? send(fd, p, n, MSG_NOSIGNAL | MSG_DONTWAIT) : recv(fd, p, n, MSG_DONTWAIT);
        if (k < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (k <= 0) return -1;
        n -= k; p += k;
    }
    return 0;
}

typedef struct {
    uint8_t *prev;
    uint32_t w, h, calls, peak_us;
    uint64_t total_us;
} Client;

/* One line per completed stream, not per frame. Count only timed flow
 * replies actually written in full. A reset or a ping is not DSP work. */
static void close_client(struct pollfd *peer, Client *c) {
    if (c->calls)
        fprintf(stderr, "prismd: %s client last=%ux%u timed_replies=%u avg_rpc_us=%llu peak_rpc_us=%u\n",
                LABEL, c->w, c->h, c->calls, (unsigned long long)(c->total_us / c->calls), c->peak_us);
    close(peer->fd);
    peer->fd = -1;
    free(c->prev);
    *c = (Client){0};
}

/* One DSP invocation at a time. No cross-client frame history. */
static int process(int fd, Client *c) {
    Request r;
    Response s = {.magic=PRSM};
    if (transfer(fd, &r, sizeof(r), 0) || r.magic != PRSM) return -1;
    if (r.cmd == PING) return transfer(fd, &s, sizeof(s), 1);
    if (!valid(&r)) {
        s.status = r.cmd == FLOW_Y ? -EINVAL : -ENOTSUP;
        transfer(fd, &s, sizeof(s), 1);
        return -1;
    }
    uint64_t start = us();
    size_t count = blocks(&r), bytes = r.w * r.h;
    uint8_t *data = malloc(bytes), *cur = calloc(1, plane(&r)), *out = calloc(count, 5);
    int result = -1;
    if (!data || !cur || !out || transfer(fd, data, bytes, 0)) goto done;
    for (uint32_t y=0; y<r.h; ++y) memcpy(cur + y*stride(&r) + MAX_R, data + y*r.w, r.w);
    if (!(r.flags & RESET) && c->prev && c->w == r.w && c->h == r.h) {
        uint64_t t = us();
        if (backend_flow(&r, cur, c->prev, out)) {
            s.status = -EIO;
            transfer(fd, &s, sizeof(s), 1);
            result = -2; /* stop publishing a broken backend */
            goto done;
        }
        s.dsp_us = (uint32_t)(us()-t); /* host-timed synchronous RPC, not a DSP cycle counter */
    }
    free(c->prev); c->prev = cur; cur = NULL; c->w = r.w; c->h = r.h;
    s.mv_bytes = count*4; s.conf_bytes = count; s.rtt_us = (uint32_t)(us()-start);
    if (!transfer(fd, &s, sizeof(s), 1)) result = transfer(fd, out, count*5, 1);
    if (!result && s.dsp_us) {
        c->total_us += s.dsp_us;
        if (s.dsp_us > c->peak_us) c->peak_us = s.dsp_us;
        if ((c->calls++ % 120) == 0)
            fprintf(stderr, "prismd: %s flow %ux%u rpc_us=%u\n", LABEL, r.w, r.h, s.dsp_us);
    }
done:
    free(data); free(cur); free(out);
    return result;
}

static int serve(const char *path) {
    struct sockaddr_un addr = {.sun_family=AF_UNIX};
    if (strlen(path) >= sizeof(addr.sun_path)) return 1;
    strcpy(addr.sun_path, path);
    umask(0077);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
#ifdef __ANDROID__
    struct stat old;
    if (!lstat(path, &old) && S_ISSOCK(old.st_mode) && old.st_uid == 0) unlink(path);
#endif
    if (fd < 0 || bind(fd, (struct sockaddr *)&addr, sizeof(addr))) { perror("prismd bind"); return 1; }
#ifdef __ANDROID__
    if (chown(path, 0, 786) || chmod(path, 0660)) { perror("prismd mode"); unlink(path); return 1; }
#endif
    if (listen(fd, 4)) { perror("prismd listen"); unlink(path); return 1; }
    fprintf(stderr, "prismd: %s ready %s\n", LABEL, path);
    enum { N = 6 };
    Client c[N] = {0};
    struct pollfd f[N];
    for (int i=0; i<N; ++i) f[i] = (struct pollfd){.fd=-1, .events=POLLIN};
    f[0].fd = STDIN_FILENO; f[1].fd = fd;
    int status = 0;
    while (!status) {
        int n = poll(f, N, -1);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || f[0].revents || (f[1].revents & ~POLLIN)) break;
        for (int i=2; i<N; ++i) if (f[i].revents) {
            int rc = process(f[i].fd, &c[i]);
            if (rc) {
                close_client(&f[i], &c[i]);
                if (rc == -2) { status = 1; break; }
            }
        }
        if (f[1].revents & POLLIN) {
            int peer = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
            int i=2;
            while (i<N && f[i].fd >= 0) ++i;
            if (i<N) f[i].fd = peer; else if (peer >= 0) close(peer);
        }
    }
    close(fd);
    for (int i=2; i<N; ++i) if (f[i].fd >= 0) close_client(&f[i], &c[i]);
    unlink(path);
    return status;
}
#endif

int main(int argc, char **argv) {
#ifdef __ANDROID__
    extern int android_prepare(void);
    if (argc != 1 || android_prepare()) { perror("prismd prepare"); return 1; }
    (void)argv;
#elif defined(PRISM_TEST)
    if (argc != 2 || !strstr(argv[1], "/test-only.sock")) return 64;
#else
    if (argc != 2 || strcmp(argv[1], "--probe")) return 64;
#endif
    if (backend_open()) return 2;
    int rc = check_motion();
#ifdef __ANDROID__
    if (!rc) rc = serve("/data/local/anland-prism/prismd.sock");
#elif defined(PRISM_TEST)
    if (!rc) rc = serve(argv[1]);
#endif
    backend_close();
    return rc ? 3 : 0;
}
