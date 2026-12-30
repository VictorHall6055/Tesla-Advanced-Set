#!/bin/sh
# Stage 3 deployer inside /tmp/carwith-0.1.0/
# Pre-conditions: P gear, vehicle stopped, AppArmor baseline check, uninstall.sh --dry-run verified.

set -eu

STAGE_DIR="/tmp/carwith-0.1.0"
UNINSTALL="$STAGE_DIR/scripts/uninstall.sh"
ALLOW_COMPLAIN=0

for arg in "$@"; do
    case "$arg" in
        --allow-apparmor-complain) ALLOW_COMPLAIN=1 ;;
        --help|-h)
            echo "Usage: $0 [--allow-apparmor-complain]"
            exit 0
            ;;
    esac
done

log() { printf '[deploy] %s\n' "$*"; }

[ "$(id -u)" -eq 0 ] || { echo "Must run as root" >&2; exit 1; }
[ -x "$UNINSTALL" ] || { echo "Missing executable $UNINSTALL" >&2; exit 1; }
chmod 0755 "$STAGE_DIR" "$STAGE_DIR/bin" "$STAGE_DIR/plugin" "$STAGE_DIR/scripts" 2>/dev/null || true

log "1. Running pre-install dry-run check of uninstall.sh"
"$UNINSTALL" --dry-run

log "2. Checking QtCar running & AppArmor enforce baseline"
QTCAR_PID=$(pidof QtCar 2>/dev/null || true)
[ -n "$QTCAR_PID" ] || { echo "QtCar not running" >&2; exit 1; }
log "QtCar PID: $QTCAR_PID"

if [ -r /sys/kernel/security/apparmor/profiles ]; then
    AA_MODE=$(awk '$1 == "/usr/tesla/UI/bin/QtCar" { print $2 }' /sys/kernel/security/apparmor/profiles | head -n 1)
    log "AppArmor baseline: /usr/tesla/UI/bin/QtCar ${AA_MODE:-missing}"
    [ "$AA_MODE" = "(enforce)" ] || { echo "AppArmor not in factory enforce!" >&2; exit 1; }
fi

log "3. Verifying staged binaries"
for f in \
    "$STAGE_DIR/bin/carwith-rootd" \
    "$STAGE_DIR/bin/carwith-view" \
    "$STAGE_DIR/bin/carwith-link" \
    "$STAGE_DIR/bin/carwith-ctl" \
    "$STAGE_DIR/bin/ptrace_call" \
    "$STAGE_DIR/plugin/libCarWithView.so" \
    "$STAGE_DIR/plugin/carwith_sched4.so" \
    "$STAGE_DIR/plugin/app.conf" \
    "$STAGE_DIR/plugin/carwith_160.png"; do
    [ -e "$f" ] || { echo "Missing artifact: $f" >&2; exit 1; }
done

log "4. Starting carwith-rootd (background supervised, logs at $STAGE_DIR/rootd.log)"
FLAGS="--stage-dir $STAGE_DIR"
[ "$ALLOW_COMPLAIN" -eq 1 ] && FLAGS="$FLAGS --allow-apparmor-complain"

# Isolate carwith daemons in a dedicated 512MB ephemeral cgroup instead of /udevd (200MB OOM trap)
CW_MEMCG="/sys/fs/cgroup/memory/carwith"
if [ -d /sys/fs/cgroup/memory ]; then
    mkdir -p "$CW_MEMCG" 2>/dev/null || true
    if [ -w "$CW_MEMCG/memory.limit_in_bytes" ]; then
        echo 536870912 > "$CW_MEMCG/memory.limit_in_bytes" 2>/dev/null || true
    fi
fi

# Launch detached supervisor inside dedicated 512MB cgroup and verify startup
# shellcheck disable=SC2086
nohup sh -c 'echo $$ > "$1/cgroup.procs" 2>/dev/null || true; shift; exec "$@"' _ "$CW_MEMCG" "$STAGE_DIR/bin/carwith-rootd" $FLAGS >"$STAGE_DIR/rootd.log" 2>&1 </dev/null &
ROOTD_PID=$!
sleep 3

if ! kill -0 "$ROOTD_PID" 2>/dev/null; then
    echo "carwith-rootd exited early! Log:" >&2
    cat "$STAGE_DIR/rootd.log" >&2 || true
    "$UNINSTALL" || true
    exit 1
fi

log "carwith-rootd running pid=$ROOTD_PID"
cat "$STAGE_DIR/rootd.log" || true
log "Stage 3 deployment complete. Run '$UNINSTALL' to revert immediately."
