#!/bin/sh
# Reversible Atom MCU2 (2026.2.11) Chromium Browser Optimization Suite
# Inspired by Tesla 2026.44.25.2 Holiday Update improvements for Intel Atom:
#   sync <mem_tier: 0=1G,1=1.5G,2=2G> <scale_session: 0|1> <cache_512m: 0|1> <adblock: 0|1>
# Zero rootfs writes (pure /tmp bind mounts + runtime cgroup v1 limits); 100% reversible via `revert`.

set -u

STAGE_DIR="${CARWITH_STAGE_DIR:-/tmp/carwith-0.1.0}"
WORK_DIR="$STAGE_DIR/browser_boost"
ORIG_CG="$WORK_DIR/orig_cgroups"
ENV_TGT="/etc/chromium.env"
POL_TGT="/etc/chromium/policies/chromium/policy.json"

log() {
    printf '[browser_boost] %s\n' "$*"
}

is_mounted() {
    grep -q " $1 " /proc/mounts 2>/dev/null
}

restart_chromium_if_running() {
    if [ -x /sbin/sv ] && /sbin/sv status chromium 2>/dev/null | grep -q '^run:'; then
        /sbin/sv restart chromium >/dev/null 2>&1 || true
        log "restarted running chromium service to apply changes"
    fi
}

save_orig_cgroups() {
    mkdir -p "$WORK_DIR"
    if [ ! -f "$ORIG_CG" ]; then
        : > "$ORIG_CG"
        for g in chromium chromium-gpu chromium-app chromium-app-gpu chromium-fullscreen; do
            f="/sys/fs/cgroup/memory/$g/memory.limit_in_bytes"
            fs="/sys/fs/cgroup/memory/$g/memory.memsw.limit_in_bytes"
            if [ -f "$f" ]; then
                mv_val=$(cat "$f" 2>/dev/null || echo "")
                ms_val=$(cat "$fs" 2>/dev/null || echo "")
                echo "$g=$mv_val:$ms_val" >> "$ORIG_CG"
            fi
        done
    fi
}

set_cg_pair() {
    g="$1"; v_mem="$2"; v_memsw="$3"
    f="/sys/fs/cgroup/memory/$g/memory.limit_in_bytes"
    fs="/sys/fs/cgroup/memory/$g/memory.memsw.limit_in_bytes"
    [ -w "$f" ] || return 0
    cur_mem=$(cat "$f" 2>/dev/null || echo 0)
    if [ "$v_mem" -ge "$cur_mem" ] 2>/dev/null; then
        [ -w "$fs" ] && echo "$v_memsw" > "$fs" 2>/dev/null || true
        echo "$v_mem" > "$f" 2>/dev/null || true
    else
        echo "$v_mem" > "$f" 2>/dev/null || true
        [ -w "$fs" ] && echo "$v_memsw" > "$fs" 2>/dev/null || true
    fi
}

do_sync() {
    tier="${1:-1}"       # 0=1G, 1=1.5G(factory), 2=2G
    scale="${2:-0}"      # 1=1.22x DPR + RestoreOnStartup + process limit
    cache="${3:-0}"      # 1=512MB DiskCacheSize + 256MB MediaCacheSize
    adblk="${4:-0}"      # 1=Chromium URLBlocklist ad/tracker filter

    if [ "$tier" = "1" ] && [ "$scale" = "0" ] && [ "$cache" = "0" ] && [ "$adblk" = "0" ]; then
        do_revert
        return 0
    fi

    save_orig_cgroups

    # 1. Apply chosen cgroup memory tier (1G / 1.5G / 2G)
    case "$tier" in
        0) # 1.0 GB (ultra-low RAM footprint for CarWith priority)
            set_cg_pair chromium            1073741824 1342177280
            set_cg_pair chromium-gpu         536870912  536870912
            set_cg_pair chromium-app        1048576000 1342177280
            set_cg_pair chromium-app-gpu     536870912  536870912
            set_cg_pair chromium-fullscreen 1073741824 1342177280
            ;;
        2) # 2.0 GB (2026.44 Holiday Update style)
            set_cg_pair chromium            2147483648 2684354560
            set_cg_pair chromium-gpu         805306368 1073741824
            set_cg_pair chromium-app        1610612736 2147483648
            set_cg_pair chromium-app-gpu     805306368 1073741824
            set_cg_pair chromium-fullscreen 2147483648 2684354560
            ;;
        *) # 1.5 GB (factory default)
            set_cg_pair chromium            1610612736 1610612736
            set_cg_pair chromium-gpu         536870912  536870912
            set_cg_pair chromium-app        1048576000 1887436800
            set_cg_pair chromium-app-gpu     536870912  536870912
            set_cg_pair chromium-fullscreen 1610612736 1610612736
            ;;
    esac

    # 2. /etc/chromium.env bind mount (only when scale/stability enabled)
    if [ "$scale" = "1" ]; then
        if ! is_mounted "$ENV_TGT" && [ -f "$ENV_TGT" ]; then
            cp -f "$ENV_TGT" "$WORK_DIR/chromium.env.orig"
        fi
        if [ -f "$WORK_DIR/chromium.env.orig" ]; then
            cp -f "$WORK_DIR/chromium.env.orig" "$WORK_DIR/chromium.env"
            cat >> "$WORK_DIR/chromium.env" <<'EOF'

# [CarWith Browser Boost] Atom 2026.44-style 1.22x DPR & renderer cap (ephemeral /tmp bind mount)
CHROMIUM_FLAGS+=("--force-device-scale-factor=1.22")
CHROMIUM_FLAGS+=("--renderer-process-limit=4")
EOF
            chmod 644 "$WORK_DIR/chromium.env"
            if ! is_mounted "$ENV_TGT"; then
                mount --bind "$WORK_DIR/chromium.env" "$ENV_TGT" 2>/dev/null || log "WARN: bind mount $ENV_TGT failed"
            fi
        fi
    else
        if is_mounted "$ENV_TGT"; then
            umount "$ENV_TGT" 2>/dev/null || umount -l "$ENV_TGT" 2>/dev/null || true
        fi
    fi

    # 3. /etc/chromium/policies/chromium/policy.json bind mount (session restore + 512MB cache + adblock)
    if [ "$scale" = "1" ] || [ "$cache" = "1" ] || [ "$adblk" = "1" ]; then
        {
            echo '{'
            echo '    "AudioCaptureAllowed": false,'
            echo '    "VideoCaptureAllowed": false,'
            echo '    "NetworkPredictionOptions": 2'
            if [ "$scale" = "1" ]; then
                echo '    ,"RestoreOnStartup": 1'
            fi
            if [ "$cache" = "1" ]; then
                echo '    ,"DiskCacheSize": 536870912'
                echo '    ,"MediaCacheSize": 268435456'
            fi
            if [ "$adblk" = "1" ]; then
                cat <<'ADEOF'
    ,"URLBlocklist": [
        "*://*.doubleclick.net/*",
        "*://*.googlesyndication.com/*",
        "*://*.googleadservices.com/*",
        "*://*.google-analytics.com/*",
        "*://*.googletagmanager.com/*",
        "*://pos.baidu.com/*",
        "*://cpro.baidu.com/*",
        "*://hm.baidu.com/*",
        "*://*.tanx.com/*",
        "*://*.miaozhen.com/*",
        "*://*.cnzz.com/*",
        "*://*.umeng.com/*",
        "*://*.51.la/*",
        "*://*.taboola.com/*",
        "*://*.outbrain.com/*",
        "*://*.adnxs.com/*",
        "*://*.criteo.com/*",
        "*://*.scorecardresearch.com/*",
        "*://*.360yield.com/*"
    ]
ADEOF
            fi
            echo '}'
        } > "$WORK_DIR/policy.json"
        chmod 644 "$WORK_DIR/policy.json"
        if ! is_mounted "$POL_TGT"; then
            mount --bind "$WORK_DIR/policy.json" "$POL_TGT" 2>/dev/null || log "WARN: bind mount $POL_TGT failed"
        fi
    else
        if is_mounted "$POL_TGT"; then
            umount "$POL_TGT" 2>/dev/null || umount -l "$POL_TGT" 2>/dev/null || true
        fi
    fi

    restart_chromium_if_running
    log "SYNCED tier=$tier scale_session=$scale cache_512m=$cache adblock=$adblk"
}

do_revert() {
    for tgt in "$POL_TGT" "$ENV_TGT"; do
        if is_mounted "$tgt"; then
            umount "$tgt" 2>/dev/null || umount -l "$tgt" 2>/dev/null || true
        fi
    done

    if [ -f "$ORIG_CG" ]; then
        while IFS='=' read -r g vals; do
            [ -n "$g" ] && [ -n "$vals" ] || continue
            v_mem=$(echo "$vals" | cut -d: -f1)
            v_memsw=$(echo "$vals" | cut -d: -f2)
            set_cg_pair "$g" "$v_mem" "$v_memsw"
        done < "$ORIG_CG"
    else
        set_cg_pair chromium            1610612736 1610612736
        set_cg_pair chromium-gpu         536870912  536870912
        set_cg_pair chromium-app        1048576000 1887436800
        set_cg_pair chromium-app-gpu     536870912  536870912
        set_cg_pair chromium-fullscreen 1610612736 1610612736
    fi

    rm -rf "$WORK_DIR" 2>/dev/null || true
    restart_chromium_if_running
    log "REVERTED to 100% factory"
}

do_status() {
    env_m=0; is_mounted "$ENV_TGT" && env_m=1
    pol_m=0; is_mounted "$POL_TGT" && pol_m=1
    cg_cr=$(cat /sys/fs/cgroup/memory/chromium/memory.limit_in_bytes 2>/dev/null || echo 0)
    cg_gpu=$(cat /sys/fs/cgroup/memory/chromium-gpu/memory.limit_in_bytes 2>/dev/null || echo 0)
    cg_app=$(cat /sys/fs/cgroup/memory/chromium-app/memory.limit_in_bytes 2>/dev/null || echo 0)
    echo "env_mounted=$env_m policy_mounted=$pol_m chromium_cg=$cg_cr gpu_cg=$cg_gpu app_cg=$cg_app"
}

case "${1:-status}" in
    sync)   shift; do_sync "$@" ;;
    apply)  do_sync 2 1 1 0 ;;
    revert) do_revert ;;
    status) do_status ;;
    *)
        echo "Usage: $0 {sync <tier> <scale> <cache> <adblock>|apply|revert|status}" >&2
        exit 2
        ;;
esac
