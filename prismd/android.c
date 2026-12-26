#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <sys/file.h>

#define DSPDIR "/data/local/anland-prism-dsp"
#define IPCDIR "/data/local/anland-prism"
extern const unsigned char dsp_start[], dsp_end[];

static int directory(const char *name, gid_t gid, mode_t mode) {
    struct stat s;
    if (mkdir(name, 0700) && errno != EEXIST) return -1;
    int d = open(name, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (d < 0 || fstat(d, &s) || s.st_uid != 0 || (s.st_mode & 0022)) return -1;
    if (fchown(d, 0, gid) || fchmod(d, mode)) return -1;
    return d;
}

/* No path, UID, command or module from a launch Intent or a client.
 * Publish the directory first; publish the listener only after the CDSP check. */
int android_prepare(void) {
    if (geteuid() != 0) { errno = EPERM; return -1; }
    int d = directory(DSPDIR, 0, 0700);
    if (d < 0 || flock(d, LOCK_EX | LOCK_NB)) return -1; /* keep the lock */
    int ipc = directory(IPCDIR, 786, 0750);
    if (ipc < 0) return -1;
    close(ipc);
    const char *tmp = ".libprism.tmp";
    if (unlinkat(d, tmp, 0) && errno != ENOENT) return -1;
    int f = openat(d, tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (f < 0) return -1;
    size_t left = (size_t)(dsp_end - dsp_start);
    const unsigned char *p = dsp_start;
    while (left) {
        ssize_t n = write(f, p, left);
        if (n == -1 && errno == EINTR) continue;
        if (n <= 0) return -1;
        left -= n; p += n;
    }
    if (close(f) || renameat(d, tmp, d, "libprism_skel.so")) return -1;
    return setenv("ADSP_LIBRARY_PATH", DSPDIR ";/vendor/dsp/cdsp;/vendor/lib64/rfs/dsp;/vendor/dsp;/dsp", 1);
}
