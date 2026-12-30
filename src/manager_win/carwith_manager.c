/*
 * Tesla CarWith Manager (Windows Standalone GUI Installer & Uninstaller)
 * Target: 2021 Tesla Model 3, Intel Atom / MCU2, firmware 2026.2.11.
 * Other model years, vehicles, and firmware versions have not been validated.
 *
 * Security & Reversibility:
 * - Zero hardcoded SSH private keys, VINs, or passwords.
 * - Uses Windows built-in OpenSSH (ssh.exe / scp.exe -O).
 * - Embeds verified carwith-stage4-0.1.0.tar.gz + boot_persist.sh + uninstall.sh + uninstall_persist.sh.
 * - Enforces user P-gear confirmation before any write/install/uninstall operation.
 * - Verifies SHA-256 on car before deploying; never touches read-only rootfs or dm-verity.
 */

#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "embedded_payload.h"

#define APP_TITLE L"Tesla CarWith \u8f66\u673a\u5b89\u88c5\u4e0e\u5378\u8f7d\u5de5\u5177 v0.1.0 (Atom 2026.2.11)"

#define IDC_EDIT_IP          101
#define IDC_EDIT_PORT        102
#define IDC_EDIT_USER        103
#define IDC_EDIT_KEY         104
#define IDC_BTN_BROWSE_KEY   105
#define IDC_EDIT_KH          106
#define IDC_BTN_BROWSE_KH    107
#define IDC_BTN_CHECK        201
#define IDC_BTN_INSTALL      202
#define IDC_BTN_STOP_ONLY    203
#define IDC_BTN_UNINSTALL    204
#define IDC_EDIT_LOG         301
#define IDC_BTN_CLEAR_LOG    302
#define IDC_BTN_COPY_LOG     303
#define IDC_STATIC_STATUS    304

#define WM_APPEND_LOG        (WM_APP + 1)
#define WM_TASK_DONE         (WM_APP + 2)

typedef enum {
    ACTION_CHECK = 1,
    ACTION_INSTALL = 2,
    ACTION_STOP_ONLY = 3,
    ACTION_UNINSTALL = 4
} manager_action_t;

typedef struct {
    manager_action_t action;
    wchar_t ip[128];
    wchar_t port[16];
    wchar_t user[64];
    wchar_t key_path[MAX_PATH];
    wchar_t kh_path[MAX_PATH];
} worker_params_t;

static HWND g_hwnd = NULL;
static HWND g_edit_ip = NULL;
static HWND g_edit_port = NULL;
static HWND g_edit_user = NULL;
static HWND g_edit_key = NULL;
static HWND g_edit_kh = NULL;
static HWND g_edit_log = NULL;
static HWND g_lbl_status = NULL;
static HWND g_btn_check = NULL;
static HWND g_btn_install = NULL;
static HWND g_btn_stop = NULL;
static HWND g_btn_uninstall = NULL;
static HFONT g_font_ui = NULL;
static HFONT g_font_bold = NULL;
static HFONT g_font_mono = NULL;
static volatile LONG g_busy = 0;

static void post_log_w(const wchar_t *msg) {
    if (!g_hwnd || !msg) return;
    size_t len = wcslen(msg) + 1;
    wchar_t *copy = (wchar_t *)malloc(len * sizeof(wchar_t));
    if (!copy) return;
    memcpy(copy, msg, len * sizeof(wchar_t));
    PostMessageW(g_hwnd, WM_APPEND_LOG, 0, (LPARAM)copy);
}

static void post_log_utf8(const char *utf8) {
    if (!utf8 || !utf8[0]) return;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (wlen <= 0) {
        wlen = MultiByteToWideChar(CP_ACP, 0, utf8, -1, NULL, 0);
        if (wlen <= 0) return;
        wchar_t *wbuf = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
        if (!wbuf) return;
        MultiByteToWideChar(CP_ACP, 0, utf8, -1, wbuf, wlen);
        PostMessageW(g_hwnd, WM_APPEND_LOG, 0, (LPARAM)wbuf);
        return;
    }
    wchar_t *wbuf = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
    if (!wbuf) return;
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wbuf, wlen);
    PostMessageW(g_hwnd, WM_APPEND_LOG, 0, (LPARAM)wbuf);
}

static void append_log_ui(const wchar_t *text) {
    if (!g_edit_log || !text) return;
    int len = GetWindowTextLengthW(g_edit_log);
    if (len > 200000) {
        SetWindowTextW(g_edit_log, L"");
        len = 0;
    }
    SendMessageW(g_edit_log, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    SendMessageW(g_edit_log, EM_REPLACESEL, FALSE, (LPARAM)text);
    SendMessageW(g_edit_log, EM_SCROLLCARET, 0, 0);
}

static void set_buttons_enabled(BOOL enabled) {
    EnableWindow(g_btn_check, enabled);
    EnableWindow(g_btn_install, enabled);
    EnableWindow(g_btn_stop, enabled);
    EnableWindow(g_btn_uninstall, enabled);
}

static BOOL write_blob_to_file(const wchar_t *path, const unsigned char *data, size_t size) {
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    size_t off = 0;
    while (off < size) {
        DWORD chunk = (size - off > 65536) ? 65536 : (DWORD)(size - off);
        DWORD written = 0;
        if (!WriteFile(h, data + off, chunk, &written, NULL) || written == 0) {
            CloseHandle(h);
            return FALSE;
        }
        off += written;
    }
    CloseHandle(h);
    return TRUE;
}

static BOOL ensure_default_known_hosts(wchar_t *out_path, size_t cap) {
    wchar_t appdata[MAX_PATH] = {0};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", appdata, MAX_PATH) == 0) {
        GetTempPathW(MAX_PATH, appdata);
    }
    wchar_t dir[MAX_PATH];
    _snwprintf(dir, MAX_PATH, L"%s\\TeslaCarWith", appdata);
    CreateDirectoryW(dir, NULL);
    _snwprintf(out_path, cap, L"%s\\known_hosts", dir);
    return TRUE;
}

static int run_cmd_capture(const wchar_t *cmdline) {
    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hRead = NULL, hWrite = NULL;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) {
        post_log_w(L"[ERR] CreatePipe failed\r\n");
        return -1;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    size_t clen = wcslen(cmdline) + 1;
    wchar_t *mut_cmd = (wchar_t *)malloc(clen * sizeof(wchar_t));
    if (!mut_cmd) {
        CloseHandle(hRead);
        CloseHandle(hWrite);
        return -1;
    }
    memcpy(mut_cmd, cmdline, clen * sizeof(wchar_t));

    BOOL ok = CreateProcessW(NULL, mut_cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    free(mut_cmd);
    CloseHandle(hWrite);

    if (!ok) {
        DWORD err = GetLastError();
        wchar_t msg[256];
        _snwprintf(msg, 256, L"[ERR] \u65e0\u6cd5\u542f\u52a8 ssh/scp \u8fdb\u7a0b (Win32 error=%lu)\uff0c\u8bf7\u786e\u8ba4 Windows \u5df2\u5b89\u88c5 OpenSSH Client\u3002\r\n", err);
        post_log_w(msg);
        CloseHandle(hRead);
        return -1;
    }

    char buf[1024];
    DWORD nread = 0;
    while (ReadFile(hRead, buf, sizeof(buf) - 1, &nread, NULL) && nread > 0) {
        buf[nread] = '\0';
        /* Convert bare \n to \r\n for Win32 EDIT control */
        char norm[2048];
        size_t j = 0;
        for (DWORD i = 0; i < nread && j + 2 < sizeof(norm); i++) {
            if (buf[i] == '\n' && (i == 0 || buf[i - 1] != '\r')) {
                norm[j++] = '\r';
            }
            norm[j++] = buf[i];
        }
        norm[j] = '\0';
        post_log_utf8(norm);
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(hRead);
    return (int)exit_code;
}

static void build_ssh_opts(const worker_params_t *p, wchar_t *out, size_t cap) {
    wchar_t kh[MAX_PATH];
    if (p->kh_path[0]) {
        wcsncpy(kh, p->kh_path, MAX_PATH - 1);
        kh[MAX_PATH - 1] = L'\0';
    } else {
        ensure_default_known_hosts(kh, MAX_PATH);
    }
    _snwprintf(out, cap,
               L"-i \"%s\" -o UserKnownHostsFile=\"%s\" -o StrictHostKeyChecking=accept-new -o BatchMode=yes -o ConnectTimeout=8",
               p->key_path, kh);
}

static int run_ssh(const worker_params_t *p, const wchar_t *remote_cmd) {
    wchar_t opts[1024];
    build_ssh_opts(p, opts, 1024);
    wchar_t cmd[4096];
    _snwprintf(cmd, 4096, L"ssh.exe %s -p %s %s@%s \"%s\"", opts, p->port, p->user, p->ip, remote_cmd);
    return run_cmd_capture(cmd);
}

static int run_scp_upload(const worker_params_t *p, const wchar_t *local_path, const wchar_t *remote_path) {
    wchar_t opts[1024];
    build_ssh_opts(p, opts, 1024);
    wchar_t cmd[4096];
    _snwprintf(cmd, 4096, L"scp.exe -O %s -P %s \"%s\" %s@%s:%s", opts, p->port, local_path, p->user, p->ip, remote_path);
    return run_cmd_capture(cmd);
}

static BOOL stage_temp_payloads(wchar_t *out_dir, size_t cap,
                                wchar_t *p_tar, wchar_t *p_boot,
                                wchar_t *p_uninst, wchar_t *p_uninst_p) {
    wchar_t tmp_base[MAX_PATH] = {0};
    GetTempPathW(MAX_PATH, tmp_base);
    _snwprintf(out_dir, cap, L"%sTeslaCarWith_%lu", tmp_base, (unsigned long)GetCurrentProcessId());
    CreateDirectoryW(out_dir, NULL);

    _snwprintf(p_tar, MAX_PATH, L"%s\\carwith-stage4-0.1.0.tar.gz", out_dir);
    _snwprintf(p_boot, MAX_PATH, L"%s\\boot.sh", out_dir);
    _snwprintf(p_uninst, MAX_PATH, L"%s\\uninstall.sh", out_dir);
    _snwprintf(p_uninst_p, MAX_PATH, L"%s\\uninstall_persist.sh", out_dir);

    if (!write_blob_to_file(p_tar, g_carwith_tarball, g_carwith_tarball_len)) return FALSE;
    if (!write_blob_to_file(p_boot, g_boot_persist_sh, g_boot_persist_sh_len)) return FALSE;
    if (!write_blob_to_file(p_uninst, g_uninstall_sh, g_uninstall_sh_len)) return FALSE;
    if (!write_blob_to_file(p_uninst_p, g_uninstall_persist_sh, g_uninstall_persist_sh_len)) return FALSE;
    return TRUE;
}

static void cleanup_temp_payloads(const wchar_t *dir,
                                  const wchar_t *p_tar, const wchar_t *p_boot,
                                  const wchar_t *p_uninst, const wchar_t *p_uninst_p) {
    DeleteFileW(p_tar);
    DeleteFileW(p_boot);
    DeleteFileW(p_uninst);
    DeleteFileW(p_uninst_p);
    RemoveDirectoryW(dir);
}

static DWORD WINAPI worker_thread_fn(LPVOID arg) {
    worker_params_t *p = (worker_params_t *)arg;
    int final_rc = 0;

    if (p->action == ACTION_CHECK) {
        post_log_w(L"========== [\u68c0\u67e5\u8fde\u63a5\u4e0e\u8f66\u673a\u73af\u5883] ==========\r\n");
        final_rc = run_ssh(p,
            L"echo '[OK] SSH \u8fde\u63a5\u6210\u529f:' $(id) 'host='$(hostname); "
            L"qpid=$(pidof QtCar 2>/dev/null | awk '{print $1}'); "
            L"echo 'QtCar PID:' ${qpid:-NONE} 'AppArmor:' $(cat /proc/${qpid:-0}/attr/current 2>/dev/null || echo N/A); "
            L"echo 'CarWith \u8fd0\u884c\u8fdb\u7a0b:'; pgrep -af 'carwith-(rootd|view|link)' 2>/dev/null || echo '  (\u672a\u8fd0\u884c)'; "
            L"echo '\u70ed\u70b9 cw0:'; iw dev cw0 info 2>/dev/null | grep -E 'type|ssid|channel' || echo '  (\u672a\u5f00\u542f)'; "
            L"echo '\u6301\u4e45\u5316\u76ee\u5f55 /opt/games/var/carwith:'; ls -lh /opt/games/var/carwith/ 2>/dev/null || echo '  (\u672a\u5b89\u88c5)'");
        if (final_rc == 0) {
            post_log_w(L"[DONE] \u73af\u5883\u68c0\u67e5\u5b8c\u6210\u3002\r\n\r\n");
        } else {
            post_log_w(L"[FAIL] SSH \u8fde\u63a5\u5931\u8d25\uff0c\u8bf7\u68c0\u67e5\u8f66\u673a IP\u3001\u7aef\u53e3\u3001\u79c1\u94a5\u8def\u5f84\u4ee5\u53ca\u7535\u8111\u4e0e\u8f66\u673a\u662f\u5426\u5728\u540c\u4e00\u5c40\u57df\u7f51\u3002\r\n\r\n");
        }
    } else if (p->action == ACTION_INSTALL) {
        post_log_w(L"========== [\u4e00\u952e\u5b89\u88c5 / \u66f4\u65b0 CarWith (\u542b\u6301\u4e45\u5316)] ==========\r\n");
        wchar_t tdir[MAX_PATH], p_tar[MAX_PATH], p_boot[MAX_PATH], p_uninst[MAX_PATH], p_uninst_p[MAX_PATH];
        if (!stage_temp_payloads(tdir, MAX_PATH, p_tar, p_boot, p_uninst, p_uninst_p)) {
            post_log_w(L"[ERR] \u91ca\u653e\u5185\u7f6e\u5b89\u88c5\u5305\u5230\u4e34\u65f6\u76ee\u5f55\u5931\u8d25\u3002\r\n");
            final_rc = 1;
        } else {
            post_log_w(L"[1/4] \u68c0\u67e5 SSH \u8fde\u63a5\u4e0e\u51c6\u5907 /opt/games/var/carwith \u76ee\u5f55...\r\n");
            final_rc = run_ssh(p, L"mkdir -p /opt/games/var/carwith && chmod 700 /opt/games/var/carwith && echo '[OK] \u76ee\u5f55\u5c31\u7eea'");
            if (final_rc == 0) {
                post_log_w(L"[2/4] \u4e0a\u4f20 CarWith \u5b89\u88c5\u5305\u4e0e\u811a\u672c (2.8 MB)...\r\n");
                if (run_scp_upload(p, p_tar, L"/opt/games/var/carwith/carwith-stage4-0.1.0.tar.gz") != 0 ||
                    run_scp_upload(p, p_boot, L"/opt/games/var/carwith/boot.sh") != 0 ||
                    run_scp_upload(p, p_uninst, L"/opt/games/var/carwith/uninstall.sh") != 0 ||
                    run_scp_upload(p, p_uninst_p, L"/opt/games/var/carwith/uninstall_persist.sh") != 0) {
                    post_log_w(L"[FAIL] \u4e0a\u4f20\u5b89\u88c5\u5305\u5931\u8d25\u3002\r\n");
                    final_rc = 1;
                }
            }
            if (final_rc == 0) {
                post_log_w(L"[3/4] \u6821\u9a8c\u5b89\u88c5\u5305 SHA-256...\r\n");
                wchar_t verify_cmd[1024];
                _snwprintf(verify_cmd, 1024,
                    L"got=$(sha256sum /opt/games/var/carwith/carwith-stage4-0.1.0.tar.gz | awk '{print $1}'); "
                    L"echo \"got=$got\"; "
                    L"if [ \"$got\" != \"%S\" ]; then echo '[ERR] SHA-256 \u6821\u9a8c\u4e0d\u5339\u914d\uff0c\u5df2\u4e2d\u6b62\uff01'; exit 1; fi; "
                    L"echo \"$got  /opt/games/var/carwith/carwith-stage4-0.1.0.tar.gz\" > /opt/games/var/carwith/carwith-stage4-0.1.0.tar.gz.sha256; "
                    L"echo '[OK] SHA-256 \u6821\u9a8c\u901a\u8fc7'",
                    g_carwith_tarball_sha256);
                final_rc = run_ssh(p, verify_cmd);
            }
            if (final_rc == 0) {
                post_log_w(L"[4/4] \u6267\u884c\u5b89\u5168\u90e8\u7f72\uff08\u5982\u5df2\u8fd0\u884c\u5219\u5148\u5e73\u6ed1\u505c\u6b62\u65e7\u7248\u518d\u542f\u52a8\u65b0\u7248\uff09...\r\n");
                final_rc = run_ssh(p,
                    L"if [ -f /tmp/carwith-0.1.0/settings.conf ]; then cp -f /tmp/carwith-0.1.0/settings.conf /opt/games/var/carwith/settings.conf; fi; "
                    L"if pidof carwith-rootd >/dev/null 2>&1; then sh /opt/games/var/carwith/uninstall.sh; fi; "
                    L"sh /opt/games/var/carwith/boot.sh; rc=$?; "
                    L"qpid=$(pidof QtCar 2>/dev/null | awk '{print $1}'); "
                    L"echo 'QtCar AppArmor:' $(cat /proc/${qpid:-0}/attr/current 2>/dev/null || echo N/A); "
                    L"exit $rc");
            }
            cleanup_temp_payloads(tdir, p_tar, p_boot, p_uninst, p_uninst_p);
            if (final_rc == 0) {
                post_log_w(L"[DONE] CarWith \u5b89\u88c5/\u66f4\u65b0\u6210\u529f\uff01\u8bf7\u5728\u8f66\u673a\u5e94\u7528\u5217\u8868\u4e2d\u67e5\u770b CarWith \u4e0e\u9ad8\u7ea7\u8bbe\u7f6e\u56fe\u6807\u3002\r\n\r\n");
            } else {
                post_log_w(L"[FAIL] \u5b89\u88c5\u8fc7\u7a0b\u51fa\u73b0\u5f02\u5e38\uff0c\u8bf7\u67e5\u770b\u4e0a\u65b9\u65e5\u5fd7\u3002\uff08\u63d0\u793a\uff1a\u82e5\u662f\u901a\u8fc7\u8f66\u673a\u70ed\u70b9 192.168.77.1 \u8986\u76d6\u5b89\u88c5\uff0c\u91cd\u542f\u70ed\u70b9\u65f6 SSH \u53ef\u80fd\u77ed\u6682\u65ad\u5f00\uff0c\u8bf7\u7b49 5 \u79d2\u540e\u70b9\u201c\u68c0\u67e5\u8fde\u63a5\u4e0e\u72b6\u6001\u201d\u786e\u8ba4\uff09\r\n\r\n");
            }
        }
    } else if (p->action == ACTION_STOP_ONLY) {
        post_log_w(L"========== [\u4ec5\u505c\u6b62 CarWith \u8fd0\u884c\uff08\u4fdd\u7559\u6301\u4e45\u5316\u6587\u4ef6\uff09] ==========\r\n");
        wchar_t tdir[MAX_PATH], p_tar[MAX_PATH], p_boot[MAX_PATH], p_uninst[MAX_PATH], p_uninst_p[MAX_PATH];
        if (stage_temp_payloads(tdir, MAX_PATH, p_tar, p_boot, p_uninst, p_uninst_p)) {
            (void)run_scp_upload(p, p_uninst, L"/tmp/carwith_uninstall_tmp.sh");
            final_rc = run_ssh(p, L"sh /tmp/carwith_uninstall_tmp.sh; rc=$?; rm -f /tmp/carwith_uninstall_tmp.sh; exit $rc");
            cleanup_temp_payloads(tdir, p_tar, p_boot, p_uninst, p_uninst_p);
        } else {
            final_rc = 1;
        }
        if (final_rc == 0) {
            post_log_w(L"[DONE] CarWith \u5df2\u505c\u6b62\uff0c\u8f66\u673a\u754c\u9762\u4e0e\u9632\u706b\u5899\u5df2\u6062\u590d\u539f\u5382\uff08/opt/games/var/carwith \u5df2\u4fdd\u7559\uff09\u3002\r\n\r\n");
        } else {
            post_log_w(L"[INFO] \u505c\u6b62\u6307\u4ee4\u5df2\u53d1\u9001\uff08\u82e5\u901a\u8fc7 192.168.77.1 \u70ed\u70b9\u8fde\u63a5\uff0c\u5173\u95ed\u70ed\u70b9\u540e SSH \u4f1a\u968f\u4e4b\u65ad\u5f00\uff0c\u5c5e\u6b63\u5e38\u73b0\u8c61\uff09\u3002\r\n\r\n");
        }
    } else if (p->action == ACTION_UNINSTALL) {
        post_log_w(L"========== [\u5f7b\u5e95\u5378\u8f7d CarWith \u5e76\u6062\u590d\u539f\u5382] ==========\r\n");
        wchar_t tdir[MAX_PATH], p_tar[MAX_PATH], p_boot[MAX_PATH], p_uninst[MAX_PATH], p_uninst_p[MAX_PATH];
        if (stage_temp_payloads(tdir, MAX_PATH, p_tar, p_boot, p_uninst, p_uninst_p)) {
            (void)run_scp_upload(p, p_uninst, L"/tmp/carwith_uninstall_tmp.sh");
            (void)run_scp_upload(p, p_uninst_p, L"/tmp/carwith_uninstall_persist_tmp.sh");
            final_rc = run_ssh(p,
                L"sh /tmp/carwith_uninstall_tmp.sh; "
                L"sh /tmp/carwith_uninstall_persist_tmp.sh; rc=$?; "
                L"rm -f /tmp/carwith_uninstall_tmp.sh /tmp/carwith_uninstall_persist_tmp.sh /tmp/carwith-boot.log; "
                L"qpid=$(pidof QtCar 2>/dev/null | awk '{print $1}'); "
                L"echo 'QtCar AppArmor:' $(cat /proc/${qpid:-0}/attr/current 2>/dev/null || echo N/A); "
                L"exit $rc");
            cleanup_temp_payloads(tdir, p_tar, p_boot, p_uninst, p_uninst_p);
        } else {
            final_rc = 1;
        }
        if (final_rc == 0) {
            post_log_w(L"[DONE] \u5df2\u5f7b\u5e95\u5378\u8f7d CarWith \u5e76\u6e05\u9664 /opt/games/var/carwith\uff0c\u8f66\u673a\u5df2\u5b8c\u5168\u6062\u590d\u539f\u5382\u72b6\u6001\u3002\r\n\r\n");
        } else {
            post_log_w(L"[INFO] \u5378\u8f7d\u6307\u4ee4\u5df2\u6267\u884c\uff08\u82e5\u901a\u8fc7 192.168.77.1 \u70ed\u70b9\u8fde\u63a5\uff0c\u5173\u95ed\u70ed\u70b9\u540e SSH \u4f1a\u968f\u4e4b\u65ad\u5f00\uff0c\u5c5e\u6b63\u5e38\u73b0\u8c61\uff09\u3002\r\n\r\n");
        }
    }

    free(p);
    InterlockedExchange(&g_busy, 0);
    PostMessageW(g_hwnd, WM_TASK_DONE, (WPARAM)final_rc, 0);
    return 0;
}

static void browse_file_into(HWND target_edit, const wchar_t *title) {
    wchar_t path[MAX_PATH] = {0};
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"\u6240\u6709\u6587\u4ef6 (*.*)\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        SetWindowTextW(target_edit, path);
    }
}

static void start_action(manager_action_t action) {
    if (InterlockedCompareExchange(&g_busy, 1, 0) != 0) {
        return;
    }

    worker_params_t *p = (worker_params_t *)calloc(1, sizeof(*p));
    if (!p) {
        InterlockedExchange(&g_busy, 0);
        return;
    }
    p->action = action;
    GetWindowTextW(g_edit_ip, p->ip, 128);
    GetWindowTextW(g_edit_port, p->port, 16);
    GetWindowTextW(g_edit_user, p->user, 64);
    GetWindowTextW(g_edit_key, p->key_path, MAX_PATH);
    GetWindowTextW(g_edit_kh, p->kh_path, MAX_PATH);

    if (!p->ip[0] || !p->port[0] || !p->user[0] || !p->key_path[0]) {
        MessageBoxW(g_hwnd,
                    L"\u8bf7\u5148\u586b\u5199\u8f66\u673a IP\u3001SSH \u7aef\u53e3\u3001\u7528\u6237\u540d\uff0c\u5e76\u9009\u62e9 SSH \u79c1\u94a5\u6587\u4ef6\u3002",
                    L"\u53c2\u6570\u4e0d\u5b8c\u6574", MB_OK | MB_ICONWARNING);
        free(p);
        InterlockedExchange(&g_busy, 0);
        return;
    }

    if (action != ACTION_CHECK) {
        const wchar_t *prompt =
            (action == ACTION_INSTALL)
            ? L"\u5b89\u5168\u786e\u8ba4\uff1a\n1. \u8f66\u8f86\u5f53\u524d\u5904\u4e8e P \u6321\u3001\u9759\u6b62\u4e14\u5c4f\u5e55\u5df2\u5524\u9192\uff1b\n2. \u8f66\u673a\u672a\u5728\u8fdb\u884c OTA \u66f4\u65b0\u3002\n\n\u786e\u8ba4\u5f00\u59cb\u5b89\u88c5 / \u66f4\u65b0 CarWith \u5417\uff1f"
            : (action == ACTION_STOP_ONLY)
            ? L"\u786e\u8ba4\u505c\u6b62 CarWith \u8fd0\u884c\u5e76\u6062\u590d\u539f\u5382\u754c\u9762\u5417\uff1f\n\uff08\u4f1a\u4fdd\u7559 /opt/games/var/carwith \u6301\u4e45\u5316\u6587\u4ef6\uff09"
            : L"\u786e\u8ba4\u5f7b\u5e95\u5378\u8f7d CarWith \u5e76\u5220\u9664 /opt/games/var/carwith \u6301\u4e45\u5316\u76ee\u5f55\uff0c\u5b8c\u5168\u6062\u590d\u539f\u5382\u5417\uff1f";
        if (MessageBoxW(g_hwnd, prompt, L"\u64cd\u4f5c\u786e\u8ba4", MB_YESNO | MB_ICONQUESTION) != IDYES) {
            free(p);
            InterlockedExchange(&g_busy, 0);
            return;
        }
    }

    set_buttons_enabled(FALSE);
    SetWindowTextW(g_lbl_status, L"\u72b6\u6001\uff1a\u6b63\u5728\u6267\u884c\uff0c\u8bf7\u7a0d\u5019...");
    HANDLE h = CreateThread(NULL, 0, worker_thread_fn, p, 0, NULL);
    if (!h) {
        free(p);
        InterlockedExchange(&g_busy, 0);
        set_buttons_enabled(TRUE);
        SetWindowTextW(g_lbl_status, L"\u72b6\u6001\uff1a\u521b\u5efa\u7ebf\u7a0b\u5931\u8d25");
        return;
    }
    CloseHandle(h);
}

static void copy_log_to_clipboard(void) {
    int len = GetWindowTextLengthW(g_edit_log);
    if (len <= 0) return;
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, (size_t)(len + 1) * sizeof(wchar_t));
    if (!hMem) return;
    wchar_t *dst = (wchar_t *)GlobalLock(hMem);
    if (dst) {
        GetWindowTextW(g_edit_log, dst, len + 1);
        GlobalUnlock(hMem);
        if (OpenClipboard(g_hwnd)) {
            EmptyClipboard();
            SetClipboardData(CF_UNICODETEXT, hMem);
            CloseClipboard();
            return;
        }
    }
    GlobalFree(hMem);
}

static void apply_font(HWND h, HFONT f) {
    if (h && f) SendMessageW(h, WM_SETFONT, (WPARAM)f, TRUE);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_font_ui = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
        g_font_bold = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
        g_font_mono = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

        HWND h;
        h = CreateWindowW(L"STATIC",
            L"\u5b89\u5168\u63d0\u793a\uff1a\u4ec5\u9002\u7528\u4e8e 2021 \u6b3e\u7279\u65af\u62c9 Intel Atom (MCU2) 2026.2.11\uff1b\u64cd\u4f5c\u524d\u8bf7\u786e\u4fdd\u6302\u5165 P \u6321\u3001\u8f66\u8f86\u9759\u6b62\u4e14\u5c4f\u5e55\u5df2\u5524\u9192\u3002",
            WS_CHILD | WS_VISIBLE, 16, 12, 748, 22, hwnd, NULL, NULL, NULL);
        apply_font(h, g_font_bold);

        /* Row 1: IP, Port, User */
        h = CreateWindowW(L"STATIC", L"\u8f66\u673a IP:", WS_CHILD | WS_VISIBLE, 16, 46, 65, 24, hwnd, NULL, NULL, NULL);
        apply_font(h, g_font_ui);
        g_edit_ip = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"192.168.77.1",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 84, 42, 180, 26, hwnd, (HMENU)IDC_EDIT_IP, NULL, NULL);
        apply_font(g_edit_ip, g_font_ui);

        h = CreateWindowW(L"STATIC", L"SSH \u7aef\u53e3:", WS_CHILD | WS_VISIBLE, 282, 46, 72, 24, hwnd, NULL, NULL, NULL);
        apply_font(h, g_font_ui);
        g_edit_port = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"2222",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 358, 42, 80, 26, hwnd, (HMENU)IDC_EDIT_PORT, NULL, NULL);
        apply_font(g_edit_port, g_font_ui);

        h = CreateWindowW(L"STATIC", L"\u7528\u6237\u540d:", WS_CHILD | WS_VISIBLE, 458, 46, 60, 24, hwnd, NULL, NULL, NULL);
        apply_font(h, g_font_ui);
        g_edit_user = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"root",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 520, 42, 100, 26, hwnd, (HMENU)IDC_EDIT_USER, NULL, NULL);
        apply_font(g_edit_user, g_font_ui);

        /* Row 2: Private Key */
        h = CreateWindowW(L"STATIC", L"SSH \u79c1\u94a5:", WS_CHILD | WS_VISIBLE, 16, 82, 68, 24, hwnd, NULL, NULL, NULL);
        apply_font(h, g_font_ui);
        g_edit_key = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 84, 78, 578, 26, hwnd, (HMENU)IDC_EDIT_KEY, NULL, NULL);
        apply_font(g_edit_key, g_font_ui);
        h = CreateWindowW(L"BUTTON", L"\u6d4f\u89c8...", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            670, 77, 94, 28, hwnd, (HMENU)IDC_BTN_BROWSE_KEY, NULL, NULL);
        apply_font(h, g_font_ui);

        /* Row 3: known_hosts (optional) */
        h = CreateWindowW(L"STATIC", L"known_hosts:", WS_CHILD | WS_VISIBLE, 16, 118, 96, 24, hwnd, NULL, NULL, NULL);
        apply_font(h, g_font_ui);
        g_edit_kh = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 114, 114, 548, 26, hwnd, (HMENU)IDC_EDIT_KH, NULL, NULL);
        apply_font(g_edit_kh, g_font_ui);
        h = CreateWindowW(L"BUTTON", L"\u53ef\u9009...", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            670, 113, 94, 28, hwnd, (HMENU)IDC_BTN_BROWSE_KH, NULL, NULL);
        apply_font(h, g_font_ui);

        /* Row 4: Action Buttons */
        g_btn_check = CreateWindowW(L"BUTTON", L"1. \u68c0\u67e5\u8fde\u63a5\u4e0e\u72b6\u6001",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 16, 156, 174, 38, hwnd, (HMENU)IDC_BTN_CHECK, NULL, NULL);
        g_btn_install = CreateWindowW(L"BUTTON", L"2. \u4e00\u952e\u5b89\u88c5 / \u66f4\u65b0",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 202, 156, 180, 38, hwnd, (HMENU)IDC_BTN_INSTALL, NULL, NULL);
        g_btn_stop = CreateWindowW(L"BUTTON", L"3. \u4ec5\u505c\u6b62\u8fd0\u884c",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 394, 156, 174, 38, hwnd, (HMENU)IDC_BTN_STOP_ONLY, NULL, NULL);
        g_btn_uninstall = CreateWindowW(L"BUTTON", L"4. \u5f7b\u5e95\u5378\u8f7d\u6062\u590d\u539f\u5382",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 580, 156, 184, 38, hwnd, (HMENU)IDC_BTN_UNINSTALL, NULL, NULL);
        apply_font(g_btn_check, g_font_ui);
        apply_font(g_btn_install, g_font_bold);
        apply_font(g_btn_stop, g_font_ui);
        apply_font(g_btn_uninstall, g_font_ui);

        /* Row 5: Log Output */
        g_edit_log = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            16, 206, 748, 300, hwnd, (HMENU)IDC_EDIT_LOG, NULL, NULL);
        apply_font(g_edit_log, g_font_mono);

        /* Row 6: Status & Log utility buttons */
        g_lbl_status = CreateWindowW(L"STATIC", L"\u72b6\u6001\uff1a\u5c31\u7eea\uff08\u8bf7\u9009\u62e9 SSH \u79c1\u94a5\u540e\u5148\u70b9\u201c\u68c0\u67e5\u8fde\u63a5\u4e0e\u72b6\u6001\u201d\uff09",
            WS_CHILD | WS_VISIBLE, 16, 518, 540, 24, hwnd, (HMENU)IDC_STATIC_STATUS, NULL, NULL);
        apply_font(g_lbl_status, g_font_ui);

        h = CreateWindowW(L"BUTTON", L"\u590d\u5236\u65e5\u5fd7", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            568, 514, 92, 28, hwnd, (HMENU)IDC_BTN_COPY_LOG, NULL, NULL);
        apply_font(h, g_font_ui);
        h = CreateWindowW(L"BUTTON", L"\u6e05\u7a7a\u65e5\u5fd7", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            670, 514, 94, 28, hwnd, (HMENU)IDC_BTN_CLEAR_LOG, NULL, NULL);
        apply_font(h, g_font_ui);

        append_log_ui(L"Tesla CarWith \u8f66\u673a\u5b89\u88c5\u4e0e\u5378\u8f7d\u5de5\u5177 v0.1.0 \u5df2\u5c31\u7eea\u3002\r\n"
                      L"\u5185\u7f6e\u5b89\u88c5\u5305\uff1acarwith-stage4-0.1.0.tar.gz\r\n"
                      L"\u652f\u6301\uff1a\u65e0\u7ebf 5GHz CarWith / \u6709\u7ebf USB CarWith / \u9ed1\u767d\u8bbe\u7f6e\u9875 / /opt/games/var/carwith \u6301\u4e45\u5316\u3002\r\n"
                      L"\u8bf7\u9009\u62e9\u4f60\u7684 SSH \u79c1\u94a5\u6587\u4ef6\uff0c\u786e\u8ba4\u8f66\u673a IP \u540e\u70b9\u51fb\u4e0a\u65b9\u6309\u94ae\u3002\r\n\r\n");
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == IDC_BTN_BROWSE_KEY) {
            browse_file_into(g_edit_key, L"\u9009\u62e9 SSH \u79c1\u94a5\u6587\u4ef6 (Ed25519)");
        } else if (id == IDC_BTN_BROWSE_KH) {
            browse_file_into(g_edit_kh, L"\u9009\u62e9 known_hosts \u6587\u4ef6 (\u53ef\u9009)");
        } else if (id == IDC_BTN_CHECK) {
            start_action(ACTION_CHECK);
        } else if (id == IDC_BTN_INSTALL) {
            start_action(ACTION_INSTALL);
        } else if (id == IDC_BTN_STOP_ONLY) {
            start_action(ACTION_STOP_ONLY);
        } else if (id == IDC_BTN_UNINSTALL) {
            start_action(ACTION_UNINSTALL);
        } else if (id == IDC_BTN_CLEAR_LOG) {
            SetWindowTextW(g_edit_log, L"");
        } else if (id == IDC_BTN_COPY_LOG) {
            copy_log_to_clipboard();
            SetWindowTextW(g_lbl_status, L"\u72b6\u6001\uff1a\u65e5\u5fd7\u5df2\u590d\u5236\u5230\u526a\u8d34\u677f");
        }
        return 0;
    }

    case WM_APPEND_LOG: {
        wchar_t *msg = (wchar_t *)lp;
        if (msg) {
            append_log_ui(msg);
            free(msg);
        }
        return 0;
    }

    case WM_TASK_DONE: {
        int rc = (int)wp;
        set_buttons_enabled(TRUE);
        SetWindowTextW(g_lbl_status, (rc == 0)
            ? L"\u72b6\u6001\uff1a\u64cd\u4f5c\u5b8c\u6210 (\u6210\u529f)"
            : L"\u72b6\u6001\uff1a\u64cd\u4f5c\u7ed3\u675f (\u8bf7\u67e5\u770b\u65e5\u5fd7)");
        return 0;
    }

    case WM_CLOSE:
        if (InterlockedCompareExchange(&g_busy, 0, 0) != 0) {
            MessageBoxW(hwnd, L"\u5f53\u524d\u6709\u4efb\u52a1\u6b63\u5728\u6267\u884c\uff0c\u8bf7\u7b49\u5f85\u5b8c\u6210\u540e\u518d\u5173\u95ed\u3002", L"\u63d0\u793a", MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (g_font_ui) DeleteObject(g_font_ui);
        if (g_font_bold) DeleteObject(g_font_bold);
        if (g_font_mono) DeleteObject(g_font_mono);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR lpCmd, int nShow) {
    (void)hPrev; (void)lpCmd;
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"TeslaCarWithManagerWnd";
    RegisterClassExW(&wc);

    RECT rc = { 0, 0, 780, 558 };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&rc, style, FALSE);

    g_hwnd = CreateWindowExW(0, wc.lpszClassName, APP_TITLE, style,
                             CW_USEDEFAULT, CW_USEDEFAULT,
                             rc.right - rc.left, rc.bottom - rc.top,
                             NULL, NULL, hInst, NULL);
    if (!g_hwnd) return 1;

    ShowWindow(g_hwnd, nShow);
    UpdateWindow(g_hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}
