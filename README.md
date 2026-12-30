# Tesla Advanced Set

[English](README.md) · [简体中文](README.zh-CN.md)

**A native, zero-rootfs-write Advanced Settings & Xiaomi CarWith (ICCOA CarLink) suite for Intel Atom (MCU2) Tesla vehicles — featuring hardware AES-NI acceleration, 5 GHz wireless & USB projection, Atom native fullscreen UI, Sentry live camera unlock, 5-layer pure in-memory OTA blocker, QtCar anti-reboot patch, and selectable Atom browser optimizations.**

<p>
  <img alt="Platform: Tesla Intel Atom / MCU2" src="https://img.shields.io/badge/platform-Tesla%20Intel%20Atom%20(MCU2)-d97706">
  <img alt="Verified firmware: 2026.2.11" src="https://img.shields.io/badge/verified%20firmware-2026.2.11-2563eb">
  <img alt="Reference vehicle: 2021 Model 3" src="https://img.shields.io/badge/reference%20vehicle-2021%20Model%203-b91c1c">
  <img alt="License: GPL-3.0" src="https://img.shields.io/badge/license-GPL--3.0-16a34a">
  <img alt="Root method: not provided" src="https://img.shields.io/badge/root%20method-not%20provided-475569">
</p>

> [!IMPORTANT]
> **Verified reference environment:** a **2021 Tesla Model 3**, **Intel Atom (MCU2)** infotainment computer, firmware **2026.2.11**.
> Other model years, models, hardware revisions, firmware versions, phones, or regions have **not** been validated — self-test at your own risk. AMD Ryzen (MCU3) cars use different binaries and offsets and are not supported by this codebase.
>
> **Root:** this project requires an already authorized root/SSH environment on your own vehicle. It **does not provide any root method** — no exploit, no privilege-escalation walkthrough, no keys, and no root-service setup instructions.
>
> **Safety & reversibility:** **zero writes to the read-only root filesystem (`/`, `/usr`, `/etc`)**, **zero `dm-verity` changes**, `QtCar` remains strictly in **AppArmor `enforce`**, every compiled ELF is verified **`0 YMM/ZMM`** (Goldmont-safe, zero AVX/AVX2), and every feature is **opt-in and 100% reversible**.

---

## What's Inside Tesla Advanced Set

Tesla Advanced Set integrates two native launcher entries into Tesla's QtCar UI — **`CarWith`** and **`高级设置` (`CW Settings`)** — organized as a Tesla V12-style 6-tab control center (`状态`, `画面与音频`, `全屏与哨兵`, `OTA 屏蔽`, `车机增强`, `系统与维护`) with full Day/Night mode adaptation and large readable in-car typography.

### 1. Live System Telemetry & 5 GHz Wireless / BLE Control (`状态`)
- **Vertical stacked live hardware monitor** (2 s refresh): **CPU** utilization & core count, **RAM** usage, and **`/home` Disk** usage with live thermal sensor temperatures and color-coded progress bars.
- **One-click Memory Optimization (`立即优化`)**: safely trims runtime logs and drops Linux PageCache.
- **Cooperative BSA BLE (`0xFCFB`) with late-attach & restart auto-recovery**: monitors `/var/run/bsa_server/bt-daemon-socket` inode/availability and automatically attaches or re-registers BLE advertising within 1.5 s whenever Tesla's on-demand `bsa_server` starts or restarts.
- **Self-healing 5 GHz SoftAP (`TeslaCW-5G`, ch 149 / 5745 MHz)**: preserves the `bcmdhd` P2P/AP slot in-place when Tesla's own Wi-Fi switch is toggled OFF/ON (avoiding `Multi p2p not supported` slot leaks), with built-in DHCPv4, on-screen numeric keypad for passphrase changes (default public placeholder `246813579`), and optional cellular internet sharing strictly isolated from `192.168.90.0/24`.

### 2. Native Xiaomi CarWith Projection — Wired USB & 5 GHz Wireless (`画面与音频`)
- **Intel Atom Goldmont Hardware AES-NI + PCLMULQDQ Acceleration** (`src/stage4/mbedtls_aesni_atom.c`): 128-bit XMM hardware intrinsics (`0 YMM/ZMM`, NIST SP 800-38D verified) accelerate ICCOA AES-128-GCM RTP video/audio decryption by ~20×, slashing `carwith-link` CPU load from ~25% down to ~3.9%.
- **Intel VAAPI (`iHD`) Zero-Copy H.264 Decoding + Crisp `FilterGood` Scaling**: direct window XRender composite with 4 px macroblock edge trim (eliminates left/right H.264 alignment white lines).
- **3 Native Aspect-Ratio Display Modes** (no forced stretching):
  - **Fullscreen-First (`全屏优先`)** (`1280×734` -> `1536×876` exact `1920:1100` ratio)
  - **Split-First (`分屏优先`)** (`1024×888` -> exact `1180:1020` ratio)
  - **Adaptive Fill (`自适应铺满`)**: automatically renegotiates exact native Split ↔ Fullscreen resolution with 450 ms settle debounce and frame-hold transition.
- **Zero-Stutter Async Audio Pipeline**: FAAD2 48 kHz stereo ALSA playback (`app_out_chromium` / `app_out_media`, 10–100% volume) with asynchronous one-shot Tesla DSP route sync (`audioctl source-select 0`) on playback start — zero `fork()` stalls during streaming.
- **Clean Multi-Touch & Native Tesla UX**: `QtCarTouch` multi-touch forwarding (blocks duplicate X11/XTest mouse injection), bezel edge-swipe Split ↔ Fullscreen gesture, steering-wheel left-scroll media control, reverse/blind-spot/park-assist auto-yield & restore, and auto-open on connect.

### 3. Atom Native Fullscreen UI & CN Sentry Live Camera (`全屏与哨兵`)
- **Atom MCU2 Native Fullscreen Visualization UI (no reboot)**: pure in-memory toggle unlocking the native draggable fullscreen visualization bar — does **not** swap or modify stock 3D vehicle models and auto-collapses when shifting into Drive.
- **CN Sentry Mode Remote Live Camera Unlock (P-gear interlocked)**: fail-closed MD5 verification + pure `/tmp` bind mounts for `QtCarServer` and `hermes-livestream` + in-memory `libQtCarGUI` feature gates. *(Car-side only; no proprietary APKs or bundles are redistributed in this repo.)*

### 4. 5-Layer Pure In-Memory OTA Update & Popup Blocker (`OTA 屏蔽`)
All 5 switches take effect **instantly in memory with zero disk writes and zero reboot**, verified against Atom `2026.2.11` byte signatures (fail-closed):
1. **OTA Domain & Popup Guard (`va.tesla.cn`)**: suppresses update popup DV + private `/etc/hosts` bind mount + `SoftwareUpdateManager::schedulerPopup()`.
2. **Disable Update Check**: `SoftwareInstallPopup::canUpdate()`.
3. **Hide Status-Bar Schedule Item**: `ScheduleStatusBarItem::updateAvailableChanged()`.
4. **Hide Update Status Icon**: `SoftwareUpdateStatusItem::updateIcon()`.
5. **Block Gear-Shift Update Manager**: `SoftwareUpdateManager::gearChanged()`.

### 5. QtCar Anti-Reboot & Reversible Vehicle Tweaks (`车机增强`)
- **QtCar Anti-Reboot Patch**: in-memory patch on `CarConfigChangeProcessRestarter::restartProcess()` to prevent spurious QtCar restarts triggered by CAN modules or config changes (fail-closed byte check).
- **Opt-in reversible passenger/convenience toggles** (all OFF by default, individually reversible + **One-Click Undo All**): Passenger Theater/Browser playback, Boombox custom horn in gear (preserves stock horn), and on-screen Seat Adjustment entry.

### 6. Atom Browser Optimization Suite, Service Mode & Soft Reboot (`系统与维护`)
Inspired by Tesla's `2026.44.25.2` Atom browser improvements — implemented with **zero rootfs writes** via Linux cgroup v1 limits and `/tmp` bind mounts (`scripts/browser_boost.sh`):
- **Selectable Browser Memory Cap (`1G` / `1.5G (factory)` / `2G (recommended)`)**: dynamically updates `chromium`, `chromium-gpu`, `chromium-app`, and `chromium-fullscreen` cgroup memory & memsw limits.
- **1.22× DPR Scaling & Session Restore**: `--force-device-scale-factor=1.22` + Chromium policy `RestoreOnStartup=1` (preserves tabs across minimize/restart).
- **Cache Expansion (`512MB` Disk + `256MB` Media)**: accelerates repeat web page loads via Chromium policy.
- **Built-in Ad & Tracker Blocker**: Chromium native `URLBlocklist` policy blocking common ad and analytics domains.
- **Service Mode (`维护模式`) & Soft Reboot QtCar (`软重启中控界面`)**: placed cleanly at the bottom of the tab, both **P-gear interlocked** (soft reboot requires double-tap confirmation; `carwith-rootd` automatically re-injects all icons and features into the new `QtCar` process).

---

## Interface Previews

> **Preview note:** the images below are offline documentation renders generated from the UI source (not in-car photographs), using generic placeholder names.

<table>
  <tr>
    <td width="50%" align="center"><img src="docs/images/preview-home-dark.png" alt="CarWith home screen waiting for connection (night mode)"></td>
    <td width="50%" align="center"><img src="docs/images/preview-settings-dark.png" alt="Settings UI preview (night mode)"></td>
  </tr>
  <tr>
    <td align="center"><sub>CarWith waiting screen (Wired USB & 5 GHz Wireless)</sub></td>
    <td align="center"><sub>Connectivity & Hotspot controls</sub></td>
  </tr>
  <tr>
    <td width="50%" align="center"><img src="docs/images/preview-settings-advanced.png" alt="Settings UI preview (day mode)"></td>
    <td width="50%" align="center"><img src="docs/images/preview-settings-keypad.png" alt="On-screen numeric keypad for hotspot password"></td>
  </tr>
  <tr>
    <td align="center"><sub>Day mode controls & one-click undo</sub></td>
    <td align="center"><sub>On-screen numeric keypad for hotspot password</sub></td>
  </tr>
</table>

Additional preview: [home — day mode](docs/images/preview-home-light.png).

---

## Architecture & Safe Persistence

```text
 Xiaomi Phone — Stock CarWith (ICCOA CarLink)
        │
        ├── USB AOA (libusb, xHCI cooldown guard) ───────────────┐
        │                                                        │
        └── 5 GHz Wi-Fi ── cw0 SoftAP (ch 149) + DHCP           │
             ▲ BSA BLE 0xFCFB (auto-attaches on bsa_server)      │
             │                                                   ▼
   ┌───────────────────────────────────────────────────────────────────────┐
   │  carwith-link (ICCOA session + Atom AES-NI/PCLMULQDQ + UIBC touch)    │
   │      ├─ H.264 → FFmpeg + Intel VAAPI iHD → X11 Pixmap                 │
   │      └─ AAC   → FAAD2 → ALSA 48kHz (async DSP route sync)             │
   └───────────────────────────────────────────────────────────────────────┘
        ▲                                                 ▲
   carwith-view (XRender FilterGood + 6-Tab Tesla V12 UI) │
        ▲                                                 │
   QtCar Plugins (libCarWithView.so / libCarWithSettings.so / carwith_sched4.so)
        └─ Fail-closed Build ID checks, Layout/Touch/Steering, In-Memory Tweaks

   carwith-rootd (0.0% idle CPU supervisor, 2-strike circuit breaker, AppArmor enforce)
   Persistence: /opt/games/var/carwith/ (settings.conf, link_state, SHA-256 verified boot.sh)
   Windows GUI: TeslaCarWith-Manager.exe ── existing authorized SSH ──► deploy / uninstall
```

### Persistence Behavior
- **Sleep / Wake & Soft Reboot (`QtCar`)**: `carwith-rootd` stays resident and automatically re-injects all apps, settings, and tweaks.
- **Hard Reboot / Cold Boot**: all packages, `settings.conf`, and phone pairing keys remain persisted in `/opt/games/var/carwith/`. Because the rootfs `/` is read-only `dm-verity` (never modified), run `sh /opt/games/var/carwith/boot.sh` after your authorized root/SSH environment is active (or invoke it at the end of your own post-boot script) to restore everything in ~5 seconds without rebooting.

### Source Map

| Path | Contents |
| --- | --- |
| [`src/common/`](src/common) | Firmware compatibility constants (Build IDs, ABI checks), X11 IPC atoms, `carwith-ctl` |
| [`src/stage4/`](src/stage4) | CarLink/AOA receiver, Atom AES-NI/PCLMULQDQ (`mbedtls_aesni_atom.c`), VAAPI video, async ALSA audio, 6-tab Settings & XRender compositor (`carwith_view4.c`) |
| [`src/stage5/`](src/stage5) | Self-healing 5 GHz SoftAP + DHCP/NAT (`carwith_wifi_ap.c`), auto-attaching BSA BLE (`carwith_bsa_ble.c`) |
| [`src/plugin/`](src/plugin) | QtCar `LoadPlugin` entries, layout/touch/steering bridge, pure in-memory tweaks (`carwith_tweaks.cpp`) |
| [`src/inject/`](src/inject) | `ptrace_call` helper and QtTimer scheduler plugin |
| [`src/rootd/`](src/rootd) | Low-overhead supervisor, rollback ledger, IPC for browser/sentry/service-mode/soft-reboot |
| [`src/manager_win/`](src/manager_win) | Standalone Windows install/uninstall GUI |
| [`scripts/`](scripts) | `deploy.sh`, `uninstall.sh`, `boot_persist.sh`, `uninstall_persist.sh`, `sentry_live_cam.sh`, `browser_boost.sh` |
| [`build_stage4.py`](build_stage4.py) / [`build_manager_exe.py`](build_manager_exe.py) | Zig 0.14.1 cross-compiler with automated `0 YMM/ZMM` ELF verifier and Windows EXE packager |

---

## Build from Source

See **[Build guide (English)](docs/BUILD.md)** · **[构建指南（简体中文）](docs/BUILD.zh-CN.md)**.

```powershell
py -3.13 -m pip install -r requirements-build.txt
# Supply your own legally obtained car firmware headers/libs in deps/sdk, deps/qt4, deps/syslibs
git clone https://github.com/luanqibazao0123-bot/touareg-iccoa.git third_party/touareg-iccoa
git -C third_party/touareg-iccoa checkout 5c1d5f93759938e4ccda8a80a41ca8118ae99966
git -C third_party/touareg-iccoa apply ../../docs/patches/iccoa_session_idr_gate.patch
$env:ZIG = "C:\path\to\zig.exe"    # Zig 0.14.1
py -3.13 .\build_stage4.py
py -3.13 .\build_manager_exe.py
```

Outputs (ignored by Git): `build/carwith-stage4-0.1.0.tar.gz` and `dist/TeslaCarWith-Manager.exe`.

---

## Compatibility, Privacy & Disclaimer

| Item | Verified Reference |
| --- | --- |
| Vehicle | **2021 Tesla Model 3** |
| MCU | **Intel Atom (MCU2)** — Intel Atom A3950 @ 1.60 GHz (Goldmont, AES-NI/PCLMULQDQ, Intel HD 505 `iHD`) |
| Firmware | **2026.2.11** (Qt 4.8.7 `QtCar`, Buildroot Linux, X11) |

- **Other vehicles, trims, chips (AMD Ryzen / MCU3), or firmware versions are unvalidated — self-test at your own risk.**
- This public repository is a clean, sanitized export: **zero personal passwords, MACs, VINs, phone serials, SSH keys, firmware dumps, APKs/bundles, logs, or local paths**. Default hotspot passphrase is the public placeholder `246813579` — change it before use.
- **No root method is provided.** This independent hobbyist research project is **not affiliated with or endorsed by Tesla, Inc., Xiaomi Corporation, or Broadcom**. Provided **“AS IS”** under **GNU GPL v3.0** ([LICENSE](LICENSE)); see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for upstream credits. Always test while parked in P gear.

---

## Support / 赞赏支持

If Tesla Advanced Set helped you, feel free to buy the author a coffee! / 如果本项目对你有帮助，欢迎请作者喝一杯咖啡：

<table align="center">
  <tr>
    <td align="center" width="300">
      <a href="https://buymeacoffee.com/victorhall6055" target="_blank">
        <img src="https://img.shields.io/badge/Buy%20Me%20A%20Coffee-Sponsor-FFDD00?style=for-the-badge&logo=buy-me-a-coffee&logoColor=black" alt="Buy Me A Coffee" width="240" />
      </a>
      <br/><br/>
      <a href="https://buymeacoffee.com/victorhall6055">BUY ME A COFFEE</a>
    </td>
    <td align="center" width="300">
      <img src="docs/images/sponsor_qr.png" alt="WeChat Sponsor QR 1" width="220" />
    </td>
    <td align="center" width="300">
      <img src="docs/images/sponsor_p4can.jpg" alt="WeChat Sponsor QR 2" width="220" />
    </td>
  </tr>
</table>
