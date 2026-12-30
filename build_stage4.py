#!/usr/bin/env python3
"""Build the car-side CarWith package for the 2021 Model 3 Intel Atom (MCU2).

Toolchain: Zig 0.14.1, target x86_64-linux-gnu.2.38, -march=goldmont,
-mno-avx -mno-avx2. Every generated ELF is checked for AVX/AVX2 instructions.

The original car firmware headers, Qt 4.8.7 headers, import libraries and the
ICCOA protocol sources are NOT redistributed in this repository. Point the
variables below at your own copies:

  CARWITH_DEPS         Dependency root (default: ./deps)
    sdk/usr/include    Linux/glibc/X11/ALSA/FFmpeg/libva/user-space headers
    qt4/usr/include/qt4  Qt 4.8.7 headers used by the QtCar plugin
    syslibs/usr/lib    Link-time libraries from the target firmware
  CARWITH_ICCOA_DIR    touareg-iccoa checkout (default: ./third_party/touareg-iccoa)
  ZIG                  Path to zig.exe (default: zig in PATH, then ./tools/zig)

For a dependency tree that is already laid out differently, set any of
CARWITH_SDK_INCLUDE, CARWITH_QT4_INCLUDE and CARWITH_SYSLIB_DIR explicitly.

Outputs (all under ./build, ignored by Git):
  bin/                          standalone diagnostic probes
  carwith-0.1.0/                staged car package (bin, plugin, scripts)
  carwith-stage4-0.1.0.tar.gz   package consumed by build_manager_exe.py
"""
from __future__ import annotations

import glob
import io
import os
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

from capstone import CS_ARCH_X86, CS_MODE_64, Cs
from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parent
BUILD_DIR = ROOT / "build"
BIN_OUT = BUILD_DIR / "bin"
OBJ_DIR = BUILD_DIR / "obj"
STAGE_PKG = BUILD_DIR / "carwith-0.1.0"
TARBALL = BUILD_DIR / "carwith-stage4-0.1.0.tar.gz"

TARGET_FLAGS = [
    "-target", "x86_64-linux-gnu.2.38",
    "-march=goldmont", "-mno-avx", "-mno-avx2", "-O2",
]

MBED_SRCS = [
    "aes.c", "asn1parse.c", "asn1write.c", "bignum.c", "bignum_core.c",
    "cipher.c", "cipher_wrap.c", "constant_time.c", "ctr_drbg.c",
    "ecdh.c", "ecdsa.c", "ecp.c", "ecp_curves.c", "entropy.c",
    "gcm.c", "hkdf.c", "md.c", "platform.c", "platform_util.c", "sha256.c",
]

ICCOA_CORE_SRCS = [
    "iccoa_aeabi.c", "iccoa_crc_pb.c", "iccoa_crypto.c", "iccoa_mpegts.c",
    "iccoa_usb_aoa.c", "iccoa_chan_bus.c", "iccoa_session.c",
]

# Link-time libraries expected in CARWITH_DEPS/syslibs/usr/lib.
SYS_LIBS = [
    "libusb-1.0.so.0", "libX11.so.6", "libva.so.2", "libva-x11.so.2",
    "libavcodec.so.60", "libavutil.so.58", "libasound.so.2",
    "libXrender.so.1", "libcairo.so.2",
]


def env_path(name: str, default: Path) -> Path:
    value = os.environ.get(name)
    return Path(value).expanduser().resolve() if value else default.resolve()


def resolve_zig() -> str:
    value = os.environ.get("ZIG")
    if value:
        return str(Path(value).expanduser().resolve())
    found = shutil.which("zig")
    if found:
        return found
    return str(ROOT / "tools" / "zig-x86_64-windows-0.14.1" / "zig.exe")


def require_path(path, description: str, hint: str) -> None:
    if not os.path.exists(path):
        raise SystemExit(
            f"[ERROR] Missing {description}: {path}\n"
            f"        {hint}\n"
            "        See docs/BUILD.md for the dependency layout."
        )


def run(cmd):
    print("RUN:", " ".join(cmd))
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.stdout:
        print(r.stdout.strip())
    if r.stderr:
        print(r.stderr.strip())
    if r.returncode != 0:
        raise RuntimeError(f"Command failed ({r.returncode}): {cmd[0]}")


def check_no_avx(bin_path, require_syms=None):
    with open(bin_path, "rb") as f:
        elf = ELFFile(f)
        assert elf.header["e_machine"] == "EM_X86_64", f"Bad e_machine in {bin_path}"
        text = elf.get_section_by_name(".text")
        md = Cs(CS_ARCH_X86, CS_MODE_64)
        bad = []
        for insn in md.disasm(text.data(), text["sh_addr"]):
            if "ymm" in insn.op_str or "zmm" in insn.op_str:
                bad.append((hex(insn.address), insn.mnemonic, insn.op_str))
        assert not bad, f"AVX/AVX2 detected in {bin_path}: {bad[:5]}"
        if require_syms:
            dynsym = elf.get_section_by_name(".dynsym")
            found = {s.name for s in dynsym.iter_symbols() if s["st_shndx"] != "SHN_UNDEF"}
            for rs in require_syms:
                assert rs in found, f"Missing required symbol {rs} in {bin_path}"
        print(f"OK [ELF x86_64, 0 YMM/ZMM, text={len(text.data())}B]: {os.path.basename(bin_path)}")


def compile_obj(compiler_args, src, obj_name, includes, defs=None, extra_flags=None):
    obj = os.path.join(OBJ_DIR, obj_name)
    src_mtime = os.path.getmtime(src)
    hdr_mtime = 0
    for hdir in (os.path.join(ROOT, "src", "common"),
                 os.path.join(ROOT, "src", "stage4"),
                 os.path.join(ROOT, "src", "plugin"),
                 ICCOA_SRC):
        for hf in glob.glob(os.path.join(hdir, "*.h")):
            hdr_mtime = max(hdr_mtime, os.path.getmtime(hf))
    if os.path.exists(obj) and os.path.getmtime(obj) >= max(src_mtime, hdr_mtime):
        return obj
    cmd = [ZIG, *compiler_args, *TARGET_FLAGS, *(extra_flags or []), "-c"]
    for d in (defs or []):
        cmd.append(d)
    for inc in includes:
        cmd.extend(["-I", inc])
    cmd.extend([src, "-o", obj])
    run(cmd)
    return obj


def compile_c(src, obj_name, includes, defs=None, extra_flags=None):
    return compile_obj(["cc"], src, obj_name, includes, defs,
                       ["-std=gnu11", "-D_GNU_SOURCE", *(extra_flags or [])])


def compile_cpp(src, obj_name, includes, defs=None, extra_flags=None):
    return compile_obj(["c++"], src, obj_name, includes, defs,
                       ["-std=gnu++11", "-fPIC", "-fno-exceptions", "-fno-rtti", *(extra_flags or [])])


def check_dependencies() -> None:
    hint_deps = ("Extract/provide your own legally obtained car firmware headers and "
                 "library stubs; they are deliberately not shipped in this repo.")
    hint_iccoa = ("Clone the ICCOA dependency into ./third_party/touareg-iccoa "
                  "or set CARWITH_ICCOA_DIR (see docs/BUILD.md).")
    require_path(ZIG, "Zig compiler", "Install Zig 0.14.1 and set ZIG or add zig to PATH.")
    for p in (INC_SDK, INC_QT4, LIBS):
        require_path(p, "dependency directory", hint_deps)
    for p in (ICCOA_SRC, os.path.join(MBED_DIR, "library"), os.path.join(FAAD_DIR, "libfaad")):
        require_path(p, "ICCOA dependency directory", hint_iccoa)
    for lib in SYS_LIBS:
        require_path(os.path.join(LIBS, lib), "link library", hint_deps)
    for name in ICCOA_CORE_SRCS:
        require_path(os.path.join(ICCOA_SRC, name), "ICCOA source", hint_iccoa)
    for name in MBED_SRCS:
        require_path(os.path.join(MBED_DIR, "library", name), "mbedTLS source", hint_iccoa)


def main():
    check_dependencies()

    for p in (BIN_OUT, OBJ_DIR, STAGE_PKG,
              STAGE_PKG / "bin", STAGE_PKG / "plugin", STAGE_PKG / "scripts",
              STAGE_PKG / "logs", STAGE_PKG / "run", STAGE_PKG / "link_state"):
        os.makedirs(p, exist_ok=True)

    mbed_incs = [os.path.join(ROOT, "src", "stage4"), MBED_DIR, os.path.join(MBED_DIR, "include"), os.path.join(MBED_DIR, "library")]
    mbed_defs = ['-DMBEDTLS_CONFIG_FILE="mbedtls_config_atom.h"']
    faad_incs = [os.path.join(FAAD_DIR, "include"), os.path.join(FAAD_DIR, "libfaad"), INC_SDK]
    faad_defs = [
        "-DAPPLY_DRC", "-DHAVE_INTTYPES_H=1", "-DHAVE_MEMCPY=1", "-DHAVE_STRING_H=1",
        "-DHAVE_STRINGS_H=1", "-DHAVE_SYS_STAT_H=1", "-DHAVE_SYS_TYPES_H=1", '-DPACKAGE_VERSION="2.11.1"',
    ]
    iccoa_incs = [
        ICCOA_SRC, *mbed_incs, os.path.join(FAAD_DIR, "include"),
        str(BUILD_DIR),
        INC_SDK, os.path.join(INC_SDK, "x86_64-linux-gnu"), os.path.join(INC_SDK, "cairo"),
    ]

    # Generate a premultiplied ARGB32 static array from the CarWith hero PNG.
    hero_hdr = os.path.join(BUILD_DIR, "carwith_hero_argb.h")
    hero_png_path = os.path.join(ROOT, "assets", "tesla-carwith-icon-160.png")
    if not os.path.exists(hero_hdr) or os.path.getmtime(hero_hdr) < os.path.getmtime(hero_png_path):
        from PIL import Image
        im = Image.open(hero_png_path).convert("RGBA")
        w, h = im.size
        px = list(im.getdata())
        with open(hero_hdr, "w", encoding="utf-8") as hf:
            hf.write("#ifndef CW_HERO_ARGB_H\n#define CW_HERO_ARGB_H\n#include <stdint.h>\n")
            hf.write(f"#define CW_HERO_W {w}\n#define CW_HERO_H {h}\n")
            hf.write(f"static const uint32_t CW_HERO_ARGB[{w * h}] = {{\n")
            for idx, (r, g, b, a) in enumerate(px):
                rp = (r * a + 127) // 255
                gp = (g * a + 127) // 255
                bp = (b * a + 127) // 255
                val = (a << 24) | (rp << 16) | (gp << 8) | b
                hf.write(f"0x{val:08x}u," + ("\n" if (idx % 12) == 11 else ""))
            hf.write("\n};\n#endif\n")

    plugin_incs = [
        INC_QT4, os.path.join(INC_QT4, "QtCore"),
        INC_SDK, os.path.join(INC_SDK, "x86_64-linux-gnu"),
        os.path.join(ROOT, "src", "common"),
        os.path.join(ROOT, "src", "plugin"),
        os.path.join(ROOT, "src", "stage4"),
    ]

    # 1. Third-party + ICCOA objects.
    mbed_objs = [compile_c(os.path.join(MBED_DIR, "library", fn), f"mbed_{fn}.o", mbed_incs, mbed_defs)
                 for fn in MBED_SRCS]
    mbed_objs.append(compile_c(os.path.join(ROOT, "src", "stage4", "mbedtls_aesni_atom.c"),
                               "mbed_aesni_atom.c.o", mbed_incs, mbed_defs))
    faad_objs = [compile_c(src, f"faad_{os.path.basename(src)}.o", faad_incs, faad_defs)
                 for src in sorted(glob.glob(os.path.join(FAAD_DIR, "libfaad", "*.c")))]
    iccoa_objs = [compile_c(os.path.join(ICCOA_SRC, fn), f"{fn}.o", iccoa_incs, mbed_defs)
                  for fn in ICCOA_CORE_SRCS]

    # 2. Standalone diagnostic probes (not part of the installed package).
    probe_objs = [
        *mbed_objs, *iccoa_objs,
        compile_c(os.path.join(ROOT, "src", "stage4", "linux_aoa_usb.c"), "linux_aoa_usb.c.o", iccoa_incs, mbed_defs),
        compile_c(os.path.join(ROOT, "src", "stage4", "stage4_stubs.c"), "stage4_stubs.c.o", iccoa_incs, mbed_defs),
        compile_c(os.path.join(ROOT, "src", "stage4", "carwith_aoa_probe.c"), "carwith_aoa_probe.c.o", iccoa_incs, mbed_defs),
    ]
    aoa_bin = os.path.join(BIN_OUT, "carwith-aoa-probe")
    run([ZIG, "cc", *TARGET_FLAGS, *probe_objs, os.path.join(LIBS, "libusb-1.0.so.0"),
         "-Wl,--allow-shlib-undefined", "-lpthread", "-lm", "-lrt", "-o", aoa_bin])
    check_no_avx(aoa_bin)

    va_smoke_objs = [
        compile_c(os.path.join(ICCOA_SRC, "iccoa_aeabi.c"), "iccoa_aeabi.c.o", iccoa_incs, mbed_defs),
        compile_c(os.path.join(ROOT, "src", "stage4", "carwith_vaapi.c"), "carwith_vaapi.c.o", iccoa_incs, mbed_defs),
        compile_c(os.path.join(ROOT, "src", "stage4", "vaapi_smoke.c"), "vaapi_smoke.c.o", iccoa_incs, mbed_defs),
    ]
    va_bin = os.path.join(BIN_OUT, "vaapi-smoke")
    run([ZIG, "cc", *TARGET_FLAGS, *va_smoke_objs,
         os.path.join(LIBS, "libX11.so.6"), os.path.join(LIBS, "libva.so.2"),
         os.path.join(LIBS, "libva-x11.so.2"), os.path.join(LIBS, "libavcodec.so.60"),
         os.path.join(LIBS, "libavutil.so.58"), "-Wl,--allow-shlib-undefined",
         "-lpthread", "-lm", "-lrt", "-o", va_bin])
    check_no_avx(va_bin)

    alsa_smoke_objs = [
        compile_c(os.path.join(ICCOA_SRC, "iccoa_aeabi.c"), "iccoa_aeabi.c.o", iccoa_incs, mbed_defs),
        *faad_objs,
        compile_c(os.path.join(ROOT, "src", "stage4", "carwith_alsa.c"), "carwith_alsa.c.o", iccoa_incs, mbed_defs),
        compile_c(os.path.join(ROOT, "src", "stage4", "alsa_smoke.c"), "alsa_smoke.c.o", iccoa_incs, mbed_defs),
    ]
    alsa_bin = os.path.join(BIN_OUT, "alsa-smoke")
    run([ZIG, "cc", *TARGET_FLAGS, *alsa_smoke_objs, os.path.join(LIBS, "libasound.so.2"),
         "-Wl,--allow-shlib-undefined", "-lpthread", "-lm", "-lrt", "-o", alsa_bin])
    check_no_avx(alsa_bin)

    # 3. Production car package (carwith-0.1.0/).
    pkg_bin = os.path.join(STAGE_PKG, "bin")
    pkg_plg = os.path.join(STAGE_PKG, "plugin")
    pkg_scr = os.path.join(STAGE_PKG, "scripts")

    # 3a. carwith-link daemon.
    link_objs = [
        *mbed_objs, *faad_objs, *iccoa_objs,
        compile_c(os.path.join(ROOT, "src", "stage4", "linux_aoa_usb.c"), "linux_aoa_usb.c.o", iccoa_incs, mbed_defs),
        compile_c(os.path.join(ROOT, "src", "stage4", "carwith_vaapi.c"), "carwith_vaapi.c.o", iccoa_incs, mbed_defs),
        compile_c(os.path.join(ROOT, "src", "stage4", "carwith_alsa.c"), "carwith_alsa.c.o", iccoa_incs, mbed_defs),
        compile_c(os.path.join(ROOT, "src", "stage4", "stage4_platform.c"), "stage4_platform.c.o", iccoa_incs, mbed_defs),
        compile_c(os.path.join(ROOT, "src", "stage5", "carwith_bsa_ble.c"), "carwith_bsa_ble.c.o", iccoa_incs, mbed_defs),
        compile_c(os.path.join(ROOT, "src", "stage5", "carwith_wifi_ap.c"), "carwith_wifi_ap.c.o", iccoa_incs, mbed_defs),
        compile_c(os.path.join(ROOT, "src", "stage4", "carwith_link.c"), "carwith_link.c.o", iccoa_incs, mbed_defs),
    ]
    link_bin = os.path.join(pkg_bin, "carwith-link")
    run([ZIG, "cc", *TARGET_FLAGS, *link_objs,
         os.path.join(LIBS, "libusb-1.0.so.0"),
         os.path.join(LIBS, "libX11.so.6"),
         os.path.join(LIBS, "libva.so.2"),
         os.path.join(LIBS, "libva-x11.so.2"),
         os.path.join(LIBS, "libavcodec.so.60"),
         os.path.join(LIBS, "libavutil.so.58"),
         os.path.join(LIBS, "libasound.so.2"),
         "-Wl,--allow-shlib-undefined", "-ldl", "-lpthread", "-lm", "-lrt", "-o", link_bin])
    check_no_avx(link_bin)

    # 3b. carwith-view (XRender video surface + cairo settings/home UI).
    view_obj = compile_c(os.path.join(ROOT, "src", "stage4", "carwith_view4.c"), "carwith_view4.c.o", iccoa_incs)
    view_bin = os.path.join(pkg_bin, "carwith-view")
    run([ZIG, "cc", *TARGET_FLAGS, view_obj,
         os.path.join(LIBS, "libX11.so.6"),
         os.path.join(LIBS, "libXrender.so.1"),
         os.path.join(LIBS, "libcairo.so.2"),
         "-Wl,--allow-shlib-undefined", "-lm", "-o", view_bin])
    check_no_avx(view_bin)

    # 3c. carwith-rootd supervisor, carwith-ctl helper, ptrace_call injector.
    rootd_obj = compile_c(os.path.join(ROOT, "src", "rootd", "carwith_rootd.c"), "carwith_rootd.c.o", iccoa_incs)
    ota_domain_obj = compile_c(os.path.join(ROOT, "src", "rootd", "carwith_ota_domain.c"),
                               "carwith_ota_domain.c.o", iccoa_incs)
    rootd_bin = os.path.join(pkg_bin, "carwith-rootd")
    run([ZIG, "cc", *TARGET_FLAGS, rootd_obj, ota_domain_obj, "-o", rootd_bin])
    check_no_avx(rootd_bin)

    ctl_obj = compile_c(os.path.join(ROOT, "src", "common", "carwith_ctl.c"), "carwith_ctl.c.o", iccoa_incs)
    ctl_bin = os.path.join(pkg_bin, "carwith-ctl")
    run([ZIG, "cc", *TARGET_FLAGS, ctl_obj, os.path.join(LIBS, "libX11.so.6"),
         "-Wl,--allow-shlib-undefined", "-ldl", "-o", ctl_bin])
    check_no_avx(ctl_bin)

    ptrace_obj = compile_c(os.path.join(ROOT, "src", "inject", "ptrace_call.c"), "ptrace_call.c.o", iccoa_incs)
    ptrace_bin = os.path.join(pkg_bin, "ptrace_call")
    run([ZIG, "cc", *TARGET_FLAGS, ptrace_obj, "-o", ptrace_bin])
    check_no_avx(ptrace_bin)

    # 3d. libCarWithView.so (QtCar launcher entry + layout/steering bridge).
    plg_objs = [
        compile_cpp(os.path.join(ROOT, "src", "plugin", fn), f"plg_{fn}.o", plugin_incs)
        for fn in ("carwith_plugin.cpp", "carwith_values.cpp", "carwith_layers.cpp",
                   "carwith_steering.cpp", "carwith_layout.cpp", "carwith_tweaks.cpp")
    ]
    plg_so = os.path.join(pkg_plg, "libCarWithView.so")
    run([ZIG, "c++", *TARGET_FLAGS, "-shared", "-fPIC", "-Wl,-Bsymbolic", *plg_objs,
         os.path.join(LIBS, "libX11.so.6"), "-Wl,--allow-shlib-undefined", "-o", plg_so])
    check_no_avx(plg_so, require_syms=["LoadPlugin"])

    # 3d-2. libCarWithSettings.so (standalone advanced-settings app plugin).
    set_plg_objs = [
        compile_cpp(os.path.join(ROOT, "src", "plugin", "carwith_settings_plugin.cpp"),
                    "plg_carwith_settings.cpp.o", plugin_incs),
        plg_objs[1],
    ]
    set_plg_so = os.path.join(pkg_plg, "libCarWithSettings.so")
    run([ZIG, "c++", *TARGET_FLAGS, "-shared", "-fPIC", "-Wl,-Bsymbolic", *set_plg_objs,
         os.path.join(LIBS, "libX11.so.6"), "-Wl,--allow-shlib-undefined", "-o", set_plg_so])
    check_no_avx(set_plg_so, require_syms=["LoadPlugin"])

    # 3e. carwith_sched4.so (in-process Qt event-loop registration helper).
    sched_obj = compile_cpp(os.path.join(ROOT, "src", "inject", "carwith_sched4.cpp"),
                            "carwith_sched4.cpp.o", plugin_incs, extra_flags=["-fvisibility=hidden"])
    sched_layout_objs = [
        compile_cpp(os.path.join(ROOT, "src", "plugin", fn), f"sched_{fn}.o", plugin_incs,
                    extra_flags=["-fvisibility=hidden"])
        for fn in ("carwith_values.cpp", "carwith_layers.cpp", "carwith_steering.cpp",
                   "carwith_layout.cpp", "carwith_tweaks.cpp")
    ]
    sched_so = os.path.join(pkg_plg, "carwith_sched4.so")
    run([ZIG, "c++", *TARGET_FLAGS, "-shared", "-fPIC", "-Wl,-Bsymbolic", sched_obj, *sched_layout_objs,
         os.path.join(LIBS, "libX11.so.6"), "-Wl,--allow-shlib-undefined", "-o", sched_so])
    check_no_avx(sched_so, require_syms=["carwith_schedule"])

    # 4. Assets + LF-normalized shell scripts + deterministic tarball.
    shutil.copy2(os.path.join(ROOT, "assets", "app.conf"), os.path.join(pkg_plg, "app.conf"))
    shutil.copy2(os.path.join(ROOT, "assets", "tesla-carwith-icon-160.png"), os.path.join(pkg_plg, "carwith_160.png"))
    shutil.copy2(os.path.join(ROOT, "assets", "settings_app.conf"), os.path.join(pkg_plg, "settings_app.conf"))
    shutil.copy2(os.path.join(ROOT, "assets", "carwith_settings_160.png"), os.path.join(pkg_plg, "carwith_settings_160.png"))
    for sname in ("deploy.sh", "uninstall.sh", "sentry_live_cam.sh", "browser_boost.sh"):
        raw = open(os.path.join(ROOT, "scripts", sname), "rb").read().replace(b"\r\n", b"\n")
        open(os.path.join(pkg_scr, sname), "wb").write(raw)

    with tarfile.open(TARBALL, "w:gz") as tf:
        for base_dir, dirs, files in os.walk(STAGE_PKG):
            dirs.sort()
            files.sort()
            rel_dir = os.path.relpath(base_dir, BUILD_DIR).replace("\\", "/")
            ti = tarfile.TarInfo(rel_dir)
            ti.type = tarfile.DIRTYPE
            ti.mode = 0o755
            tf.addfile(ti)
            for fn in files:
                fp = os.path.join(base_dir, fn)
                rel = os.path.relpath(fp, BUILD_DIR).replace("\\", "/")
                info = tarfile.TarInfo(rel)
                data = open(fp, "rb").read()
                info.size = len(data)
                if "/bin/" in rel or rel.endswith(".sh") or rel.endswith(".so"):
                    info.mode = 0o755
                else:
                    info.mode = 0o644
                tf.addfile(info, io.BytesIO(data))
    print(f"PACKAGED: {TARBALL} ({os.path.getsize(TARBALL)} bytes)")


# Resolved dependency paths (initialized after the imports so the constants above
# stay easy to inspect and override from the environment).
DEPS_DIR = env_path("CARWITH_DEPS", ROOT / "deps")
INC_SDK = os.environ.get("CARWITH_SDK_INCLUDE") or str(DEPS_DIR / "sdk" / "usr" / "include")
INC_QT4 = os.environ.get("CARWITH_QT4_INCLUDE") or str(DEPS_DIR / "qt4" / "usr" / "include" / "qt4")
LIBS = os.environ.get("CARWITH_SYSLIB_DIR") or str(DEPS_DIR / "syslibs" / "usr" / "lib")
ICCOA_ROOT = env_path("CARWITH_ICCOA_DIR", ROOT / "third_party" / "touareg-iccoa")
ICCOA_SRC = str(ICCOA_ROOT / "src")
MBED_DIR = str(ICCOA_ROOT / "third_party" / "mbedtls")
FAAD_DIR = str(ICCOA_ROOT / "third_party" / "faad2")
ZIG = resolve_zig()

if __name__ == "__main__":
    main()
