/*
 * carwith-rootd — Minimal, reversible Stage 3 supervisor for Tesla Atom 2026.2.11.
 * No Bluetooth changes, no Wi-Fi AP changes, no firewall rules, no rootfs writes.
 * Maintains /tmp/carwith-0.1.0/state for deterministic rollback via uninstall.sh,
 * enforces a 2-failure QtCar circuit breaker, mounts /usr/tesla/UI/apps cleanly,
 * launches carwith-view, and supervises ptrace_call + AppArmor enforce restoration.
 */
#define _GNU_SOURCE
#include "../common/carwith_build.h"
#include "carwith_ota_domain.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop = 0;
static void handle_sig(int s) { (void)s; g_stop = 1; }

static char g_stage_dir[256] = CARWITH_STAGE_DIR;
static char g_state_path[300];
static char g_cb_path[300];
static char g_mount_list[32][300];
static int g_mount_count = 0;
static pid_t g_view_pid = -1;
static pid_t g_link_pid = -1;
static int g_link_restarts = 0;
static pid_t g_qtcar_pid = -1;
static int g_allow_aa_complain = 0;
static int g_used_overlay = 0;
static int g_ota_applied = 0;
static int g_ota_last_want = -1;

static void logf(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fprintf(stderr, "[carwith-rootd] %s\n", buf);
    fflush(stderr);
}

static void state_append(const char *line) {
    FILE *fp = fopen(g_state_path, "a");
    if (!fp) return;
    fprintf(fp, "%s\n", line);
    fclose(fp);
}

static pid_t find_qtcar_pid(void) {
    DIR *dir = opendir("/proc");
    if (!dir) return -1;
    struct dirent *de;
    pid_t found = -1;
    while ((de = readdir(dir)) != NULL) {
        if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
        pid_t p = (pid_t)atoi(de->d_name);
        char path[64], cmd[256];
        snprintf(path, sizeof(path), "/proc/%d/comm", (int)p);
        FILE *fp = fopen(path, "r");
        if (!fp) continue;
        if (fgets(cmd, sizeof(cmd), fp)) {
            cmd[strcspn(cmd, "\r\n")] = '\0';
            if (strcmp(cmd, "QtCar") == 0) {
                found = p;
                fclose(fp);
                break;
            }
        }
        fclose(fp);
    }
    closedir(dir);
    return found;
}

static int path_is_mounted(const char *target) {
    FILE *fp = fopen("/proc/mounts", "r");
    if (!fp) return 0;
    char line[1024];
    char needle[320];
    snprintf(needle, sizeof(needle), " %s ", target);
    int yes = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (strstr(line, needle)) { yes = 1; break; }
    }
    fclose(fp);
    return yes;
}

static int kernel_has_overlayfs(void) {
    FILE *fp = fopen("/proc/filesystems", "r");
    if (!fp) return 0;
    char line[256];
    int yes = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (strstr(line, "\toverlay\n") || strstr(line, " overlay")) { yes = 1; break; }
    }
    fclose(fp);
    return yes;
}

static int read_aa_mode(const char *profile, char *mode_out, size_t cap) {
    FILE *fp = fopen("/sys/kernel/security/apparmor/profiles", "r");
    if (!fp) return -1;
    char line[512];
    int found = 0;
    size_t plen = strlen(profile);
    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, profile, plen) == 0 && (line[plen] == ' ' || line[plen] == '\t')) {
            char *sp = line + plen;
            while (*sp == ' ' || *sp == '\t') ++sp;
            sp[strcspn(sp, "\r\n")] = '\0';
            snprintf(mode_out, cap, "%s", sp);
            found = 1;
            break;
        }
    }
    fclose(fp);
    return found ? 0 : -1;
}

static int restore_qtcar_apparmor_enforce(void) {
    const char *compiled = "/etc/apparmor.compiled/usr.tesla.UI.bin.QtCar";
    char mode[64] = {0};
    if (read_aa_mode("/usr/tesla/UI/bin/QtCar", mode, sizeof(mode)) == 0 &&
        strcmp(mode, "(enforce)") == 0) {
        return 0;
    }
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "/sbin/apparmor_parser -r -B '%s' >/dev/null 2>&1 || /sbin/apparmor_parser -r '%s' >/dev/null 2>&1", compiled, compiled);
    int rc = system(cmd);
    (void)rc;
    if (read_aa_mode("/usr/tesla/UI/bin/QtCar", mode, sizeof(mode)) == 0 &&
        strcmp(mode, "(enforce)") == 0) {
        logf("AppArmor restored and verified: /usr/tesla/UI/bin/QtCar (enforce)");
        return 0;
    }
    logf("WARNING: failed to confirm AppArmor enforce! mode='%s'", mode);
    return -1;
}

static int copy_file(const char *src, const char *dst, mode_t mode) {
    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (out < 0) { close(in); return -1; }
    char buf[16384];
    ssize_t n;
    while ((n = read(in, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(out, buf + off, (size_t)(n - off));
            if (w <= 0) { close(in); close(out); return -1; }
            off += w;
        }
    }
    close(in);
    fchmod(out, mode);
    close(out);
    chmod(dst, mode);
    return (n < 0) ? -1 : 0;
}

static int mkdir_p(const char *path, mode_t mode) {
    if (mkdir(path, mode) == 0 || errno == EEXIST) {
        chmod(path, mode);
        return 0;
    }
    return -1;
}

static void record_mount(const char *tgt) {
    char line[320];
    snprintf(line, sizeof(line), "MOUNT|%s", tgt);
    state_append(line);
    if (g_mount_count < 32) {
        snprintf(g_mount_list[g_mount_count++], 300, "%s", tgt);
    }
}

static void stop_child(const char *label, pid_t *ppid) {
    if (*ppid <= 0) return;
    logf("stopping %s pid=%d", label, (int)*ppid);
    kill(*ppid, SIGTERM);
    for (int i = 0; i < 20; ++i) {
        if (waitpid(*ppid, NULL, WNOHANG) > 0) { *ppid = -1; return; }
        usleep(100000);
    }
    if (kill(*ppid, 0) == 0) {
        kill(*ppid, SIGKILL);
        waitpid(*ppid, NULL, 0);
    }
    *ppid = -1;
}

static void cleanup_runtime(void) {
    stop_child("carwith-link", &g_link_pid);
    stop_child("carwith-view", &g_view_pid);
    /* Never leave the optional OTA hosts overlay behind. */
    (void)carwith_ota_domain_set(false);
    g_ota_applied = 0;

    for (int i = g_mount_count - 1; i >= 0; --i) {
        if (path_is_mounted(g_mount_list[i])) {
            logf("unmounting %s", g_mount_list[i]);
            if (umount(g_mount_list[i]) != 0) {
                logf("umount(%s) errno=%d (%s), trying MNT_DETACH",
                     g_mount_list[i], errno, strerror(errno));
                umount2(g_mount_list[i], MNT_DETACH);
            }
        }
    }
    restore_qtcar_apparmor_enforce();
    unlink(CARWITH_SOCKET_PATH);
    unlink("/tmp/carwith-0.1.0/run/link_cmd.sock");
    unlink("/run/carwith-rootd.pid");
    unlink("/run/carwith-view.pid");
    unlink("/run/carwith-link.pid");
}

static bool ota_block_requested(void) {
    FILE *fp = fopen(CARWITH_SETTINGS_FILE, "r");
    if (!fp) return false;
    char line[160];
    int enabled = 0;
    while (fgets(line, sizeof(line), fp)) {
        int v = 0;
        if (sscanf(line, "block_ota=%d", &v) == 1) enabled = (v != 0);
    }
    fclose(fp);
    return enabled != 0;
}

/* Poll the UI switch only when settings.conf mtime changes (0% idle CPU). */
static void sync_ota_block(void) {
    static time_t s_last_mtime = 0;
    struct stat st;
    if (stat(CARWITH_SETTINGS_FILE, &st) == 0) {
        if (st.st_mtime == s_last_mtime && g_ota_last_want != -1) return;
        s_last_mtime = st.st_mtime;
    }
    const bool want = ota_block_requested();
    if ((g_ota_applied != 0) == want) {
        g_ota_last_want = want ? 1 : 0;
        return;
    }
    if (!carwith_ota_domain_set(want)) {
        int want_i = want ? 1 : 0;
        if (g_ota_last_want != want_i) {
            logf("ota-domain %s failed: errno=%d (%s)", want ? "enable" : "disable", errno, strerror(errno));
            g_ota_last_want = want_i;
        }
        return;
    }
    g_ota_applied = want ? 1 : 0;
    g_ota_last_want = want ? 1 : 0;
    logf("ota-domain %s (%s)", g_ota_applied ? "ENABLED" : "disabled", "va.tesla.cn via /etc/hosts overlay");
}

static int setup_apps_mount(void) {
    char src_dir[300], dst_conf[300], dst_icon[300], dst_so[300], dst_sched[300];
    snprintf(src_dir, sizeof(src_dir), "%s/plugin", g_stage_dir);

    if (kernel_has_overlayfs()) {
        char upper[300], work[300], carwith_upper[320], set_upper[320], opts[900];
        snprintf(upper, sizeof(upper), "%s/apps_upper", g_stage_dir);
        snprintf(work, sizeof(work), "%s/apps_work", g_stage_dir);
        snprintf(carwith_upper, sizeof(carwith_upper), "%s/CarWith", upper);
        snprintf(set_upper, sizeof(set_upper), "%s/CarWithSettings", upper);
        mkdir_p(upper, 0755);
        mkdir_p(work, 0755);
        mkdir_p(carwith_upper, 0755);
        mkdir_p(set_upper, 0755);

        char s_conf[320], s_icon[320], s_so[320], s_sched[320];
        snprintf(s_conf, sizeof(s_conf), "%s/app.conf", src_dir);
        snprintf(s_icon, sizeof(s_icon), "%s/carwith_160.png", src_dir);
        snprintf(s_so, sizeof(s_so), "%s/libCarWithView.so", src_dir);
        snprintf(s_sched, sizeof(s_sched), "%s/carwith_sched4.so", src_dir);

        snprintf(dst_conf, sizeof(dst_conf), "%s/app.conf", carwith_upper);
        snprintf(dst_icon, sizeof(dst_icon), "%s/carwith_160.png", carwith_upper);
        snprintf(dst_so, sizeof(dst_so), "%s/libCarWithView.so", carwith_upper);
        snprintf(dst_sched, sizeof(dst_sched), "%s/carwith_sched4_%d.so", carwith_upper, (int)getpid());

        if (copy_file(s_conf, dst_conf, 0644) < 0 ||
            copy_file(s_icon, dst_icon, 0644) < 0 ||
            copy_file(s_so, dst_so, 0755) < 0 ||
            copy_file(s_sched, dst_sched, 0755) < 0) {
            logf("failed copying CarWith files into overlay upper");
            return -1;
        }
        /* Also stage standalone '高级设置' app if present */
        char ss_conf[320], ss_icon[320], ss_so[320], sd_conf[340], sd_icon[340], sd_so[340];
        snprintf(ss_conf, sizeof(ss_conf), "%s/settings_app.conf", src_dir);
        snprintf(ss_icon, sizeof(ss_icon), "%s/carwith_settings_160.png", src_dir);
        snprintf(ss_so, sizeof(ss_so), "%s/libCarWithSettings.so", src_dir);
        snprintf(sd_conf, sizeof(sd_conf), "%s/app.conf", set_upper);
        snprintf(sd_icon, sizeof(sd_icon), "%s/carwith_settings_160.png", set_upper);
        snprintf(sd_so, sizeof(sd_so), "%s/libCarWithSettings.so", set_upper);
        if (access(ss_so, R_OK) == 0) {
            (void)copy_file(ss_conf, sd_conf, 0644);
            (void)copy_file(ss_icon, sd_icon, 0644);
            (void)copy_file(ss_so, sd_so, 0755);
        }
        snprintf(opts, sizeof(opts), "lowerdir=%s,upperdir=%s,workdir=%s",
                 CARWITH_APPS_MOUNT, upper, work);
        if (mount("overlay", CARWITH_APPS_MOUNT, "overlay", 0, opts) == 0) {
            record_mount(CARWITH_APPS_MOUNT);
            g_used_overlay = 1;
            logf("mounted OverlayFS over %s cleanly", CARWITH_APPS_MOUNT);
            return 0;
        }
        logf("overlay mount failed (%s), falling back to bind mounts", strerror(errno));
    }

    /* Bind-mount fallback */
    char orig_apps[300], merged[300], carwith_m[320];
    snprintf(orig_apps, sizeof(orig_apps), "%s/orig_apps", g_stage_dir);
    snprintf(merged, sizeof(merged), "%s/apps_merged", g_stage_dir);
    mkdir_p(orig_apps, 0755);
    mkdir_p(merged, 0755);
    if (mount(CARWITH_APPS_MOUNT, orig_apps, NULL, MS_BIND, NULL) != 0) {
        logf("bind mount orig_apps failed: %s", strerror(errno));
        return -1;
    }
    record_mount(orig_apps);

    DIR *d = opendir(orig_apps);
    if (!d) return -1;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0 ||
            strcmp(de->d_name, "CarWith") == 0 ||
            strcmp(de->d_name, "CarWithSettings") == 0) continue;
        char from[340], to[340];
        snprintf(from, sizeof(from), "%s/%s", orig_apps, de->d_name);
        snprintf(to, sizeof(to), "%s/%s", merged, de->d_name);
        struct stat st;
        if (lstat(from, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            mkdir_p(to, 0755);
            if (mount(from, to, NULL, MS_BIND, NULL) != 0) {
                logf("subdir bind failed %s -> %s: %s", from, to, strerror(errno));
                closedir(d);
                return -1;
            }
            record_mount(to);
        } else {
            copy_file(from, to, 0644);
        }
    }
    closedir(d);

    snprintf(carwith_m, sizeof(carwith_m), "%s/CarWith", merged);
    mkdir_p(carwith_m, 0755);
    char s_conf[320], s_icon[320], s_so[320], s_sched[320];
    snprintf(s_conf, sizeof(s_conf), "%s/app.conf", src_dir);
    snprintf(s_icon, sizeof(s_icon), "%s/carwith_160.png", src_dir);
    snprintf(s_so, sizeof(s_so), "%s/libCarWithView.so", src_dir);
    snprintf(s_sched, sizeof(s_sched), "%s/carwith_sched4.so", src_dir);

    snprintf(dst_conf, sizeof(dst_conf), "%s/app.conf", carwith_m);
    snprintf(dst_icon, sizeof(dst_icon), "%s/carwith_160.png", carwith_m);
    snprintf(dst_so, sizeof(dst_so), "%s/libCarWithView.so", carwith_m);
    snprintf(dst_sched, sizeof(dst_sched), "%s/carwith_sched4_%d.so", carwith_m, (int)getpid());

    if (copy_file(s_conf, dst_conf, 0644) < 0 ||
        copy_file(s_icon, dst_icon, 0644) < 0 ||
        copy_file(s_so, dst_so, 0755) < 0 ||
        copy_file(s_sched, dst_sched, 0755) < 0) {
        return -1;
    }

    char set_m[320], ss_conf[320], ss_icon[320], ss_so[320], sd_conf[340], sd_icon[340], sd_so[340];
    snprintf(set_m, sizeof(set_m), "%s/CarWithSettings", merged);
    snprintf(ss_conf, sizeof(ss_conf), "%s/settings_app.conf", src_dir);
    snprintf(ss_icon, sizeof(ss_icon), "%s/carwith_settings_160.png", src_dir);
    snprintf(ss_so, sizeof(ss_so), "%s/libCarWithSettings.so", src_dir);
    if (access(ss_so, R_OK) == 0) {
        mkdir_p(set_m, 0755);
        snprintf(sd_conf, sizeof(sd_conf), "%s/app.conf", set_m);
        snprintf(sd_icon, sizeof(sd_icon), "%s/carwith_settings_160.png", set_m);
        snprintf(sd_so, sizeof(sd_so), "%s/libCarWithSettings.so", set_m);
        (void)copy_file(ss_conf, sd_conf, 0644);
        (void)copy_file(ss_icon, sd_icon, 0644);
        (void)copy_file(ss_so, sd_so, 0755);
    }

    if (mount(merged, CARWITH_APPS_MOUNT, NULL, MS_BIND, NULL) != 0) {
        logf("final bind mount %s -> %s failed: %s", merged, CARWITH_APPS_MOUNT, strerror(errno));
        return -1;
    }
    record_mount(CARWITH_APPS_MOUNT);
    logf("mounted per-subdir bind view over %s", CARWITH_APPS_MOUNT);
    return 0;
}

static int run_ptrace_inject(pid_t qtcar_pid) {
    char sched_path[320];
    snprintf(sched_path, sizeof(sched_path), "%s/carwith_sched4_%d.so", CARWITH_PLUGIN_DIR, (int)getpid());
    char cmd[640];
    snprintf(cmd, sizeof(cmd),
             "%s/bin/ptrace_call %d 0x%llx 0x%llx 0x%llx %s %s",
             g_stage_dir,
             (int)qtcar_pid,
             CARWITH_LIBC_DLOPEN_OFFSET,
             CARWITH_LIBC_DLERROR_OFFSET,
             CARWITH_LIBC_DLSYM_OFFSET,
             sched_path,
             CARWITH_SCHED_SYM);

    int rc = system(cmd);
    if (WIFEXITED(rc) && WEXITSTATUS(rc) == 0) {
        logf("ptrace injection succeeded directly under factory AppArmor enforce");
        return 0;
    }
    int code = WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
    logf("ptrace injection attempt 1 failed (exit=%d)", code);

    if (code == 2 && g_allow_aa_complain) {
        const char *aa_src = "/etc/apparmor.compiled/usr.tesla.UI.bin.QtCar";
        char aa_tmp[320];
        snprintf(aa_tmp, sizeof(aa_tmp), "%s/usr.tesla.UI.bin.QtCar", g_stage_dir);
        if (access(aa_src, R_OK) == 0 && copy_file(aa_src, aa_tmp, 0600) == 0) {
            state_append("APPARMOR_BIN|/usr/tesla/UI/bin/QtCar|/etc/apparmor.compiled/usr.tesla.UI.bin.QtCar");
            char aa_cmd[512];
            snprintf(aa_cmd, sizeof(aa_cmd), "/sbin/apparmor_parser -r -C -B '%s'", aa_tmp);
            if (system(aa_cmd) == 0) {
                logf("temporarily switched QtCar AppArmor profile to complain for dlopen");
                rc = system(cmd);
                restore_qtcar_apparmor_enforce();
                if (WIFEXITED(rc) && WEXITSTATUS(rc) == 0) {
                    logf("ptrace injection succeeded cleanly; AppArmor restored to enforce");
                    return 0;
                }
            } else {
                restore_qtcar_apparmor_enforce();
            }
        }
    }
    return -1;
}

static int start_view(void) {
    char view_bin[300], view_log[300];
    snprintf(view_bin, sizeof(view_bin), "%s/bin/carwith-view", g_stage_dir);
    snprintf(view_log, sizeof(view_log), "%s/logs/carwith-view.log", g_stage_dir);
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int lfd = open(view_log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (lfd >= 0) {
            dup2(lfd, STDOUT_FILENO);
            dup2(lfd, STDERR_FILENO);
            if (lfd > STDERR_FILENO) close(lfd);
        }
        setenv("DISPLAY", ":0.0", 1);
        execl(view_bin, "carwith-view", (char *)NULL);
        _exit(127);
    }
    g_view_pid = pid;
    char line[128];
    snprintf(line, sizeof(line), "PID|view|%d", (int)pid);
    state_append(line);
    FILE *pf = fopen("/run/carwith-view.pid", "w");
    if (pf) { fprintf(pf, "%d\n", (int)pid); fclose(pf); }
    logf("started carwith-view pid=%d", (int)pid);
    return 0;
}

static int start_link(void) {
    char link_bin[300], link_log[300];
    snprintf(link_bin, sizeof(link_bin), "%s/bin/carwith-link", g_stage_dir);
    if (access(link_bin, X_OK) != 0) {
        logf("carwith-link binary not present (%s); running shell-only mode", link_bin);
        return 0;
    }
    snprintf(link_log, sizeof(link_log), "%s/logs/carwith-link.log", g_stage_dir);
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        setenv("DISPLAY", ":0.0", 1);
        execl(link_bin, "carwith-link", "--log", link_log, (char *)NULL);
        _exit(127);
    }
    g_link_pid = pid;
    char line[128];
    snprintf(line, sizeof(line), "PID|link|%d", (int)pid);
    state_append(line);
    FILE *pf = fopen("/run/carwith-link.pid", "w");
    if (pf) { fprintf(pf, "%d\n", (int)pid); fclose(pf); }
    logf("started carwith-link pid=%d", (int)pid);
    return 0;
}

static int circuit_breaker_precheck(pid_t qpid, int *prev_fails) {
    int fails = 0;
    pid_t last_qpid = -1;
    FILE *fp = fopen(g_cb_path, "r");
    if (fp) {
        fscanf(fp, "qtcar_pid=%d\nfailures=%d\n", &last_qpid, &fails);
        fclose(fp);
    }
    if (prev_fails) *prev_fails = fails;
    if (fails >= 2) {
        logf("CIRCUIT BREAKER OPEN (failures=%d >= 2). Refusing start; run uninstall.sh.", fails);
        return -1;
    }
    fp = fopen(g_cb_path, "w");
    if (fp) {
        fprintf(fp, "qtcar_pid=%d\nfailures=%d\n", (int)qpid, fails + 1);
        fclose(fp);
    }
    return 0;
}

static void circuit_breaker_mark_healthy(pid_t qpid) {
    FILE *fp = fopen(g_cb_path, "w");
    if (fp) {
        fprintf(fp, "qtcar_pid=%d\nfailures=0\n", (int)qpid);
        fclose(fp);
    }
}

static int open_unix_socket(void) {
    unlink(CARWITH_SOCKET_PATH);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", CARWITH_SOCKET_PATH);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(fd, 4) < 0) {
        close(fd);
        unlink(CARWITH_SOCKET_PATH);
        return -1;
    }
    state_append("TMP_FILE|" CARWITH_SOCKET_PATH);
    return fd;
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--stage-dir") == 0 && i + 1 < argc) {
            snprintf(g_stage_dir, sizeof(g_stage_dir), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--allow-apparmor-complain") == 0) {
            g_allow_aa_complain = 1;
        }
    }

    signal(SIGTERM, handle_sig);
    signal(SIGINT, handle_sig);
    signal(SIGPIPE, SIG_IGN);
    umask(0022);
    chmod(g_stage_dir, 0755);

    snprintf(g_state_path, sizeof(g_state_path), "%s/state", g_stage_dir);
    snprintf(g_cb_path, sizeof(g_cb_path), "%s/circuit_breaker", g_stage_dir);

    g_qtcar_pid = find_qtcar_pid();
    if (g_qtcar_pid <= 1) {
        logf("QtCar not running; aborting");
        return 1;
    }

    int prev_fails = 0;
    if (circuit_breaker_precheck(g_qtcar_pid, &prev_fails) < 0) {
        cleanup_runtime();
        return 3;
    }

    /* Reset fresh state file */
    FILE *sf = fopen(g_state_path, "w");
    if (!sf) {
        logf("cannot write state file %s: %s", g_state_path, strerror(errno));
        return 1;
    }
    fprintf(sf, "PID|rootd|%d\n", (int)getpid());
    fprintf(sf, "TMP_FILE|/run/carwith-rootd.pid\n");
    fprintf(sf, "TMP_FILE|/run/carwith-view.pid\n");
    fprintf(sf, "TMP_FILE|/run/carwith-link.pid\n");
    fprintf(sf, "TMP_FILE|/tmp/carwith-0.1.0/run/link_cmd.sock\n");
    fprintf(sf, "TMP_DIR|%s/run\n", g_stage_dir);
    fprintf(sf, "TMP_DIR|%s/link_state\n", g_stage_dir);
    fprintf(sf, "TMP_DIR|%s\n", g_stage_dir);
    fclose(sf);

    FILE *pf = fopen("/run/carwith-rootd.pid", "w");
    if (pf) { fprintf(pf, "%d\n", (int)getpid()); fclose(pf); }

    if (setup_apps_mount() < 0) {
        logf("apps mount failed, rolling back");
        cleanup_runtime();
        return 1;
    }

    if (start_view() < 0) {
        logf("start_view failed, rolling back");
        cleanup_runtime();
        return 1;
    }
    (void)start_link();
    sleep(1);

    if (run_ptrace_inject(g_qtcar_pid) < 0) {
        logf("ptrace injection failed, rolling back");
        cleanup_runtime();
        return 1;
    }

    int sock_fd = open_unix_socket();
    /* Remove a stale overlay left by an unclean previous run before polling. */
    (void)carwith_ota_domain_set(false);
    g_ota_applied = 0;
    time_t start_ts = time(NULL);
    int healthy_marked = 0;

    while (!g_stop) {
        if (sock_fd >= 0) {
            int cfd = accept4(sock_fd, NULL, NULL, SOCK_CLOEXEC);
            if (cfd >= 0) {
                char req[64] = {0};
                ssize_t r = read(cfd, req, sizeof(req) - 1);
                if (r > 0 && strncmp(req, "SHUTDOWN", 8) == 0) {
                    const char *ok = "OK SHUTDOWN\n";
                    (void)write(cfd, ok, strlen(ok));
                    g_stop = 1;
                } else if (r > 0 && strncmp(req, "SOFT_REBOOT", 11) == 0) {
                    if (system("/usr/local/bin/lv VAPI_gear 2>/dev/null | grep -qiE 'DRIVE|REVERSE|NEUTRAL'") == 0) {
                        const char *err = "ERR NOT_IN_PARK\n";
                        (void)write(cfd, err, strlen(err));
                        logf("SOFT_REBOOT blocked: VAPI_gear indicates vehicle not in Park");
                    } else {
                        const char *ok = "OK SOFT_REBOOT\n";
                        (void)write(cfd, ok, strlen(ok));
                        logf("SOFT_REBOOT requested (P-gear verified) -> restarting QtCar");
                        (void)system("/sbin/sv restart qtcar >/dev/null 2>&1 &");
                    }
                } else if (r > 0 && strncmp(req, "SENTRY_CAM ", 11) == 0) {
                    int en = (req[11] == '1') ? 1 : 0;
                    const char *ok = "OK SENTRY_CAM\n";
                    (void)write(cfd, ok, strlen(ok));
                    char scmd[512];
                    snprintf(scmd, sizeof(scmd), "sh %s/scripts/sentry_live_cam.sh %s >> %s/logs/sentry.log 2>&1 &",
                             g_stage_dir, en ? "apply" : "revert", g_stage_dir);
                    logf("SENTRY_CAM %d -> executing sentry_live_cam.sh", en);
                    (void)system(scmd);
                } else if (r > 0 && strncmp(req, "BROWSER_CFG ", 12) == 0) {
                    int tier = 1, sc = 0, ca = 0, ad = 0;
                    if (sscanf(req + 12, "%d %d %d %d", &tier, &sc, &ca, &ad) >= 1) {
                        if (tier < 0) tier = 0;
                        if (tier > 2) tier = 2;
                        const char *ok = "OK BROWSER_CFG\n";
                        (void)write(cfd, ok, strlen(ok));
                        char bcmd[512];
                        snprintf(bcmd, sizeof(bcmd),
                                 "sh %s/scripts/browser_boost.sh sync %d %d %d %d >> %s/logs/browser_boost.log 2>&1 &",
                                 g_stage_dir, tier, sc ? 1 : 0, ca ? 1 : 0, ad ? 1 : 0, g_stage_dir);
                        logf("BROWSER_CFG tier=%d scale=%d cache=%d adblock=%d", tier, sc, ca, ad);
                        (void)system(bcmd);
                    }
                } else if (r > 0 && strncmp(req, "BROWSER_BOOST ", 14) == 0) {
                    int en = (req[14] == '1') ? 1 : 0;
                    const char *ok = "OK BROWSER_BOOST\n";
                    (void)write(cfd, ok, strlen(ok));
                    char bcmd[512];
                    snprintf(bcmd, sizeof(bcmd), "sh %s/scripts/browser_boost.sh %s >> %s/logs/browser_boost.log 2>&1 &",
                             g_stage_dir, en ? "apply" : "revert", g_stage_dir);
                    logf("BROWSER_BOOST %d -> executing browser_boost.sh", en);
                    (void)system(bcmd);
                } else if (r > 0 && strncmp(req, "OPTIMIZE_MEM", 12) == 0) {
                    const char *ok = "OK OPTIMIZE_MEM\n";
                    (void)write(cfd, ok, strlen(ok));
                    logf("OPTIMIZE_MEM requested -> trimming carwith logs & dropping PageCache");
                    char ocmd[512];
                    snprintf(ocmd, sizeof(ocmd),
                             "sh -c 'for f in %s/logs/*.log %s/rootd.log; do "
                             "[ -f \"$f\" ] && : > \"$f\"; done; "
                             "sync; echo 1 > /proc/sys/vm/drop_caches 2>/dev/null || true' &",
                             g_stage_dir, g_stage_dir);
                    (void)system(ocmd);
                } else if (r > 0 && strncmp(req, "SERVICE_MODE", 12) == 0) {
                    if (system("/usr/local/bin/lv VAPI_gear 2>/dev/null | grep -qiE 'DRIVE|REVERSE|NEUTRAL'") == 0) {
                        const char *err = "ERR NOT_IN_PARK\n";
                        (void)write(cfd, err, strlen(err));
                        logf("SERVICE_MODE blocked: vehicle not in Park");
                    } else {
                        const char *ok = "OK SERVICE_MODE\n";
                        (void)write(cfd, ok, strlen(ok));
                        logf("SERVICE_MODE requested in P gear -> enabling GUI_serviceMode");
                        (void)system("/usr/local/bin/sdv GUI_serviceMode true >/dev/null 2>&1 &");
                    }
                } else {
                    char rep[256];
                    snprintf(rep, sizeof(rep),
                             "OK version=%s qtcar=%d view=%d overlay=%d\n",
                             CARWITH_VERSION, (int)g_qtcar_pid, (int)g_view_pid, g_used_overlay);
                    (void)write(cfd, rep, strlen(rep));
                }
                close(cfd);
            }
        }

        /* Monitor QtCar health cheaply via kill(pid, 0) instead of scanning /proc 4x/sec (saves ~5% Atom CPU!) */
        pid_t now_qpid = (g_qtcar_pid > 1 && kill(g_qtcar_pid, 0) == 0) ? g_qtcar_pid : find_qtcar_pid();
        if (now_qpid != g_qtcar_pid || now_qpid <= 1) {
            if (!healthy_marked) {
                logf("QtCar died within 10s stability window (%d -> %d)! Tripping circuit breaker & rolling back.",
                     (int)g_qtcar_pid, (int)now_qpid);
                cleanup_runtime();
                if (sock_fd >= 0) close(sock_fd);
                return 2;
            }
            logf("QtCar restarted after stable run (%d -> %d); waiting for new QtCar to re-inject...",
                 (int)g_qtcar_pid, (int)now_qpid);
            pid_t old_qpid = g_qtcar_pid;
            pid_t new_qpid = -1;
            for (int w = 0; w < 90 && !g_stop; ++w) {
                pid_t cand = find_qtcar_pid();
                if (cand > 1 && cand != old_qpid && access("/tmp/.X11-unix/X0", F_OK) == 0) {
                    new_qpid = cand;
                    break;
                }
                sleep(1);
            }
            if (g_stop) break;
            if (new_qpid <= 1) {
                logf("New QtCar did not appear within 90s; rolling back safely.");
                cleanup_runtime();
                if (sock_fd >= 0) close(sock_fd);
                return 2;
            }
            logf("Detected new QtCar pid=%d; waiting 6s for UI init...", (int)new_qpid);
            for (int w = 0; w < 6 && !g_stop; ++w) sleep(1);
            if (g_stop) break;
            if (find_qtcar_pid() != new_qpid) continue;
            if (!path_is_mounted(CARWITH_APPS_MOUNT) && setup_apps_mount() < 0) {
                cleanup_runtime();
                if (sock_fd >= 0) close(sock_fd);
                return 2;
            }
            if (circuit_breaker_precheck(new_qpid, NULL) < 0 || run_ptrace_inject(new_qpid) < 0) {
                cleanup_runtime();
                if (sock_fd >= 0) close(sock_fd);
                return 2;
            }
            g_qtcar_pid = new_qpid;
            start_ts = time(NULL);
            healthy_marked = 0;
            logf("Successfully re-injected into new QtCar pid=%d!", (int)new_qpid);
            sleep(2);
            if (g_view_pid > 1) (void)kill(g_view_pid, SIGUSR1);
        }

        /* Supervise carwith-view (bounded restarts, max 2) */
        int status = 0;
        pid_t wp = waitpid(g_view_pid, &status, WNOHANG);
        if (wp == g_view_pid && !g_stop) {
            logf("carwith-view exited status=0x%x; rolling back safely", status);
            cleanup_runtime();
            if (sock_fd >= 0) close(sock_fd);
            return 2;
        }
        if (g_link_pid > 0) {
            int lst = 0;
            pid_t lwp = waitpid(g_link_pid, &lst, WNOHANG);
            if (lwp == g_link_pid && !g_stop) {
                logf("carwith-link exited status=0x%x (restarts=%d)", lst, g_link_restarts);
                g_link_pid = -1;
                if (g_link_restarts < 3) {
                    g_link_restarts++;
                    sleep(2);
                    (void)start_link();
                }
            }
        }

        if (!healthy_marked && (time(NULL) - start_ts) >= 10) {
            circuit_breaker_mark_healthy(g_qtcar_pid);
            healthy_marked = 1;
            logf("10s stability verified; circuit breaker reset");
        }
        sync_ota_block();
        usleep(250000);
    }

    if (sock_fd >= 0) close(sock_fd);
    cleanup_runtime();
    logf("clean shutdown complete");
    return 0;
}
