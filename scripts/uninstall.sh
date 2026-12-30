#!/bin/sh
# Idempotent Stage 3 uninstaller for CarWith on Tesla MCU2 (Atom 2026.2.11)
# Written BEFORE first install. Reads tracked state and restores factory state.

set -u

STAGE_DIR="${CARWITH_STAGE_DIR:-/tmp/carwith-0.1.0}"
STATE_FILE="$STAGE_DIR/state"
AA_PROFILE="/usr/tesla/UI/bin/QtCar"
AA_COMPILED="/etc/apparmor.compiled/usr.tesla.UI.bin.QtCar"
DRY_RUN=0

for arg in "$@"; do
    case "$arg" in
        --dry-run|-n) DRY_RUN=1 ;;
        --help|-h)
            echo "Usage: $0 [--dry-run]"
            exit 0
            ;;
        *)
            echo "Unknown option: $arg" >&2
            exit 2
            ;;
    esac
done

log() {
    printf '[uninstall] %s\n' "$*"
}

run_cmd() {
    if [ "$DRY_RUN" -eq 1 ]; then
        printf '[dry-run] %s\n' "$*"
        return 0
    fi
    "$@"
}

stop_pid() {
    label="$1"
    pid="$2"
    case "$pid" in
        ''|*[!0-9]*) return 0 ;;
    esac
    if [ "$DRY_RUN" -eq 1 ]; then
        log "would stop $label (pid=$pid) if running"
        return 0
    fi
    if kill -0 "$pid" 2>/dev/null; then
        log "stopping $label (pid=$pid) with SIGTERM"
        kill -TERM "$pid" 2>/dev/null || true
        i=0
        while [ "$i" -lt 30 ]; do
            kill -0 "$pid" 2>/dev/null || break
            sleep 0.1
            i=$((i + 1))
        done
        if kill -0 "$pid" 2>/dev/null; then
            log "force-killing $label (pid=$pid) with SIGKILL"
            kill -KILL "$pid" 2>/dev/null || true
            sleep 0.2
        fi
    fi
}

unmount_path() {
    tgt="$1"
    [ -z "$tgt" ] && return 0
    if grep -q " $tgt " /proc/mounts 2>/dev/null; then
        log "unmounting $tgt"
        run_cmd umount "$tgt" || {
            if [ "$DRY_RUN" -eq 0 ]; then
                log "umount busy on $tgt, trying lazy umount (-l)"
                umount -l "$tgt" || true
            fi
        }
    else
        log "not mounted: $tgt"
    fi
}

restore_apparmor() {
    profile="$1"
    compiled="$2"
    [ -z "$profile" ] && profile="$AA_PROFILE"
    [ -z "$compiled" ] && compiled="$AA_COMPILED"
    cur="unknown"
    if [ -r /sys/kernel/security/apparmor/profiles ]; then
        cur=$(awk -v p="$profile" '$1 == p { print $2 }' /sys/kernel/security/apparmor/profiles 2>/dev/null | head -n 1)
    fi
    if [ "$cur" = "(enforce)" ]; then
        log "AppArmor profile $profile already in (enforce)"
    else
        log "AppArmor profile $profile mode is '${cur:-missing}', reloading compiled factory profile"
        if [ -f "$compiled" ] && [ -x /sbin/apparmor_parser ]; then
            run_cmd /sbin/apparmor_parser -r -B "$compiled" || run_cmd /sbin/apparmor_parser -r "$compiled"
        else
            log "WARNING: missing $compiled or /sbin/apparmor_parser"
        fi
    fi
    if [ "$DRY_RUN" -eq 0 ] && [ -r /sys/kernel/security/apparmor/profiles ]; then
        after=$(awk -v p="$profile" '$1 == p { print $2 }' /sys/kernel/security/apparmor/profiles 2>/dev/null | head -n 1)
        log "AppArmor verified: $profile ${after:-missing}"
    fi
}

PIDS_LIST=""
MOUNTS_LIST=""
FW_RULES_LIST=""
FW_CHAINS_LIST=""
RUN_FILES_LIST=""
TMP_DIRS_LIST=""
AA_ENTRY=""

if [ -f "$STATE_FILE" ]; then
    log "reading state file: $STATE_FILE"
    while IFS='|' read -r kind a b c; do
        case "$kind" in
            ''|\#*) continue ;;
            PID)      PIDS_LIST="$PIDS_LIST ${a}:${b}" ;;
            MOUNT)    MOUNTS_LIST="$MOUNTS_LIST $a" ;;
            FW_RULE)  FW_RULES_LIST="$FW_RULES_LIST
${a}|${b}|${c}" ;;
            FW_CHAIN) FW_CHAINS_LIST="$FW_CHAINS_LIST
${a}|${b}" ;;
            APPARMOR_BIN) AA_ENTRY="${a}|${b}" ;;
            TMP_FILE) RUN_FILES_LIST="$RUN_FILES_LIST $a" ;;
            TMP_DIR)  TMP_DIRS_LIST="$TMP_DIRS_LIST $a" ;;
        esac
    done < "$STATE_FILE"
else
    log "no state file at $STATE_FILE; running safe defensive cleanup"
fi

# 0. Ask QtCar CarWithLayoutController to dismiss and hide CarWith launcher entry cleanly
if [ -e /tmp/.X11-unix/X0 ] && [ -x "$STAGE_DIR/bin/carwith-ctl" ]; then
    if [ "$DRY_RUN" -eq 1 ]; then
        log "would request QtCar to dismiss and hide CarWith launcher entry"
    else
        DISPLAY=:0.0 "$STAGE_DIR/bin/carwith-ctl" req uninstall >/dev/null 2>&1 || true
        sleep 0.4
    fi
fi

# 1. Stop our processes (rootd first so it does not respawn view, then view)
for item in $PIDS_LIST; do
    lbl="${item%%:*}"
    pid="${item#*:}"
    stop_pid "$lbl" "$pid"
done

# Fallback pidfiles in /run or $STAGE_DIR
for pf in /run/carwith-rootd.pid /run/carwith-view.pid /run/carwith-link.pid "$STAGE_DIR/rootd.pid" "$STAGE_DIR/view.pid" "$STAGE_DIR/link.pid"; do
    if [ -f "$pf" ]; then
        p=$(cat "$pf" 2>/dev/null || true)
        stop_pid "$pf" "$p"
    fi
done

if [ "$DRY_RUN" -eq 1 ]; then
    log "would verify no stray carwith-rootd / carwith-view remain"
else
    if command -v pidof >/dev/null 2>&1; then
        for leftover in $(pidof carwith-rootd 2>/dev/null || true); do
            stop_pid "carwith-rootd-leftover" "$leftover"
        done
        for leftover in $(pidof carwith-link 2>/dev/null || true); do
            stop_pid "carwith-link-leftover" "$leftover"
        done
        for leftover in $(pidof carwith-view 2>/dev/null || true); do
            stop_pid "carwith-view-leftover" "$leftover"
        done
    fi
fi

# 2. Revert any dedicated firewall rules/chains if recorded
printf '%s\n' "$FW_RULES_LIST" | while IFS='|' read -r tbl ch spec; do
    [ -z "$tbl" ] && continue
    log "reverting iptables rule: -t $tbl -D $ch $spec"
    # shellcheck disable=SC2086
    run_cmd iptables -t "$tbl" -D "$ch" $spec 2>/dev/null || true
done
printf '%s\n' "$FW_CHAINS_LIST" | while IFS='|' read -r tbl ch; do
    [ -z "$tbl" ] && continue
    log "deleting dedicated chain: -t $tbl $ch"
    run_cmd iptables -t "$tbl" -F "$ch" 2>/dev/null || true
    run_cmd iptables -t "$tbl" -X "$ch" 2>/dev/null || true
done

# Defensive Stage 5 cleanup: always remove CARWITH_AP chain & cw0 AP networks
for iface in cw0 wlan0; do
    if iptables -t filter -C INPUT -i "$iface" -j CARWITH_AP 2>/dev/null; then
        log "defensive revert: iptables -D INPUT -i $iface -j CARWITH_AP"
        run_cmd iptables -t filter -D INPUT -i "$iface" -j CARWITH_AP 2>/dev/null || true
    fi
done
if iptables -t filter -S CARWITH_AP >/dev/null 2>&1; then
    log "defensive delete dedicated chain: CARWITH_AP"
    run_cmd iptables -t filter -F CARWITH_AP 2>/dev/null || true
    run_cmd iptables -t filter -X CARWITH_AP 2>/dev/null || true
fi
if iptables -t filter -C FORWARD -j CARWITH_FWD 2>/dev/null; then
    log "defensive revert: iptables -D FORWARD -j CARWITH_FWD"
    run_cmd iptables -t filter -D FORWARD -j CARWITH_FWD 2>/dev/null || true
fi
if iptables -t filter -S CARWITH_FWD >/dev/null 2>&1; then
    log "defensive delete dedicated chain: CARWITH_FWD"
    run_cmd iptables -t filter -F CARWITH_FWD 2>/dev/null || true
    run_cmd iptables -t filter -X CARWITH_FWD 2>/dev/null || true
fi
if iptables -t nat -C POSTROUTING -j CARWITH_NAT 2>/dev/null; then
    log "defensive revert: iptables -t nat -D POSTROUTING -j CARWITH_NAT"
    run_cmd iptables -t nat -D POSTROUTING -j CARWITH_NAT 2>/dev/null || true
fi
if iptables -t nat -S CARWITH_NAT >/dev/null 2>&1; then
    log "defensive delete dedicated chain: CARWITH_NAT"
    run_cmd iptables -t nat -F CARWITH_NAT 2>/dev/null || true
    run_cmd iptables -t nat -X CARWITH_NAT 2>/dev/null || true
fi
if command -v gdbus >/dev/null 2>&1; then
    for p in $(gdbus call --system --dest fi.w1.wpa_supplicant1 --object-path /fi/w1/wpa_supplicant1 \
        --method org.freedesktop.DBus.Properties.Get fi.w1.wpa_supplicant1 Interfaces 2>/dev/null | \
        grep -o '/fi/w1/wpa_supplicant1/Interfaces/[0-9]*'); do
        n=$(gdbus call --system --dest fi.w1.wpa_supplicant1 --object-path "$p" \
            --method org.freedesktop.DBus.Properties.Get fi.w1.wpa_supplicant1.Interface Ifname 2>/dev/null || true)
        case "$n" in
            *cw0*)
                log "removing wpa_supplicant AP networks on cw0 ($p)"
                run_cmd gdbus call --system --dest fi.w1.wpa_supplicant1 --object-path "$p" \
                    --method fi.w1.wpa_supplicant1.Interface.RemoveAllNetworks >/dev/null 2>&1 || true
                ;;
        esac
    done
fi

# 3. Unmount bind mounts / overlay in reverse order
REV_MOUNTS=""
for m in $MOUNTS_LIST; do
    REV_MOUNTS="$m $REV_MOUNTS"
done
for m in $REV_MOUNTS; do
    unmount_path "$m"
done
# Defensive check on /usr/tesla/UI/apps overlay/bind if mounted from /tmp/carwith
if grep -q ' /usr/tesla/UI/apps ' /proc/mounts 2>/dev/null; then
    if grep ' /usr/tesla/UI/apps ' /proc/mounts | grep -Eq 'carwith|overlay|tmpfs'; then
        unmount_path "/usr/tesla/UI/apps"
    fi
fi
if grep -q " $STAGE_DIR/orig_apps " /proc/mounts 2>/dev/null; then
    unmount_path "$STAGE_DIR/orig_apps"
fi

# 4. Restore & verify AppArmor
if [ -n "$AA_ENTRY" ]; then
    restore_apparmor "${AA_ENTRY%%|*}" "${AA_ENTRY#*|}"
else
    restore_apparmor "$AA_PROFILE" "$AA_COMPILED"
fi

# 5. Clean up temporary X11 root properties via carwith-ctl (or xprop fallback)
if [ -e /tmp/.X11-unix/X0 ]; then
    if [ -x "$STAGE_DIR/bin/carwith-ctl" ]; then
        if [ "$DRY_RUN" -eq 1 ]; then
            log "would clean _CARWITH_*_V1 X11 root properties via carwith-ctl"
        else
            DISPLAY=:0.0 "$STAGE_DIR/bin/carwith-ctl" clean-atoms 2>/dev/null || true
        fi
    elif command -v xprop >/dev/null 2>&1; then
        for prop in _CARWITH_LAYOUT_V1 _CARWITH_REQUEST_V1 _CARWITH_DIAG_V1 _CARWITH_SCHED_STATUS_V1 _CARWITH_RESTORE_V1 _CARWITH_LAST_LAYOUT_V1 _CARWITH_SURFACE_V1 _CARWITH_LINK_STATUS_V1 _CARWITH_LINK_PEER_V1 _CARWITH_WHEEL_V1; do
            if [ "$DRY_RUN" -eq 1 ]; then
                log "would clean X11 root property $prop"
            else
                DISPLAY=:0.0 xprop -root -remove "$prop" 2>/dev/null || true
            fi
        done
    fi
fi

# 6. Remove runtime files and temporary directory
for rf in $RUN_FILES_LIST /run/carwith-rootd.sock /run/carwith-rootd.pid /run/carwith-view.pid /run/carwith-link.pid /tmp/carwith-0.1.0/run/link_cmd.sock; do
    [ -z "$rf" ] && continue
    if [ -e "$rf" ] || [ -L "$rf" ]; then
        log "removing runtime file $rf"
        run_cmd rm -f "$rf"
    fi
done

if [ -d /sys/fs/cgroup/memory/carwith ]; then
    log "removing ephemeral cgroup /sys/fs/cgroup/memory/carwith"
    run_cmd rmdir /sys/fs/cgroup/memory/carwith 2>/dev/null || true
fi

if [ -f "$STAGE_DIR/scripts/sentry_live_cam.sh" ]; then
    if [ "$DRY_RUN" -eq 1 ]; then
        log "[dry-run] would revert sentry_live_cam.sh bind mounts if active"
    elif grep -q " /usr/tesla/UI/bin/QtCarServer " /proc/mounts 2>/dev/null || grep -q " /etc/sv/hermes-livestream/run " /proc/mounts 2>/dev/null; then
        log "reverting sentry_live_cam.sh bind mounts"
        sh "$STAGE_DIR/scripts/sentry_live_cam.sh" revert 2>/dev/null || true
    fi
fi

if [ -f "$STAGE_DIR/scripts/browser_boost.sh" ]; then
    if [ "$DRY_RUN" -eq 1 ]; then
        log "[dry-run] would revert browser_boost.sh bind mounts & cgroups if active"
    elif grep -q " /etc/chromium.env " /proc/mounts 2>/dev/null || grep -q " /etc/chromium/policies/chromium/policy.json " /proc/mounts 2>/dev/null; then
        log "reverting browser_boost.sh bind mounts & cgroups"
        sh "$STAGE_DIR/scripts/browser_boost.sh" revert 2>/dev/null || true
    fi
fi

for td in $TMP_DIRS_LIST "$STAGE_DIR"; do
    [ -z "$td" ] && continue
    case "$td" in
        /tmp/carwith-*)
            if grep -q " $td" /proc/mounts 2>/dev/null; then
                log "WARNING: mountpoint still active under $td; refusing rm -rf to protect mounts"
            elif [ -e "$td" ]; then
                log "removing temporary dir $td"
                run_cmd rm -rf "$td"
            fi
            ;;
        *)
            log "SKIPPED non-/tmp/carwith dir safety guard: $td"
            ;;
    esac
done

# 7. Final health checks (QtCar, launcher dir, Bluetooth, Wi-Fi)
log "=== post-uninstall verification ==="
if [ "$DRY_RUN" -eq 1 ]; then
    log "[dry-run] would verify QtCar PID, /usr/tesla/UI/apps factory state, AppArmor enforce, BT/Wi-Fi"
    exit 0
fi

QTCAR_PIDS=$(pidof QtCar 2>/dev/null || true)
log "QtCar PID(s): ${QTCAR_PIDS:-NONE}"
if [ -d /usr/tesla/UI/apps/CarWith ]; then
    log "WARNING: /usr/tesla/UI/apps/CarWith still present!"
else
    log "/usr/tesla/UI/apps clean (factory squashfs)"
fi
if [ -r /sys/kernel/security/apparmor/profiles ]; then
    AA_NOW=$(awk -v p="$AA_PROFILE" '$1 == p { print $2 }' /sys/kernel/security/apparmor/profiles 2>/dev/null | head -n 1)
    log "AppArmor QtCar: ${AA_NOW:-missing}"
fi
BT_PIDS=$(pidof bsa_server 2>/dev/null || true)
BTD_PIDS=$(pidof btd 2>/dev/null || true)
log "Bluetooth factory processes: bsa_server=${BT_PIDS:-none} btd=${BTD_PIDS:-none}"
if command -v ip >/dev/null 2>&1; then
    WIFI_STATE=$(ip -o link show 2>/dev/null | grep -E 'mlan0|wlan0' | head -n 2 || true)
    log "Wi-Fi interface(s): ${WIFI_STATE:-none}"
fi
log "uninstall finished"
exit 0
