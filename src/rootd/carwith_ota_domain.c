/*
 * Reversible hosts overlay used by the optional "block OTA" switch.
 *
 * Adapted for CarWith from allplay-tesla's GPL-3.0 rootd_domain.c
 * (https://github.com/XiaoMiku01/allplay-tesla). The design is intentionally
 * conservative: only one domain name is blackholed, the factory hosts file on
 * squashfs is never modified, and the tmpfs overlay is removed on disable or
 * on rootd shutdown. The exact overlay path and marker are verified before
 * anything is unmounted or deleted.
 */
#define _GNU_SOURCE
#include "carwith_ota_domain.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#define HOSTS "/etc/hosts"
#define OVERLAY "/run/carwith-rootd-ota.hosts"
#define MOUNTINFO "/proc/self/mountinfo"
#define DOMAIN "va.tesla.cn"
static const char marker[] = "# CarWith ota-block\n";
static const char entries[] = "\n0.0.0.0 " DOMAIN " " DOMAIN ".\n"
                              ":: " DOMAIN " " DOMAIN ".\n";

static bool trusted(const struct stat *st) {
    return S_ISREG(st->st_mode) && st->st_uid == geteuid() && !(st->st_mode & 0022);
}

/* After an interrupted run, /run/carwith-rootd-ota.hosts can be left behind
 * with no bind mount. Only reclaim it when our mount is demonstrably absent. */
static bool hosts_unmounted(void) {
    FILE *f = fopen(MOUNTINFO, "re");
    if (!f) return false;
    char *line = NULL;
    size_t capacity = 0;
    char path[64];
    bool clear = true;
    while (getline(&line, &capacity, f) > 0) {
        if (sscanf(line, "%*s %*s %*s %*s %63s", path) != 1) { clear = false; break; }
        if (!strcmp(path, HOSTS)) { clear = false; break; }
    }
    if (ferror(f)) clear = false;
    free(line);
    fclose(f);
    return clear;
}

static int inspect_overlay(bool cleanup) {
    struct stat hosts, overlay;
    if (lstat(HOSTS, &hosts)) return -1;
    if (!trusted(&hosts) || !hosts.st_nlink) { errno = EPERM; return -1; }
    if (lstat(OVERLAY, &overlay)) return errno == ENOENT ? 0 : -1;
    if (!trusted(&overlay) || (overlay.st_mode & 07777) != 0444) { errno = EPERM; return -1; }
    char buf[sizeof marker - 1];
    int fd = open(OVERLAY, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return -1;
    bool ours = read(fd, buf, sizeof buf) == (ssize_t)sizeof buf && !memcmp(buf, marker, sizeof buf);
    close(fd);
    if (!ours) { errno = EINVAL; return -1; }
    if (hosts.st_dev == overlay.st_dev && hosts.st_ino == overlay.st_ino) return 1;
    if (cleanup && overlay.st_nlink == 1 && hosts_unmounted()) return unlink(OVERLAY);
    errno = EBUSY;
    return -1;
}

int carwith_ota_domain_status(void) {
    return inspect_overlay(false);
}

static void remove_matches(char *data) {
    for (char *p = data; *p;) {
        p += strspn(p, " \t\r\n");
        if (*p == '#') { p += strcspn(p, "\n"); continue; }
        size_t len = strcspn(p, " \t\r\n#");
        if ((len == sizeof DOMAIN - 1 && !strncasecmp(p, DOMAIN, len)) ||
            (len == sizeof DOMAIN && !strncasecmp(p, DOMAIN ".", len)))
            memset(p, ' ', len);
        p += len;
    }
}

static bool install_overlay(void) {
    char data[65536 + 1];
    int fd = open(HOSTS, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat original;
    bool valid = !fstat(fd, &original) && trusted(&original);
    ssize_t n = valid ? read(fd, data, sizeof data) : -1;
    close(fd);
    if (n <= 0 || n >= (ssize_t)sizeof data || n != original.st_size || memchr(data, 0, n)) {
        errno = EINVAL;
        return false;
    }
    data[n] = 0;
    remove_matches(data);

    char tmp[] = OVERLAY ".XXXXXX";
    fd = mkostemp(tmp, O_CLOEXEC);
    if (fd < 0) return false;
    bool ok = write(fd, marker, sizeof marker - 1) == (ssize_t)sizeof marker - 1 &&
              write(fd, data, n) == n &&
              write(fd, entries, sizeof entries - 1) == (ssize_t)sizeof entries - 1 &&
              !fchmod(fd, 0444);
    if (close(fd)) ok = false;
    if (!ok || renameat2(AT_FDCWD, tmp, AT_FDCWD, OVERLAY, RENAME_NOREPLACE)) {
        int error = errno;
        unlink(tmp);
        errno = error;
        return false;
    }
    if (mount(OVERLAY, HOSTS, NULL, MS_BIND, NULL)) {
        int error = errno;
        unlink(OVERLAY);
        errno = error;
        return false;
    }
    return carwith_ota_domain_status() == 1;
}

bool carwith_ota_domain_set(bool enabled) {
    int active = inspect_overlay(!enabled);
    if (active < 0) return false;
    if (active == enabled) return true;
    if (enabled) return install_overlay();
    if (umount2(HOSTS, MNT_DETACH | UMOUNT_NOFOLLOW)) return false;
    return !unlink(OVERLAY);
}
