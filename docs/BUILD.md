# Build guide

[English](BUILD.md) · [简体中文](BUILD.zh-CN.md)

This guide rebuilds the two deliverables from source:

- `build/carwith-stage4-0.1.0.tar.gz` — the car-side package (ELF binaries, Qt services and scripts);
- `dist/TeslaCarWith-Manager.exe` — the Windows installer/uninstaller that embeds that package.

No compiled output, firmware image or vendor SDK is checked into this repository. The build reads proprietary and third-party material from paths **you** provide.

## 1. Requirements

| Component | Purpose / tested value |
| --- | --- |
| Host | Windows 10/11 x64. The scripts are written for Python 3.10+ and run on any host that can execute Zig; the manager is a Windows exe. |
| Python | 3.13 was used for the published rebuild. Install dependencies with `py -3.13 -m pip install -r requirements-build.txt` (pip packages: `capstone`, `pyelftools`, `Pillow`). |
| Zig | **0.14.1**. Point `ZIG` at `zig.exe` or add `zig` to `PATH`. The repository does not ship Zig. |
| Git | To clone the ICCOA dependency (or download its archive and place it at the same path). |
| Car firmware package | Your own legally obtained 2026.2.11 Atom/QtCar headers and link-time libraries (see §2). |

The source was re-cross-compiled for this publication with Zig 0.14.1. Every ELF was checked to be x86-64 with no `ymm`/`zmm` AVX instructions, and the required exports (`LoadPlugin`, `carwith_schedule`) were present. That verifies the build artifact only; it is not a new in-car test.

## 2. Dependency layout

By default the build expects this layout relative to the repository root:

```text
CarWith-to-Tesla/
├─ build_stage4.py
├─ build_manager_exe.py
├─ deps/                              # ignored by Git; YOU provide this
│  ├─ sdk/usr/include/                 # Linux/glibc/X11/ALSA/FFmpeg/libva/cairo/user-space headers
│  ├─ qt4/usr/include/qt4/             # Qt 4.8.7 headers (QtCore, ...)
│  └─ syslibs/usr/lib/                 # link-time libraries extracted for the target
└─ third_party/
   └─ touareg-iccoa/                   # ignored by Git; clone from upstream
      ├─ src/                         # iccoa_*.c / *.h
      └─ third_party/
         ├─ mbedtls/                  # bundled inside touareg-iccoa
         └─ faad2/
```

### 2.1 ICCOA sources

```powershell
git clone https://github.com/luanqibazao0123-bot/touareg-iccoa.git third_party/touareg-iccoa
git -C third_party/touareg-iccoa checkout 5c1d5f93759938e4ccda8a80a41ca8118ae99966
```

The pinned commit is the release tested with this source tree. Upstream is GPL-2.0; read its license before redistributing. The build compiles these ICCOA files plus mbedTLS/FAAD2 from that checkout and links them into the car daemons. Its own source is not copied into this repository.

### 2.2 Car SDK headers and link stubs

Place your own copies in `deps/` or override the paths with environment variables.

The link step expects these library files under `deps/syslibs/usr/lib/` (name-for-name):

```text
libusb-1.0.so.0
libX11.so.6
libva.so.2
libva-x11.so.2
libavcodec.so.60
libavutil.so.58
libasound.so.2
libXrender.so.1
libcairo.so.2
```

The include trees must provide at least what the sources include: Linux/glibc headers, `libusb-1.0`, X11/XRender, ALSA, FFmpeg `libavcodec`/`libavutil` VAAPI headers, `libva`, Cairo, and the Qt 4.8.7 Core headers for the QtCar plugins. The original author's extracted Tesla firmware, Qt libraries, headers and tools are **not** included and must not be added to a public fork unless you have the right to redistribute them.

> If you already have a tree with a different layout, use the path overrides below instead of copying large directories.

| Environment variable | Default |
| --- | --- |
| `ZIG` | `zig` on `PATH`, then `tools/zig-x86_64-windows-0.14.1/zig.exe` |
| `CARWITH_DEPS` | `./deps` |
| `CARWITH_SDK_INCLUDE` | `%CARWITH_DEPS%\sdk\usr\include` |
| `CARWITH_QT4_INCLUDE` | `%CARWITH_DEPS%\qt4\usr\include\qt4` |
| `CARWITH_SYSLIB_DIR` | `%CARWITH_DEPS%\syslibs\usr\lib` |
| `CARWITH_ICCOA_DIR` | `./third_party/touareg-iccoa` |

## 3. Build

From the repository root in PowerShell:

```powershell
py -3.13 -m pip install -r requirements-build.txt

git clone https://github.com/luanqibazao0123-bot/touareg-iccoa.git third_party/touareg-iccoa
git -C third_party/touareg-iccoa checkout 5c1d5f93759938e4ccda8a80a41ca8118ae99966

# Required: point ZIG at Zig 0.14.1 on this machine (or have zig on PATH).
$env:ZIG = "C:\path\to\zig.exe"

# Either put your car headers/libraries under .\deps (default), or point at them:
# $env:CARWITH_SDK_INCLUDE = "C:\sdk\usr\include"
# $env:CARWITH_QT4_INCLUDE = "C:\qt4\usr\include\qt4"
# $env:CARWITH_SYSLIB_DIR   = "C:\car_syslibs\usr\lib"
# $env:CARWITH_ICCOA_DIR    = "C:\path\to\touareg-iccoa"

py -3.13 .\build_stage4.py
py -3.13 .\build_manager_exe.py
```

What the first script does:

1. validates that Zig and the dependency directories described above exist;
2. generates `build/carwith_hero_argb.h` from `assets/tesla-carwith-icon-160.png`;
3. cross-compiles with `-target x86_64-linux-gnu.2.38 -march=goldmont -mno-avx -mno-avx2 -O2`:
   - diagnostic probes (`build/bin/carwith-aoa-probe`, `vaapi-smoke`, `alsa-smoke`);
   - package binaries: `carwith-link`, `carwith-view`, `carwith-rootd`, `carwith-ctl`, `ptrace_call`;
   - plugins: `libCarWithView.so`, `libCarWithSettings.so`, `carwith_sched4.so`;
4. runs an ELF check for x86-64, no YMM/ZMM instructions, and required exports;
5. copies icons/descriptors, normalizes scripts to LF, and writes `build/carwith-stage4-0.1.0.tar.gz`.

The second script embeds that tarball and LF-normalized `boot_persist.sh`, `uninstall.sh`, `uninstall_persist.sh` into the Windows GUI and writes `dist/TeslaCarWith-Manager.exe` plus `.sha256`.

## 4. Output map

```text
build/
├─ bin/                             probes (not installed)
├─ obj/                             object files
├─ carwith-0.1.0/                   staged package
│  ├─ bin/{carwith-link,carwith-view,carwith-rootd,carwith-ctl,ptrace_call}
│  ├─ plugin/{libCarWithView.so,libCarWithSettings.so,carwith_sched4.so,app.conf,...}
│  └─ scripts/{deploy.sh,uninstall.sh}
└─ carwith-stage4-0.1.0.tar.gz
dist/
├─ TeslaCarWith-Manager.exe
└─ TeslaCarWith-Manager.exe.sha256
```

Neither `build/` nor `dist/` is tracked. Do not upload proprietary dependencies, logs, backups or device-specific config to a public fork.

## 5. Desktop manager only

If you already built the car package elsewhere and only want the Windows GUI:

```powershell
$env:ZIG = "C:\path\to\zig.exe"
py -3.13 .\build_manager_exe.py
```

`build_manager_exe.py` needs only Python, Zig and the generated tarball; it does not need the car SDK headers.

## 6. Troubleshooting

| Symptom | Fix |
| --- | --- |
| `[ERROR] Missing dependency directory` | Put the headers/libraries in `deps/` or set the `CARWITH_*` variables above. |
| `Missing link library` | Check that the exact `.so` names from §2.2 are in `CARWITH_SYSLIB_DIR`. |
| `Missing ICCOA source` / mbedTLS error | The `third_party/touareg-iccoa` checkout is absent, incomplete, or at the wrong commit. |
| Zig not found | Set `ZIG` to the absolute path of `zig.exe` (0.14.1). |
| Python cannot import `capstone`/`elftools`/`PIL` | Run the install command with the same Python interpreter you use for the build (`py -3.13`). |
| Manager build says `Missing ...tar.gz` | Run `build_stage4.py` successfully first. |
| Plugin refuses to load on the car | Expected fail-closed check: Build IDs/ABI do not match the verified 2026.2.11 Atom baseline. Do not patch this check back in; the offsets are not valid for other firmware. |

## 7. Legal / safety notes

- Do not upload your extracted car headers, libraries, firmware dumps, backups, SSH keys, logs or configurations. The `.gitignore` excludes common paths, but it is not a substitute for checking `git status` and staged content.
- This guide does not explain how to obtain root or SSH access. You need your own already-authorized access to install anything on a vehicle.
- Build and test only while parked. A wrong binary or dependency can break infotainment startup; understand the uninstall path before installing.
