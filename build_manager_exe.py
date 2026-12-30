#!/usr/bin/env python3
"""Build the standalone Windows installer/uninstaller GUI.

Reads build/carwith-stage4-0.1.0.tar.gz (produced by build_stage4.py) plus the
LF-normalized scripts in scripts/ and embeds them into one self-contained exe:

  dist/TeslaCarWith-Manager.exe
  dist/TeslaCarWith-Manager.exe.sha256

Requirements: Python 3.10+ and Zig 0.14.1. Set ZIG or add zig to PATH. The
repo does not ship compiled binaries; build them from source yourself.
"""
from __future__ import annotations

import hashlib
import os
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent
BUILD_DIR = ROOT / "build"
RELEASE_DIR = ROOT / "dist"
BUILD_MGR = BUILD_DIR / "manager_win"
MGR_SRC = ROOT / "src" / "manager_win"
TARBALL = BUILD_DIR / "carwith-stage4-0.1.0.tar.gz"
BOOT_SH = ROOT / "scripts" / "boot_persist.sh"
UNINST_SH = ROOT / "scripts" / "uninstall.sh"
UNINST_P_SH = ROOT / "scripts" / "uninstall_persist.sh"


def sha256_file(p: Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def resolve_zig() -> str:
    value = os.environ.get("ZIG")
    if value:
        return str(Path(value).expanduser().resolve())
    found = shutil.which("zig")
    if found:
        return found
    return str(ROOT / "tools" / "zig-x86_64-windows-0.14.1" / "zig.exe")


def normalize_lf(src: Path, dst: Path) -> bytes:
    data = src.read_bytes().replace(b"\r\n", b"\n")
    dst.write_bytes(data)
    return data


def build_exe() -> Path:
    zig = resolve_zig()
    if not os.path.exists(zig):
        raise SystemExit(
            f"[ERROR] Zig compiler not found: {zig}\n"
            "        Install Zig 0.14.1 and set ZIG or add zig to PATH."
        )
    if not TARBALL.exists():
        raise SystemExit(
            f"[ERROR] Missing {TARBALL}\n"
            "        Run build_stage4.py first (after providing the dependencies it needs)."
        )
    for p in (BOOT_SH, UNINST_SH, UNINST_P_SH, MGR_SRC / "carwith_manager.c"):
        if not p.exists():
            raise SystemExit(f"[ERROR] Missing source file: {p}")

    BUILD_MGR.mkdir(parents=True, exist_ok=True)
    RELEASE_DIR.mkdir(parents=True, exist_ok=True)

    tar_sha = sha256_file(TARBALL)
    tar_len = TARBALL.stat().st_size
    # The car-side scripts run under /bin/sh. Normalize CRLF to LF before embedding,
    # even on a Windows checkout that was not covered by .gitattributes.
    boot_bytes = normalize_lf(BOOT_SH, BUILD_MGR / "boot_persist.sh")
    uninst_bytes = normalize_lf(UNINST_SH, BUILD_MGR / "uninstall.sh")
    uninst_p_bytes = normalize_lf(UNINST_P_SH, BUILD_MGR / "uninstall_persist.sh")

    hdr = BUILD_MGR / "embedded_payload.h"
    hdr.write_text(
        "#pragma once\n"
        "#include <stddef.h>\n"
        "extern const unsigned char g_carwith_tarball[];\n"
        f"static const size_t g_carwith_tarball_len = {tar_len}u;\n"
        f'static const char *const g_carwith_tarball_sha256 = "{tar_sha}";\n'
        "extern const unsigned char g_boot_persist_sh[];\n"
        f"static const size_t g_boot_persist_sh_len = {len(boot_bytes)}u;\n"
        "extern const unsigned char g_uninstall_sh[];\n"
        f"static const size_t g_uninstall_sh_len = {len(uninst_bytes)}u;\n"
        "extern const unsigned char g_uninstall_persist_sh[];\n"
        f"static const size_t g_uninstall_persist_sh_len = {len(uninst_p_bytes)}u;\n",
        encoding="utf-8",
    )

    def asm_path(p: Path) -> str:
        return str(p.resolve()).replace("\\", "/")

    asm = BUILD_MGR / "embedded_payload.S"
    asm.write_text(
        f"# CarWith embedded payload sha256: {tar_sha}\n"
        ".section .rdata,\"dr\"\n"
        ".balign 16\n"
        ".globl g_carwith_tarball\n"
        "g_carwith_tarball:\n"
        f'    .incbin "{asm_path(TARBALL)}"\n'
        ".balign 16\n"
        ".globl g_boot_persist_sh\n"
        "g_boot_persist_sh:\n"
        f'    .incbin "{asm_path(BUILD_MGR / "boot_persist.sh")}"\n'
        ".balign 16\n"
        ".globl g_uninstall_sh\n"
        "g_uninstall_sh:\n"
        f'    .incbin "{asm_path(BUILD_MGR / "uninstall.sh")}"\n'
        ".balign 16\n"
        ".globl g_uninstall_persist_sh\n"
        "g_uninstall_persist_sh:\n"
        f'    .incbin "{asm_path(BUILD_MGR / "uninstall_persist.sh")}"\n',
        encoding="utf-8",
    )

    out_exe = RELEASE_DIR / "TeslaCarWith-Manager.exe"
    cmd = [
        zig, "cc",
        "-target", "x86_64-windows-gnu",
        "-Os",
        "-municode",
        "-Wl,--subsystem,windows",
        f"-I{BUILD_MGR}",
        str(MGR_SRC / "carwith_manager.c"),
        str(asm),
        "-lcomctl32", "-lcomdlg32", "-lgdi32", "-luser32", "-lshell32",
        "-o", str(out_exe),
    ]
    print("RUN:", " ".join(cmd))
    subprocess.run(cmd, check=True)
    exe_sha = sha256_file(out_exe)
    (RELEASE_DIR / "TeslaCarWith-Manager.exe.sha256").write_text(
        f"{exe_sha}  {out_exe.name}\n", encoding="ascii", newline="\n"
    )
    print(f"BUILT EXE: {out_exe} ({out_exe.stat().st_size} bytes, sha256={exe_sha})")
    print(f"EMBEDDED TARBALL SHA256: {tar_sha}")
    return out_exe


if __name__ == "__main__":
    build_exe()
