# Tesla Advanced Set

[English](README.md) · [简体中文](README.zh-CN.md)

**A native, zero-rootfs-write Advanced Settings & Xiaomi CarWith (ICCOA CarLink) enhancement suite for Intel Atom (MCU2) Tesla vehicles — featuring hardware AES-NI acceleration, 5 GHz self-healing wireless & wired USB projection, live CPU/RAM/Disk telemetry, Atom native fullscreen UI, CN Sentry live camera unlock, 5-layer pure in-memory OTA blocker, QtCar anti-reboot patch, and an Atom infotainment & browser smoothness suite modeled after Tesla's `2026.44.25.2` OTA (`1G/1.5G/2G` memory cap, `1.22×` DPR scaling & session restore, `512MB` cache expansion, ad blocker), Service Mode, and P-gear soft reboot.**

<p>
  <img alt="Platform: Tesla Intel Atom / MCU2" src="https://img.shields.io/badge/platform-Tesla%20Intel%20Atom%20(MCU2)-d97706">
  <img alt="Verified firmware: 2026.2.11" src="https://img.shields.io/badge/verified%20firmware-2026.2.11-2563eb">
  <img alt="Reference vehicle: 2021 Model 3" src="https://img.shields.io/badge/reference%20vehicle-2021%20Model%203-b91c1c">
  <img alt="License: GPL-3.0" src="https://img.shields.io/badge/license-GPL--3.0-16a34a">
  <img alt="Root method: not provided" src="https://img.shields.io/badge/root%20method-not%20provided-475569">
</p>

> [!IMPORTANT]
> **Built strictly for `2026.2.11` Intel Atom (MCU2) vehicles — DO NOT use directly on any other firmware version!**
> **Verified reference environment:** **2021 Tesla Model 3**, **Intel Atom (MCU2)** infotainment computer, firmware **`2026.2.11`**.
> Other model years, models, hardware revisions, firmware versions, phones, or regions have **not** been validated — **do not install directly on other firmware versions** (`deploy.sh` and the plugins enforce strict GNU Build ID checks and will refuse mismatched binaries). AMD Ryzen (MCU3) vehicles use different binaries and offsets and are not supported.
>
> **Root access:** This project requires an already authorized root/SSH environment on your own vehicle. It **does not provide any root method** — no exploit, no privilege-escalation tutorial, no keys, and no instructions for obtaining root.
>
> **Safety & reversibility:** **Zero writes to the read-only root filesystem (`/`, `/usr`, `/etc`)**, **zero `dm-verity` modifications**, `QtCar` stays strictly in **AppArmor `enforce`**, every compiled ELF binary is verified **`0 YMM/ZMM`** (Goldmont-safe, zero AVX/AVX2), and every enhancement is **opt-in and 100% reversible**.

---

## Prebuilt Downloads (`2026.2.11` Atom MCU2 Only)

> [!WARNING]
> **Firmware-Specific Warning:** The prebuilt binaries below are compiled **exclusively for Intel Atom (MCU2) vehicles running firmware `2026.2.11`**. Do **not** use them directly on other firmware versions or AMD Ryzen (MCU3) vehicles.

| File | Purpose | Target |
| --- | --- | --- |
| [`releases/TeslaCarWith-Manager.exe`](releases/TeslaCarWith-Manager.exe) ([SHA-256](releases/TeslaCarWith-Manager.exe.sha256)) | Windows one-click install / uninstall GUI (embeds the full Stage 4–6 package & rollback scripts) | **2026.2.11 Intel Atom (MCU2) only** |
| [`releases/TeslaBundleHook-1.3.apk`](releases/TeslaBundleHook-1.3.apk) | Android LSPosed module (companion hook for CN Sentry remote live camera access in Tesla App) | Android + LSPosed (scope: Tesla) |

---

## Latest Interface Previews (6-Tab Tesla V12 Native UI)

> **Preview note:** The screenshots below are 2× supersampled offline documentation renders faithfully generated from the latest UI layout in [`src/stage4/carwith_view4.c`](src/stage4/carwith_view4.c) (not in-car photographs), using generic placeholder names and the default public hotspot passphrase `246813579`.

<table>
  <tr>
    <td width="50%" align="center"><img src="docs/images/preview-tab0-status-dark.png" alt="Tab 0: Status, Live Hardware Monitor, BLE & 5GHz AP (Night Mode)"></td>
    <td width="50%" align="center"><img src="docs/images/preview-tab1-display-dark.png" alt="Tab 1: Display Modes, Audio & Auto-Restore (Night Mode)"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>Tab 1 · Status (`状态`)</b>: Vertical CPU/RAM/Disk telemetry + °C, one-click memory optimizer, BLE 0xFCFB, self-healing 5 GHz SoftAP & 4G sharing</sub></td>
    <td align="center"><sub><b>Tab 2 · Display & Audio (`画面与音频`)</b>: Fullscreen / Split / Adaptive Fill modes, volume, ALSA sink, auto-open & reverse-gear restore</sub></td>
  </tr>
  <tr>
    <td width="50%" align="center"><img src="docs/images/preview-tab2-fullscreen-sentry.png" alt="Tab 2: Atom Native Fullscreen UI & CN Sentry Live Camera"></td>
    <td width="50%" align="center"><img src="docs/images/preview-tab3-ota-dark.png" alt="Tab 3: 5-Layer Pure In-Memory OTA Blocker"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>Tab 3 · Fullscreen & Sentry (`全屏与哨兵`)</b>: Atom MCU2 native fullscreen UI (no reboot, stock 3D model untouched) & CN Sentry remote live camera unlock</sub></td>
    <td align="center"><sub><b>Tab 4 · OTA Blocker (`OTA 屏蔽`)</b>: 5 independent pure in-memory OTA update & popup blockers with fail-closed byte checks</sub></td>
  </tr>
  <tr>
    <td width="50%" align="center"><img src="docs/images/preview-tab4-tweaks-light.png" alt="Tab 4: Vehicle Enhancements & QtCar Anti-Reboot (Day Mode)"></td>
    <td width="50%" align="center"><img src="docs/images/preview-tab5-system-browser.png" alt="Tab 5: Atom Browser Optimizations, Service Mode & Soft Reboot"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>Tab 5 · Vehicle Tweaks (`车机增强` · Day Mode)</b>: Passenger theater, Boombox in gear, seat adjustment, QtCar anti-reboot patch & one-click undo all</sub></td>
    <td align="center"><sub><b>Tab 6 · System & Maintenance (`系统与维护`)</b>: Atom browser 1G/1.5G/2G memory cap, 1.22× scaling & session restore, 512MB cache, ad blocker, Service Mode & P-gear soft reboot</sub></td>
  </tr>
  <tr>
    <td width="50%" align="center"><img src="docs/images/preview-home-dark.png" alt="CarWith Waiting Home Screen (Night Mode)"></td>
    <td width="50%" align="center"><img src="docs/images/preview-settings-keypad.png" alt="On-screen numeric keypad for hotspot password"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>CarWith App Home</b>: Wired USB AOA & 5 GHz Wireless standby screen (<a href="docs/images/preview-home-light.png">Day Mode preview</a>)</sub></td>
    <td align="center"><sub><b>Hotspot Password Keypad</b>: In-car numeric keypad for live 5 GHz SoftAP passphrase updates (≥ 8 digits)</sub></td>
  </tr>
</table>

---

## Complete Feature List

Tesla Advanced Set installs two native launcher apps in Tesla's QtCar interface — **`CarWith`** and **`高级设置` (`CW Settings`)** — backed by a lightweight `0.0%` idle CPU supervisor (`carwith-rootd`).

### 1. Native Xiaomi CarWith (ICCOA CarLink) Projection — Wired USB & 5 GHz Wireless

| Category | Feature & Implementation Details |
| --- | --- |
| **Wired USB AOA** | Direct car-side USB AOA receiver via `libusb` (`src/stage4/linux_aoa_usb.c`), with xHCI port connect-rate cooldown protection, automatic switch from wireless standby on plug-in, and unified `car_id` (single car entry on the phone across USB and Wi-Fi). |
| **5 GHz Wireless SoftAP** | Built-in `cw0` 5 GHz AP (`TeslaCW-5G`, ch 149 / 5745 MHz) with embedded DHCPv4 server (`src/stage5/carwith_wifi_ap.c`). Self-heals in-place when Tesla's native Wi-Fi switch is toggled OFF/ON (prevents `bcmdhd` `Multi p2p not supported` slot leaks, auto-recovers in ~3 s). |
| **Auto-Attaching BSA BLE (`0xFCFB`)** | Cooperative Broadcom BSA BLE UnionShare advertiser (`src/stage5/carwith_bsa_ble.c`). Continuously monitors `/var/run/bsa_server/bt-daemon-socket` inode/availability — even if `bsa_server` starts later or restarts after sleep/BT toggle, BLE advertising auto-attaches within 1.5 s. First-pairing PIN: `123456`. |
| **Optional 4G Cellular Sharing** | Dedicated isolated iptables chains (`CARWITH_AP` / `CARWITH_FWD` / `CARWITH_NAT`) allow hotspot clients to share the car's cellular internet while explicitly blocking traffic to the vehicle internal subnet `192.168.90.0/24`. |
| **Hardware AES-NI + PCLMULQDQ Acceleration** | Custom Goldmont 128-bit XMM intrinsics (`src/stage4/mbedtls_aesni_atom.c` + `mbedtls_config_atom.h`, verified `0 YMM/ZMM` and NIST SP 800-38D AES-128-GCM/ECB test vectors). Accelerates ICCOA RTP stream decryption by ~20×, dropping `carwith-link` CPU load from ~25% down to **~3.9%**. |
| **Hardware VAAPI Video + Crisp Scaling** | FFmpeg Intel VAAPI (`iHD`) zero-copy H.264 decoding directly to X11 Pixmap with software fallback; direct-window XRender hardware bilinear scaling (`FilterGood`) + 4 px horizontal edge trim to eliminate H.264 macroblock alignment white lines in fullscreen. |
| **3 Native Aspect-Ratio Canvas Modes** | No forced stretching: **Fullscreen-First** (`1280×734` → `1536×876` exact `1920:1100`), **Split-First** (`1024×888` exact `1180:1020`), and **Adaptive Fill** (`自适应铺满` — auto-renegotiates exact native Split ↔ Fullscreen resolution with 450 ms settle debounce and frame-hold). |
| **Zero-Stutter Async ALSA Audio** | FAAD2 AAC decode → 48 kHz stereo ALSA (`app_out_chromium` or `app_out_media`, 10–100% live gain). One-shot asynchronous Tesla DSP route sync (`audioctl source-select 0`) on playback start — zero synchronous `fork()` stalls during streaming (`0` dropped PCM bytes). |
| **Multi-Touch, Gestures & Native UX** | Native `QtCarTouch` multi-touch forwarding (blocks duplicate X11/XTest mouse re-entry), narrow-bezel edge-swipe Split ↔ Fullscreen gesture (`56 px / 64 px`), native top pull-down dismiss, left steering-wheel media controls (prev/next/play-pause; restores stock signals on exit), reverse/blind-spot/park-assist/driver-alert auto-yield & timed restore, auto-open on connect, layout persistence, and Tesla Day/Night theme sync. |

### 2. Live Hardware Telemetry & System Optimization (`状态`)

| Feature | Details |
| --- | --- |
| **Vertical Stacked Live Hardware Monitor** | Refreshes every 2 seconds directly from Linux `/proc` & `hwmon`/`thermal_zone`: **CPU** usage, core count & °C; **RAM** usage (GB / %) & °C; **`/home` Disk** usage (GB / %) & °C, with color-coded progress bars. |
| **One-Click Memory Optimizer (`立即优化`)** | Safely truncates oversized runtime logs and drops Linux PageCache (`/proc/sys/vm/drop_caches = 1`) to reclaim memory without interrupting running car services. |
| **Wireless & Device Controls** | Independent toggles for **BLE 0xFCFB**, **5 GHz Hotspot**, **4G Internet Sharing**, on-screen **Hotspot Password** keypad (default public placeholder `246813579`), **One-Click Repair**, **Pair New Phone**, and **Unpair**. |

### 3. Atom Native Fullscreen UI & CN Sentry Live Camera (`全屏与哨兵`)

| Feature | Details | Reversibility |
| --- | --- | --- |
| **Atom Native Fullscreen UI (No Reboot)** | Pure in-memory patch on `VehicleUtils::supportsExtendedAutopilotViz()` and `allowExtendedAutopilotVizForCurrentShiftState()` unlocking Tesla's native draggable fullscreen car-visualization panel. Does **not** swap or alter stock 3D vehicle models; auto-collapses when shifting into Drive. | Toggle OFF restores original bytes immediately (no reboot). |
| **CN Sentry Mode Remote Live Camera Unlock** | **P-gear interlocked**. Fail-closed MD5 verification on `2026.2.11` binaries + pure `/tmp` bind mounts for `QtCarServer` and `hermes-livestream` + in-memory `libQtCarGUI` feature gates (`hasMobileDashcamViewer`, `mobileDashcamViewerEnabled`, `hasWebcamFeature`, `hasWebcamLocale`). *(Car-side only; CN Android clients require a separate compatible LSPosed bundle hook, not redistributed here.)* | Toggle OFF, stop, or uninstall unmounts `/tmp` overlays and restores factory services. |

### 4. 5-Layer Pure In-Memory OTA Update & Popup Blocker (`OTA 屏蔽`)

All 5 switches apply **instantly in memory with zero disk writes and zero reboot**, protected by strict `2026.2.11` Atom byte-signature verification (fail-closed):

| # | Switch | Mechanism / Patched Target |
| --- | --- | --- |
| 1 | **OTA Domain & Popup Guard (`va.tesla.cn`)** | Sets `GUI_suppressSoftwareUpdatePopup=true`, bind-mounts a private `/etc/hosts` blackholing `va.tesla.cn`, and patches `SoftwareUpdateManager::schedulerPopup()` (`ret; nop3`). Syncs all 4 sub-switches when toggled. |
| 2 | **Disable OTA Update Check** | `SoftwareInstallPopup::canUpdate()` (`41545553` → `31c0c390`, returns `0`). |
| 3 | **Hide Status-Bar Update Item** | `ScheduleStatusBarItem::updateAvailableChanged()+0x88` (`400f95c6` → `31f69090`). |
| 4 | **Hide Update Popup Icon** | `SoftwareUpdateStatusItem::updateIcon()+0x2a` (`400f9fc6` → `31f69090`). |
| 5 | **Block Software Update Gear Manager** | `SoftwareUpdateManager::gearChanged()` (`41545553` → `c3909090`, prevents D→P shift update popups). |

### 5. QtCar Anti-Reboot Patch & Optional Vehicle Tweaks (`车机增强`)

All toggles are **OFF by default**, individually reversible, and restorable via a single **One-Click Undo All (`一键撤销`)** button:

| Switch | Behavior on Verified Atom `2026.2.11` |
| --- | --- |
| **QtCar Anti-Reboot Patch** | Pure in-memory patch on `CarConfigChangeProcessRestarter::restartProcess()` (`41574156` → `c3909090`, fail-closed) to prevent spurious QtCar restarts caused by external CAN modules or config-change triggers. |
| **Watch Theater While Driving** | Enables passenger-play DataValues (`FEATURE_disablePassengerPlay=false`, `FEATURE_ignorePassengerPlaySeatSensor=true`, `GUI_arcadePassengerPlayAllowed=true`, `GUI_theaterIsLimitedToAudioOnly=false`, `GUI_browserIsLimitedToAudioOnly=false`) + in-memory theater/browser gates for front passenger use only. |
| **Custom Horn While Driving** | Keeps Boombox custom horn available in gear without touching `GUI_disableHorn` (stock horn remains fully functional). |
| **Seat Adjustment Entry** | Sets `FEATURE_enableSeatAdjustment=true` to expose on-screen seat adjustment controls. |
| **One-Click Undo All (`一键撤销`)** | Disables all vehicle tweaks, all 5 OTA patches, QtCar anti-reboot, Atom fullscreen UI, Sentry live camera, and resets all browser optimizations back to 100% factory defaults. |

### 6. Atom Infotainment & Browser Smoothness Suite (Modeled After `2026.44.25.2` OTA), Service Mode & Soft Reboot (`系统与维护`)

Modeled after Tesla's official **`2026.44.25.2`** Holiday Update Atom browser & infotainment smoothness optimizations — brought to `2026.2.11` with **zero writes to the read-only rootfs** via Linux cgroup v1 tuning and `/tmp` bind mounts ([`scripts/browser_boost.sh`](scripts/browser_boost.sh)):

| Control | How It Improves Atom Infotainment Smoothness |
| --- | --- |
| **Selectable Browser Memory Cap (`1G` / `1.5G` / `2G`)** | Doubles the effective Chromium RAM headroom up to **`2G` (recommended)** (or `1G` / factory `1.5G`) across `chromium`, `chromium-gpu`, `chromium-app`, `chromium-app-gpu`, and `chromium-fullscreen` with safe `memsw`-first ordering — drastically reducing OOM tab reloads and UI stutter. |
| **1.22× DPR Scaling & Session Restore** | Bind-mounts `/tmp` overlay onto `/etc/chromium.env` (`--force-device-scale-factor=1.22`, `--renderer-process-limit=4`) to lighten Atom HD 505 GPU/rasterizer load while sharpening page legibility, and sets `RestoreOnStartup=1` so open tabs & sessions survive minimize/restart. |
| **Browser Cache Expansion (`512MB` + `256MB` Media)** | Expands Chromium `DiskCacheSize` to `512 MB` and `MediaCacheSize` to `256 MB`, cutting redundant network fetches and speeding up repeat page & media loads. |
| **Built-in Ad & Tracker Blocker** | Injects Chromium native `URLBlocklist` policy blocking common ad and analytics tracker scripts, reducing Atom CPU & RAM overhead during browsing. |
| **Service Mode (`维护模式`)** | **P-gear interlocked** one-tap entry into Tesla's native Service Mode diagnostics (`sdv GUI_serviceMode true`). |
| **Soft Reboot UI (`软重启中控界面`)** | **P-gear interlocked + double-tap confirmation** restart of `QtCar` (~10 s). Preserves hotspot & settings; `carwith-rootd` automatically re-injects all icons and tweaks into the new `QtCar`. |

> **Note:** Upgrading the underlying Chromium engine version (v140 → v155) or resizing the `/home` partition quota requires an official read-only firmware update; the suite above delivers the memory, scaling/session-retention, caching, and ad-blocking smoothness gains safely within user-space without modifying the rootfs.

### 7. Safe Architecture, Persistence & Windows One-Click Manager

- **Fail-Closed Compatibility Guard**: Every QtCar plugin verifies exact GNU Build IDs (`QtCar`, `libQtCarGUI`, `libQtCarUIFramework`) and `ExternalInteractiveView` ABI size (`0x900`) before touching memory; any mismatch aborts cleanly.
- **2-Strike Circuit Breaker & Rollback Ledger**: `carwith-rootd` (`0.0%` idle CPU) tracks every PID, bind mount, and iptables chain; if `QtCar` fails twice within 10 s, it rolls back automatically and restores AppArmor `enforce`.
- **Zero-Rootfs-Write Persistence (`/opt/games/var/carwith/`)**: Persists the SHA-256 verified release tarball, `boot.sh`, `uninstall.sh`, `settings.conf`, and phone pairing keys (`link_state/`), auto-synced every 30 s.
  - **Sleep/wake & Soft Reboot**: 100% automatic recovery (no action required).
  - **Hard Reboot / Cold Boot**: Because `/` is read-only `dm-verity` (never modified), invoke this single non-blocking idempotent line after your authorized root/SSH environment is up:
    ```sh
    [ -f /opt/games/var/carwith/boot.sh ] && sh /opt/games/var/carwith/boot.sh >/tmp/carwith-boot.log 2>&1 &
    ```
- **Windows One-Click Manager GUI (`TeslaCarWith-Manager.exe`, [`src/manager_win/`](src/manager_win))**: Embeds the car package and scripts, uses Windows built-in OpenSSH (`ssh.exe` / `scp.exe -O`) over your existing authorized SSH access, enforces P-gear confirmation, verifies SHA-256 on the car, and supports **Check Status**, **Install/Update**, **Stop Only**, and **Full Uninstall (Restore Factory)**.

---

## Architecture & Source Map

```text
 Xiaomi Phone — Stock CarWith (ICCOA CarLink)
        │
        ├── USB AOA (libusb, xHCI cooldown guard) ────────────────┐
        │                                                         │
        └── 5 GHz Wi-Fi ── cw0 SoftAP (ch 149) + DHCP            │
             ▲ BSA BLE 0xFCFB (auto-attaches on bsa_server)       │
             │                                                    ▼
   ┌────────────────────────────────────────────────────────────────────────┐
   │  carwith-link (ICCOA session + Atom AES-NI/PCLMULQDQ + UIBC touch)     │
   │      ├─ H.264 → FFmpeg + Intel VAAPI iHD → X11 Pixmap                  │
   │      └─ AAC   → FAAD2 → ALSA 48 kHz (async one-shot DSP route sync)    │
   └────────────────────────────────────────────────────────────────────────┘
        ▲                                                 ▲
   carwith-view (XRender FilterGood + 6-Tab Tesla V12 UI) │
        ▲                                                 │
   QtCar Plugins (libCarWithView.so / libCarWithSettings.so / carwith_sched4.so)
        └─ Fail-closed Build ID checks, Layout/Touch/Steering, In-Memory Tweaks

   carwith-rootd (0.0% idle CPU supervisor, 2-strike circuit breaker, AppArmor enforce)
   Persistence: /opt/games/var/carwith/ (settings.conf, link_state, SHA-256 boot.sh)
   Windows GUI: TeslaCarWith-Manager.exe ── existing authorized SSH ──► deploy / uninstall
```

| Path | Contents |
| --- | --- |
| [`src/common/`](src/common) | Firmware compatibility constants (Build IDs, ABI/offset checks), X11 IPC atoms, `carwith-ctl` |
| [`src/stage4/`](src/stage4) | CarLink/AOA receiver, **Atom AES-NI/PCLMULQDQ** (`mbedtls_aesni_atom.c`, `mbedtls_config_atom.h`), VAAPI video, async ALSA audio, 6-tab Tesla V12 Settings & XRender compositor (`carwith_view4.c`), diagnostic probes |
| [`src/stage5/`](src/stage5) | Self-healing 5 GHz SoftAP + DHCP/NAT (`carwith_wifi_ap.c`), auto-attaching BSA BLE (`carwith_bsa_ble.c`) |
| [`src/plugin/`](src/plugin) | QtCar `LoadPlugin` entries, layout/touch/steering bridge, pure in-memory tweaks (`carwith_tweaks.cpp`) |
| [`src/inject/`](src/inject) | `ptrace_call` helper and in-process QtTimer scheduler plugin |
| [`src/rootd/`](src/rootd) | Supervisor daemon, rollback ledger, OTA `/etc/hosts` bind mount, IPC for browser/sentry/service-mode/soft-reboot |
| [`src/manager_win/`](src/manager_win) | Standalone Windows install/uninstall GUI |
| [`scripts/`](scripts) | `deploy.sh`, `uninstall.sh`, `boot_persist.sh`, `uninstall_persist.sh`, `sentry_live_cam.sh`, `browser_boost.sh` |
| [`assets/`](assets) | App icons and Tesla launcher descriptors |
| [`docs/`](docs) | Bilingual build guides, UI previews, upstream patch, sponsor images |
| [`build_stage4.py`](build_stage4.py) / [`build_manager_exe.py`](build_manager_exe.py) | Zig 0.14.1 cross-compiler with automated `0 YMM/ZMM` ELF verifier and Windows EXE packager |

---

## Build from Source

See detailed build instructions: **[Build guide (English)](docs/BUILD.md)** · **[构建指南（简体中文）](docs/BUILD.zh-CN.md)**.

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

## Compatibility & Privacy

| Item | Verified Reference Environment |
| --- | --- |
| Vehicle | **2021 Tesla Model 3** |
| MCU / CPU | **Intel Atom (MCU2)** — Intel Atom A3950 @ 1.60 GHz (Goldmont, AES-NI / PCLMULQDQ, Intel HD Graphics 505 `iHD`) |
| Firmware | **2026.2.11** (Qt 4.8.7 `QtCar`, Buildroot Linux, X11) |

- **Sanitized Public Export**: This repository is a clean export with **zero personal hotspot passwords, MAC addresses, VINs, phone serials, SSH keys, vehicle logs, firmware dumps, APKs/bundles, or local machine paths**. The default hotspot passphrase is the public placeholder **`246813579`** — change it in `状态` before enabling the hotspot.
- Before posting logs or screenshots in GitHub Issues, always redact VINs, device serials, MAC/IP addresses, phone names, and credentials.

---

## Credits & License

- Original code in this repository is licensed under **GNU General Public License v3.0** ([LICENSE](LICENSE)).
- Built with reference to open-source research including **touareg-iccoa**, **allplay-tesla**, **tesla-apviz-models**, **tesla-cn-live-camera-mod**, **RootSSHCarPlay**, **FAAD2**, and **mbedTLS**. Full attribution and third-party terms are listed in **[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)**.

---

## ⚠️ Disclaimer / 免责声明

> [!CAUTION]
> **Please read carefully before building, installing, or using this software:**
>
> 1. **No Affiliation**: This is an independent, non-commercial hobbyist research project. It is **not affiliated with, sponsored by, authorized by, or endorsed by Tesla, Inc., Xiaomi Corporation, the ICCOA/CarLink alliance, Broadcom, or any vehicle/phone manufacturer**. All trademarks belong to their respective owners.
> 2. **No Root Method Provided**: This repository does **not** contain or distribute any vulnerability exploit, root acquisition tool, private key, or guide for bypassing vehicle access controls. Use only on vehicles and software that you own or are legally authorized to modify.
> 3. **Use at Your Own Risk ("AS IS")**: Installing, modifying, or running third-party software on an automotive infotainment system may cause unexpected crashes, loss of infotainment features, connectivity issues, failed OTA updates, or voiding of manufacturer warranty. This software is provided **"AS IS", without warranty of any kind**, express or implied. The author assumes **no responsibility or liability** for any vehicle damage, data loss, warranty loss, legal consequence, or personal injury resulting from its use.
> 4. **Driving Safety & Legal Compliance**:
>    - **Always install, configure, toggle experimental features, enter Service Mode, or perform Soft Reboot ONLY while safely parked in P gear.**
>    - **Never watch video or interact with debug/settings interfaces while driving.** Optional passenger-play / Boombox / OTA features are **disabled by default** and may be restricted or prohibited by local traffic laws — you are solely responsible for ensuring lawful and safe operation in your jurisdiction.
>    - OTA blocking is best-effort only and does not cancel updates already scheduled or downloaded.
> 5. **Firmware Sensitivity**: Binary offsets and Build IDs are strictly verified for **2021 Model 3 Intel Atom (MCU2) firmware `2026.2.11`** only. Do not force-load on mismatched firmware or AMD Ryzen (MCU3) vehicles.

---

## ❤️ Support / 赞赏支持

If **Tesla Advanced Set** helped you, feel free to buy the author a coffee! / 如果本项目对你有帮助，欢迎请作者喝一杯咖啡：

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
