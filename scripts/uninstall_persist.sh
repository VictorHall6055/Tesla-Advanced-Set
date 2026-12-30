#!/bin/sh
# Stage 6 Complete Reversible Uninstaller for CarWith on Tesla MCU2 (Atom 2026.2.11)
# 1. Runs runtime /tmp/carwith-0.1.0/scripts/uninstall.sh (stops procs, reverts CARWITH_AP/FWD/NAT,
#    clears cw0 AP network, unmounts bind mounts, verifies QtCar AppArmor enforce).
# 2. Removes persistent directory /opt/games/var/carwith/.

set -u

PERSIST_DIR="${CARWITH_PERSIST_DIR:-/opt/games/var/carwith}"
STAGE_DIR="/tmp/carwith-0.1.0"
DRY_RUN=0

for arg in "$@"; do
    case "$arg" in
        --dry-run|-n) DRY_RUN=1 ;;
    esac
done

echo "[uninstall_persist] Starting full CarWith uninstall (dry_run=$DRY_RUN)"

if [ -x "$STAGE_DIR/scripts/uninstall.sh" ]; then
    if [ "$DRY_RUN" -eq 1 ]; then
        sh "$STAGE_DIR/scripts/uninstall.sh" --dry-run
    else
        sh "$STAGE_DIR/scripts/uninstall.sh"
    fi
elif [ -f "$PERSIST_DIR/uninstall.sh" ]; then
    if [ "$DRY_RUN" -eq 1 ]; then
        sh "$PERSIST_DIR/uninstall.sh" --dry-run
    else
        sh "$PERSIST_DIR/uninstall.sh"
    fi
fi

if [ -d "$PERSIST_DIR" ]; then
    case "$PERSIST_DIR" in
        /opt/games/var/carwith*)
            if [ "$DRY_RUN" -eq 1 ]; then
                echo "[dry-run] rm -rf $PERSIST_DIR"
            else
                echo "[uninstall_persist] Removing persistent dir $PERSIST_DIR"
                rm -rf "$PERSIST_DIR"
            fi
            ;;
        *)
            echo "[uninstall_persist] SAFETY GUARD: refusing rm -rf on unexpected path $PERSIST_DIR"
            exit 1
            ;;
    esac
fi

echo "[uninstall_persist] Complete. Factory system restored."
exit 0
