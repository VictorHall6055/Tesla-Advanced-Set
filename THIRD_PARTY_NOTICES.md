# Third-party notices / 第三方声明

This repository contains original glue, UI, plugin and integration code. It depends on, links against, or was developed with reference to the projects below. Those projects keep their own licenses; nothing here changes them. No third-party source tree, firmware, binary or SDK is bundled in this repository except where explicitly noted.

本仓库包含原创的整合、界面、插件与适配代码。它依赖、链接或参考了下列项目；这些项目保留各自的许可证，本仓库不改变其许可条款。除了明确说明的部分，本仓库**没有打包**任何第三方源码树、固件、二进制或 SDK。

## Build-time and runtime dependencies

| Project / component | How it is used | License / notice |
| --- | --- | --- |
| [luanqibazao0123-bot/touareg-iccoa](https://github.com/luanqibazao0123-bot/touareg-iccoa) (pinned commit `5c1d5f93759938e4ccda8a80a41ca8118ae99966`) | Source of the ICCOA CarLink session, AOA transport, crypto and channel logic compiled into `carwith-link`; not bundled here. | GNU GPL v2.0 per upstream README/LICENSE. See upstream `LICENSE`; third-party components inside it (FAAD2, mbedTLS) keep their own terms. |
| [XiaoMiku01/allplay-tesla](https://github.com/XiaoMiku01/allplay-tesla) | Prior art and architectural reference for running a third-party projection client on Intel Atom QtCar: native QtCar plugin, layout controller, touch and steering-wheel interception patterns. | GNU GPL v3.0. See upstream `LICENSE`. |
| [DooperJ/tesla-apviz-models](https://github.com/DooperJ/tesla-apviz-models) | Reference for unlocking the native Atom MCU2 fullscreen visualization UI (implemented here as a pure in-memory toggle without 3D vehicle model replacement). | Upstream terms apply; no assets or models bundled. |
| [981773252/tesla-cn-live-camera-mod](https://github.com/981773252/tesla-cn-live-camera-mod) | Reference for CN Sentry Mode remote live camera unlock workflow. No third-party APKs or bundles are redistributed here. | Upstream terms apply. |
| [ldchenzee/RootSSHCarPlay](https://ldchenzee.github.io/RootSSHCarPlay/) | Research reference for preventing spurious QtCar config-change restarts (`CarConfigChangeProcessRestarter`). | Upstream terms apply; implemented independently with fail-closed byte checks. |
| [jiahao2333/PlaidBox-Apps](https://github.com/jiahao2333/PlaidBox-Apps) | Research reference for the names of QtCar passenger-play / seat-adjustment DataValues and the best-effort OTA domain-block concept. No code from this AGPL-3.0 project is copied into this repository. | AGPL-3.0 (upstream). |
| [ouzc12358/coilshift-repo](https://github.com/ouzc12358/coilshift-repo) | Research reference for how the Boombox `GUI_pesHornSoundEnabled` / `GUI_disableHorn` settings are gated on newer AMD firmwares. This project only writes the DataValue; it does not include the coilshift binary patches or code. | Upstream terms apply; no code is bundled. |
| **FAAD2** | AAC audio decoding in `carwith-link`, via the ICCOA dependency. | GPL-2.0 (AAC codec licensing restrictions also apply; see upstream `COPYING`). Not bundled. |
| **mbedTLS 3.6.2** | ECDH/AES-GCM authentication in the ICCOA stack. | Dual-licensed Apache-2.0 OR GPL-2.0-or-later; see upstream `third_party/mbedtls/LICENSE`. Not bundled. |
| **FFmpeg / libavcodec, libavutil** | H.264 decoding and VAAPI hwaccel interface. | LGPL/GPL depending on build; system libraries provided by the target firmware. |
| **libva / libva-x11** | VAAPI access to the Intel `iHD` driver. | MIT-style licenses; system libraries on the target. |
| **libusb-1.0** | USB AOA host access. | LGPL-2.1-or-later; system library on the target. |
| **ALSA (libasound)** | 48 kHz stereo playback. | LGPL-2.1-or-later; system library on the target. |
| **X11, XRender, Cairo** | X11 windows/atoms, XRender composition and vector UI drawing. | Their respective MIT/LGPL/MPL-style licenses; system libraries on the target. |
| **Qt 4.8.7 / QtCar** | The car's original infotainment runtime and the host for the plugins. | Qt licensing and Tesla's own software terms. Not bundled. |
| **Broadcom BSA (`libbsa.so`)** | Tesla's existing Bluetooth stack, used at runtime through its ABI for BLE advertising. | Proprietary to its owners; not bundled. |
| **Microsoft Windows OpenSSH Client** | Optional Windows manager uploads files through the user's existing authorized SSH connection. | Microsoft/OpenSSH licenses. Not bundled. |
| **Zig 0.14.1** | Cross compiler used by the build scripts. | MIT. Not bundled. |
| **Capstone**, **pyelftools**, **Pillow** | Build-time ELF/instruction checks and hero image conversion. | Respective open-source licenses; install from `requirements-build.txt`. Not bundled. |
| **OneAboveAll1964/ft-app** | Studied as ICCOA / phone-side research prior art. | MIT License with Attribution, copyright 2026 OneAboveAll1964; see upstream. No code from it is bundled here. |
| **Markdown badges** | README badges are loaded from `img.shields.io`; no code or tracking asset is stored in this repository. | Shields.io project terms. |

## Notes

- License texts and commit pins for the build dependency must be read from the upstream projects at the pinned commit. The project does not claim ownership of any upstream code or trademarks.
- If you redistribute compiled binaries, review the licenses of every statically or dynamically linked component for your jurisdiction and distribution model. This notice is informational, not legal advice.
- Tesla, Model 3, Xiaomi, CarWith, ICCOA, CarLink, Broadcom, Qt and other names are trademarks of their respective owners. This independent project is not affiliated with or endorsed by them.
- The two reward QR images in `docs/images/` are the author's own images, reproduced from the author's earlier repositories.
