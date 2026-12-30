#!/bin/sh
# Stage 6 Safe Persistence Bootloader for CarWith on Tesla MCU2 (Atom 2026.2.11)
# Stored on /opt/games/var/carwith/ (noexec); extracts & executes purely in /tmp/carwith-0.1.0/
# Zero rootfs writes, zero dm-verity changes, fail-closed on GNU Build IDs, 2-strike circuit breaker.

set -u

PERSIST_DIR="${CARWITH_PERSIST_DIR:-/opt/games/var/carwith}"
STAGE_DIR="/tmp/carwith-0.1.0"
TARBALL="$PERSIST_DIR/carwith-stage4-0.1.0.tar.gz"
LOG_FILE="/tmp/carwith-boot.log"

log() {
    printf '[%s] [carwith-boot] %s\n' "$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null || echo boot)" "$*" >> "$LOG_FILE"
    printf '[carwith-boot] %s\n' "$*"
}

if [ ! -f "$TARBALL" ]; then
    log "ERROR: missing release tarball $TARBALL"
    exit 1
fi

# Verify SHA-256 checksum if manifest exists
if [ -f "$PERSIST_DIR/carwith-stage4-0.1.0.tar.gz.sha256" ] && command -v sha256sum >/dev/null 2>&1; then
    want=$(awk '{print $1}' "$PERSIST_DIR/carwith-stage4-0.1.0.tar.gz.sha256")
    got=$(sha256sum "$TARBALL" | awk '{print $1}')
    if [ -n "$want" ] && [ "$want" != "$got" ]; then
        log "ERROR: tarball SHA-256 mismatch (want=$want got=$got) -> aborting fail-closed"
        exit 1
    fi
fi

# Wait up to 90s for QtCar and X11 (:0.0) to become ready after reboot
i=0
while [ "$i" -lt 90 ]; do
    if pidof QtCar >/dev/null 2>&1 && [ -e /tmp/.X11-unix/X0 ]; then
        break
    fi
    sleep 1
    i=$((i + 1))
done
if ! pidof QtCar >/dev/null 2>&1; then
    log "ERROR: QtCar not running after 90s -> aborting"
    exit 1
fi

# Already running? Exit cleanly (idempotent)
if pidof carwith-rootd >/dev/null 2>&1; then
    log "carwith-rootd already running -> nothing to do"
    exit 0
fi

# Extract cleanly into ephemeral /tmp (executable tmpfs)
mkdir -p /tmp
rm -rf "$STAGE_DIR"
tar -xzf "$TARBALL" -C /tmp || {
    log "ERROR: tar extract failed"
    exit 1
}

# Restore persisted user settings & phone pairing keys
if [ -f "$PERSIST_DIR/settings.conf" ]; then
    cp -f "$PERSIST_DIR/settings.conf" "$STAGE_DIR/settings.conf"
    log "Restored persisted settings.conf"
fi
if [ -d "$PERSIST_DIR/link_state" ]; then
    mkdir -p "$STAGE_DIR/link_state"
    cp -af "$PERSIST_DIR/link_state/." "$STAGE_DIR/link_state/" 2>/dev/null || true
    log "Restored persisted link_state pairing keys"
fi

# Deploy via verified Stage 3-5 deploy.sh (runs uninstall.sh --dry-run, Build ID fail-closed, AppArmor enforce)
sh "$STAGE_DIR/scripts/deploy.sh" >> "$LOG_FILE" 2>&1
rc=$?
log "deploy.sh exited rc=$rc"

# If user previously enabled sentry_live_cam=1, auto-restore it on boot (P-gear checked inside script)
if [ "$rc" -eq 0 ] && [ -f "$STAGE_DIR/settings.conf" ] && grep -q '^sentry_live_cam=1' "$STAGE_DIR/settings.conf"; then
    if [ -f "$STAGE_DIR/scripts/sentry_live_cam.sh" ]; then
        log "Restoring sentry_live_cam=1 from settings.conf..."
        sh "$STAGE_DIR/scripts/sentry_live_cam.sh" apply >> "$LOG_FILE" 2>&1 || true
    fi
fi

# If user previously enabled any browser optimization in settings.conf, auto-restore on boot
if [ "$rc" -eq 0 ] && [ -f "$STAGE_DIR/settings.conf" ] && [ -f "$STAGE_DIR/scripts/browser_boost.sh" ]; then
    b_tier=$(awk -F= '/^browser_mem_tier=/{print $2}' "$STAGE_DIR/settings.conf" | tail -n 1)
    b_scale=$(awk -F= '/^browser_boost=/{print $2}' "$STAGE_DIR/settings.conf" | tail -n 1)
    b_cache=$(awk -F= '/^browser_cache_boost=/{print $2}' "$STAGE_DIR/settings.conf" | tail -n 1)
    b_adblk=$(awk -F= '/^browser_adblock=/{print $2}' "$STAGE_DIR/settings.conf" | tail -n 1)
    b_tier="${b_tier:-1}"; b_scale="${b_scale:-0}"; b_cache="${b_cache:-0}"; b_adblk="${b_adblk:-0}"
    if [ "$b_tier" != "1" ] || [ "$b_scale" = "1" ] || [ "$b_cache" = "1" ] || [ "$b_adblk" = "1" ]; then
        log "Restoring browser_boost sync $b_tier $b_scale $b_cache $b_adblk..."
        sh "$STAGE_DIR/scripts/browser_boost.sh" sync "$b_tier" "$b_scale" "$b_cache" "$b_adblk" >> "$LOG_FILE" 2>&1 || true
    fi
fi

# Background lightweight sync of settings.conf & pairing keys back to persistent storage every 30s
(
    while pidof carwith-rootd >/dev/null 2>&1; do
        sleep 30
        if [ -f "$STAGE_DIR/settings.conf" ]; then
            if ! cmp -s "$STAGE_DIR/settings.conf" "$PERSIST_DIR/settings.conf" 2>/dev/null; then
                cp -f "$STAGE_DIR/settings.conf" "$PERSIST_DIR/settings.conf.tmp" 2>/dev/null && \
                mv -f "$PERSIST_DIR/settings.conf.tmp" "$PERSIST_DIR/settings.conf" 2>/dev/null || true
            fi
        fi
        if [ -d "$STAGE_DIR/link_state" ]; then
            mkdir -p "$PERSIST_DIR/link_state" 2>/dev/null || true
            cp -af "$STAGE_DIR/link_state/." "$PERSIST_DIR/link_state/" 2>/dev/null || true
        fi
    done
) >/dev/null 2>&1 </dev/null &

exit "$rc"
