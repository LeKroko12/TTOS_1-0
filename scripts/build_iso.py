#!/usr/bin/env python3
"""
TTOS 1.0 Canonical Build, Initrd & Bootable ISO 9660 Builder (spec rev 6 §2, §3.2, §11).
Works natively on Windows (LLVM/Clang + Rust/Cargo + Python) and Linux/WSL2.

  python scripts/build_iso.py                 build everything (kernel, Rust via Cargo, userspace, ISO)
  python scripts/build_iso.py --run [--stealth]   + interactive QEMU with E1000 and COM2 server
  python scripts/build_iso.py --test [--stealth]  + test ISO, host harness, headless QEMU, checks
"""

from __future__ import annotations

import argparse
import importlib
import io
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tarfile
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
SECTOR_SIZE = 2048
TTFS_IMG_SIZE = 1024 * 1024  # 1 MiB (256 * 4 KiB blocks)
APP_NAME_RE = re.compile(r"^[a-z0-9_]{1,24}$")
INITRD_MAX_ENTRIES = 256      # initrd entry limit (spec §2.4)
QEMU_TEST_TIMEOUT_S = 300.0   # headless test timeout (spec rev 6 §11.2)

# Network / COM2 setup of QEMU (spec rev 6 §11.2)
NIC_MAC = "52:54:00:12:34:56"
RUN_COM2_PORT = 4555          # --run: COM2 TCP server for scripts/ai_bridge.py
RUN_HOSTFWD_PORT = 8000       # --run: host 127.0.0.1:8000 -> guest :8000
TEST_INBOUND_GUEST_PORT = 7777
TEST_AI_MODEL = "ttos-test"
ECHO_GREETING = b"TTOS-ECHO 1\n"
ECHO_IDLE_TIMEOUT_S = 10.0
PROBE_MARKER = "TTOS_NET_PROBE_IN port=7777"

LLVM_DIRS = [Path(r"C:\Program Files\LLVM\bin")]
NASM_DIRS = [Path(r"C:\Program Files\NASM")]
QEMU_DIRS = [Path(r"C:\Program Files\qemu")]


def find_tool(names: list[str], extra_dirs: list[Path] | None = None) -> str | None:
    for name in names:
        found = shutil.which(name)
        if found:
            return found
    if extra_dirs:
        for directory in extra_dirs:
            if not directory.exists():
                continue
            for name in names:
                for candidate in (directory / name, directory / f"{name}.exe"):
                    if candidate.is_file():
                        return str(candidate)
    return None


def run_cmd(cmd: list[str], cwd: Path = ROOT_DIR) -> None:
    print(f"[TTOS] Running: {' '.join(cmd)}")
    subprocess.run(cmd, cwd=str(cwd), check=True)


def nasm_to_gas(nasm_path: Path, gas_path: Path) -> None:
    """Convert NASM x86_64 syntax (spec §2.3 subset) to GAS .intel_syntax noprefix."""
    lines = nasm_path.read_text(encoding="utf-8").splitlines()
    out_lines = [
        ".intel_syntax noprefix",
        ".code64",
        "",
    ]
    current_global = "global"

    for raw in lines:
        code = raw.split(";", 1)[0].strip()
        if not code:
            continue
        low = code.lower()
        if low.startswith("[bits ") or low.startswith("bits "):
            continue
        if low.startswith("section "):
            sec = code.split(None, 1)[1].strip()
            out_lines.append(f".section {sec}")
            continue
        if low.startswith("global "):
            sym = code.split(None, 1)[1].strip()
            out_lines.append(f".global {sym}")
            continue
        if low.startswith("extern "):
            sym = code.split(None, 1)[1].strip()
            out_lines.append(f".extern {sym}")
            continue
        if low.startswith("dq "):
            expr = code.split(None, 1)[1].strip()
            out_lines.append(f"    .quad {expr}")
            continue
        if low.startswith("align "):
            val = code.split(None, 1)[1].strip()
            out_lines.append(f"    .balign {val}")
            continue

        # Rewrite NASM local labels (.loop) to unique GAS local labels (.L_<fn>_<name>)
        if code.endswith(":") and not code.startswith("."):
            current_global = code[:-1].strip()
            out_lines.append(code)
            continue

        if code.startswith(".") and code.endswith(":"):
            local_name = code[1:-1].strip()
            out_lines.append(f".L_{current_global}_{local_name}:")
            continue

        rewritten = code.replace("[rel ", "[rip + ")
        rewritten = re.sub(
            r"(?<![A-Za-z0-9_])\.([A-Za-z_][A-Za-z0-9_]*)",
            lambda m: f".L_{current_global}_{m.group(1)}",
            rewritten,
        )
        out_lines.append(f"    {rewritten}")

    out_lines.append("")
    gas_path.parent.mkdir(parents=True, exist_ok=True)
    gas_path.write_text("\n".join(out_lines), encoding="utf-8")


def _import_script(module_name: str):
    """Import a sibling module from scripts/ (vendor_crates, build_*, ttai_host)."""
    scripts_dir = str(Path(__file__).resolve().parent)
    if scripts_dir not in sys.path:
        sys.path.insert(0, scripts_dir)
    try:
        return importlib.import_module(module_name)
    except ImportError as exc:
        raise RuntimeError(f"scripts/{module_name}.py fehlt oder ist fehlerhaft: {exc}") from exc


def rust_target_dir(build_dir: Path) -> Path:
    """Cargo target directory.

    Default is <build>/rust (spec §2.4). On Windows it lives under
    %LOCALAPPDATA%\\TTOS_1-0\\rust-target instead: ransomware/folder-protection
    features of anti-virus suites (e.g. Trend Micro Folder Shield, Defender
    Controlled Folder Access) protect the Documents folder and deny freshly
    compiled Cargo build scripts (smoltcp build.rs writes OUT_DIR/config.rs)
    write access there ("Zugriff verweigert", os error 5).
    TTOS_RUST_TARGET_DIR overrides both.
    """
    override = os.environ.get("TTOS_RUST_TARGET_DIR", "").strip()
    if override:
        return Path(override)
    if os.name == "nt":
        base = os.environ.get("LOCALAPPDATA", "").strip()
        if base:
            return Path(base) / "TTOS_1-0" / "rust-target"
    return build_dir / "rust"


def build_rust(build_dir: Path) -> Path:
    """Verify the vendored crates offline, build rust_modules with Cargo, copy the staticlib.

    1. vendor_crates.verify_offline (RuntimeError aborts the build with its message)
    2. cargo build --frozen --release --target x86_64-unknown-none --target-dir <target>
       with cwd = rust_modules (so rust_modules/.cargo/config.toml applies);
       <target> see rust_target_dir() (<build>/rust, on Windows outside Documents)
    3. <target>/x86_64-unknown-none/release/libttos_rust.a -> <build>/libttos_rust.a
    """
    rust_dir = ROOT_DIR / "rust_modules"
    vendor_crates = _import_script("vendor_crates")
    crates = vendor_crates.verify_offline(rust_dir, ROOT_DIR / "userspace" / "runtimes" / "runtimes.lock")
    print(f"[TTOS] Vendored Rust crates verified offline: {len(crates)}")

    cargo = find_tool(["cargo"], [Path.home() / ".cargo" / "bin"])
    if not cargo:
        raise RuntimeError(
            "cargo (Rust nightly with target x86_64-unknown-none) is required for TTOS Rust kernel modules."
        )
    target_dir = rust_target_dir(build_dir)
    target_dir.mkdir(parents=True, exist_ok=True)
    print(f"[TTOS] Cargo target dir: {target_dir}")
    run_cmd(
        [
            cargo, "build", "--frozen", "--release",
            "--target", "x86_64-unknown-none",
            "--target-dir", str(target_dir),
        ],
        cwd=rust_dir,
    )
    built = target_dir / "x86_64-unknown-none" / "release" / "libttos_rust.a"
    if not built.is_file():
        raise RuntimeError(f"Cargo hat {built} nicht erzeugt.")
    rust_lib = build_dir / "libttos_rust.a"
    shutil.copy2(built, rust_lib)
    print(f"[TTOS] Rust staticlib: {rust_lib} ({rust_lib.stat().st_size} bytes)")
    return rust_lib


def build_kernel(build_dir: Path) -> Path:
    cxx = find_tool(["clang++"], LLVM_DIRS)
    ld = find_tool(["ld.lld"], LLVM_DIRS)
    if not cxx or not ld:
        raise RuntimeError(
            "clang++ and ld.lld are required. Please install LLVM (Windows) or clang + lld (Linux)."
        )

    cxx_flags = [
        "--target=x86_64-unknown-none-elf",
        "-std=c++20",
        "-O2",
        "-g",
        "-Wall",
        "-Wextra",
        "-ffreestanding",
        "-fno-exceptions",
        "-fno-rtti",
        "-fno-stack-protector",
        "-fno-pic",
        "-fno-pie",
        "-mno-80387",
        "-mno-mmx",
        "-mno-sse",
        "-mno-sse2",
        "-mno-red-zone",
        "-mcmodel=kernel",
        "-fno-threadsafe-statics",
        "-fcheck-new",
        f"-I{ROOT_DIR / 'kernel' / 'include'}",
        f"-I{ROOT_DIR / 'kernel'}",
    ]

    objects: list[Path] = []

    # Assemble x86_64 ASM sources
    nasm = find_tool(["nasm"], NASM_DIRS)
    for asm_src in sorted((ROOT_DIR / "kernel").rglob("*.asm")):
        rel = asm_src.relative_to(ROOT_DIR)
        obj = build_dir / f"{rel}.o"
        obj.parent.mkdir(parents=True, exist_ok=True)
        if nasm:
            run_cmd([nasm, "-f", "elf64", "-g", "-F", "dwarf", str(asm_src), "-o", str(obj)])
        else:
            gas_src = build_dir / f"{rel}.s"
            nasm_to_gas(asm_src, gas_src)
            run_cmd([cxx, "--target=x86_64-unknown-none-elf", "-c", str(gas_src), "-o", str(obj)])
        objects.append(obj)

    # Compile C++ kernel sources
    for cpp_src in sorted((ROOT_DIR / "kernel").rglob("*.cpp")):
        rel = cpp_src.relative_to(ROOT_DIR)
        obj = build_dir / f"{rel}.o"
        obj.parent.mkdir(parents=True, exist_ok=True)
        run_cmd([cxx, *cxx_flags, "-c", str(cpp_src), "-o", str(obj)])
        objects.append(obj)

    # Rust #![no_std] kernel modules via the Cargo workspace (spec rev 6 §2.8)
    rust_lib = build_rust(build_dir)

    # Link ELF64 Higher-Half kernel
    kernel_elf = build_dir / "ttos.elf"
    linker_ld = ROOT_DIR / "kernel" / "linker.ld"
    run_cmd([
        ld,
        "-m", "elf_x86_64",
        "-nostdlib",
        "-static",
        "-z", "max-page-size=0x1000",
        "-T", str(linker_ld),
        *[str(o) for o in objects],
        str(rust_lib),
        "-o", str(kernel_elf),
    ])
    print(f"[TTOS] Linked kernel: {kernel_elf}")
    return kernel_elf


def build_userspace(build_dir: Path) -> list[tuple[str, Path, Path | None]]:
    """Build libttos, libm, TT-UI, all C11 apps, MicroPython and QuickJS (spec rev 5 §2.2, §2.4, §2.6, §2.7)."""
    cc = find_tool(["clang"], LLVM_DIRS)
    ld = find_tool(["ld.lld"], LLVM_DIRS)
    if not cc or not ld:
        raise RuntimeError("clang and ld.lld are required to build userspace programs.")

    user_cflags = [
        "--target=x86_64-unknown-none-elf",
        "-std=c11",
        "-O2",
        "-g",
        "-Wall",
        "-Wextra",
        "-ffreestanding",
        "-fno-stack-protector",
        "-fno-pic",
        "-fno-pie",
        "-mcmodel=small",
        "-ffunction-sections",
        "-fdata-sections",
        f"-I{ROOT_DIR / 'kernel' / 'include'}",
        f"-I{ROOT_DIR / 'userspace' / 'libttos' / 'include'}",
        f"-I{ROOT_DIR / 'userspace' / 'tt_ui' / 'include'}",
    ]

    libttos_src_dir = ROOT_DIR / "userspace" / "libttos" / "src"
    libttos_objs: list[Path] = []

    for src in sorted(libttos_src_dir.iterdir()):
        if not src.is_file():
            continue
        if src.suffix == ".S":
            obj = build_dir / "user_obj" / "libttos" / f"{src.name}.o"
            obj.parent.mkdir(parents=True, exist_ok=True)
            run_cmd([cc, "--target=x86_64-unknown-none-elf", "-c", str(src), "-o", str(obj)])
            libttos_objs.append(obj)
        elif src.suffix == ".c":
            obj = build_dir / "user_obj" / "libttos" / f"{src.name}.o"
            obj.parent.mkdir(parents=True, exist_ok=True)
            run_cmd([cc, *user_cflags, "-c", str(src), "-o", str(obj)])
            libttos_objs.append(obj)

    libm_src_dir = libttos_src_dir / "math"
    libm_objs: list[Path] = []
    if libm_src_dir.is_dir():
        for src in sorted(libm_src_dir.glob("*.c")):
            obj = build_dir / "user_obj" / "libm" / f"{src.name}.o"
            obj.parent.mkdir(parents=True, exist_ok=True)
            run_cmd([cc, *user_cflags, "-c", str(src), "-o", str(obj)])
            libm_objs.append(obj)

    ttui_src_dir = ROOT_DIR / "userspace" / "tt_ui" / "src"
    ttui_objs: list[Path] = []
    if ttui_src_dir.is_dir():
        for src in sorted(ttui_src_dir.glob("*.c")):
            obj = build_dir / "user_obj" / "tt_ui" / f"{src.name}.o"
            obj.parent.mkdir(parents=True, exist_ok=True)
            run_cmd([cc, *user_cflags, "-c", str(src), "-o", str(obj)])
            ttui_objs.append(obj)

    shared_lib_objs = [*ttui_objs, *libm_objs, *libttos_objs]

    user_ld = ROOT_DIR / "userspace" / "libttos" / "user.ld"
    user_out_dir = build_dir / "user"
    user_out_dir.mkdir(parents=True, exist_ok=True)

    def link_user_elf(name: str, prog_objs: list[Path]) -> Path:
        elf_out = user_out_dir / f"{name}.elf"
        run_cmd([
            ld,
            "-m", "elf_x86_64",
            "-nostdlib",
            "-static",
            "-z", "max-page-size=0x1000",
            "--gc-sections",
            "--strip-debug",
            "-T", str(user_ld),
            "-e", "_start",
            *[str(o) for o in prog_objs],
            *[str(o) for o in shared_lib_objs],
            "-o", str(elf_out),
        ])
        print(f"[TTOS] Built user program: {elf_out}")
        return elf_out

    apps_dir = ROOT_DIR / "userspace" / "apps"
    built_apps: list[tuple[str, Path, Path | None]] = []

    if apps_dir.is_dir():
        for app_dir in sorted(apps_dir.iterdir()):
            if not app_dir.is_dir():
                continue
            name = app_dir.name
            if not APP_NAME_RE.match(name):
                continue
            c_sources = sorted(app_dir.glob("*.c"))
            if not c_sources:
                continue

            app_objs: list[Path] = []
            for c_src in c_sources:
                obj = build_dir / "user_obj" / "apps" / name / f"{c_src.name}.o"
                obj.parent.mkdir(parents=True, exist_ok=True)
                run_cmd([cc, *user_cflags, "-c", str(c_src), "-o", str(obj)])
                app_objs.append(obj)

            elf_out = link_user_elf(name, app_objs)
            manifest = app_dir / "app.manifest"
            built_apps.append((name, elf_out, manifest if manifest.is_file() else None))

    # nettest.elf (spec rev 6 §2.4, §11.4) is built by the generic loop above.
    if not any(name == "nettest" for name, _, _ in built_apps):
        print("[TTOS][WARN] userspace/apps/nettest fehlt: /bin/nettest.elf wird nicht gebaut.")

    # Build MicroPython runtime /bin/python.elf (spec §2.6, §7.7)
    scripts_dir = str(Path(__file__).resolve().parent)
    if scripts_dir not in sys.path:
        sys.path.insert(0, scripts_dir)
    import build_micropython  # noqa: PLC0415

    mp_objs = build_micropython.build_objects(build_dir, cc, user_cflags)
    python_elf = link_user_elf("python", mp_objs)
    mp_manifest = ROOT_DIR / "userspace" / "runtimes" / "micropython" / "app.manifest"
    built_apps.append(("python", python_elf, mp_manifest if mp_manifest.is_file() else None))

    # Build QuickJS runtime /bin/qjs.elf (spec §2.7, §7.9). A RuntimeError of
    # build_objects (e.g. missing upstream/) aborts the build with its message.
    try:
        import build_quickjs  # noqa: PLC0415
    except ImportError as exc:
        raise RuntimeError(f"scripts/build_quickjs.py fehlt oder ist fehlerhaft: {exc}") from exc

    qjs_objs = build_quickjs.build_objects(build_dir, cc, list(user_cflags))
    qjs_elf = link_user_elf("qjs", qjs_objs)
    qjs_manifest = ROOT_DIR / "userspace" / "runtimes" / "quickjs" / "app.manifest"
    built_apps.append(("qjs", qjs_elf, qjs_manifest if qjs_manifest.is_file() else None))
    print(f"[TTOS] qjs.elf size: {qjs_elf.stat().st_size} bytes ({qjs_elf.stat().st_size / 1024:.1f} KiB)")

    return built_apps


def build_initrd(build_dir: Path, built_apps: list[tuple[str, Path, Path | None]]) -> Path:
    """Create reproducible sorted POSIX USTAR initrd.tar (spec §2.4).

    userspace/share/** (including share/js/**) is copied to share/**.
    More than INITRD_MAX_ENTRIES entries abort the build.
    """
    initrd_path = build_dir / "initrd.tar"
    initrd_path.parent.mkdir(parents=True, exist_ok=True)

    entries: list[tuple[str, bool, bytes, int]] = []  # (arcname, is_dir, data, mode)
    seen_dirs: set[str] = set()

    def add_dir(rel: str) -> None:
        clean = rel.strip("/")
        if not clean or clean in seen_dirs:
            return
        parts = clean.split("/")
        for i in range(1, len(parts) + 1):
            sub = "/".join(parts[:i])
            if sub not in seen_dirs:
                seen_dirs.add(sub)
                entries.append((f"{sub}/", True, b"", 0o755))

    add_dir("bin")
    for name, elf_path, manifest_path in built_apps:
        entries.append((f"bin/{name}.elf", False, elf_path.read_bytes(), 0o755))
        if manifest_path is not None:
            entries.append((f"bin/{name}.manifest", False, manifest_path.read_bytes(), 0o644))

    share_dir = ROOT_DIR / "userspace" / "share"
    if share_dir.is_dir():
        add_dir("share")
        for item in sorted(share_dir.rglob("*")):
            if item.name.startswith(".") or "__pycache__" in item.parts or item.suffix == ".pyc":
                continue
            rel = item.relative_to(share_dir).as_posix()
            if item.is_dir():
                add_dir(f"share/{rel}")
            elif item.is_file():
                parent_rel = item.parent.relative_to(share_dir).as_posix()
                if parent_rel and parent_rel != ".":
                    add_dir(f"share/{parent_rel}")
                entries.append((f"share/{rel}", False, item.read_bytes(), 0o644))

    entries.sort(key=lambda e: e[0])
    print(f"[TTOS] Initrd entries: {len(entries)} (max {INITRD_MAX_ENTRIES})")
    if len(entries) > INITRD_MAX_ENTRIES:
        raise RuntimeError(
            f"initrd.tar exceeds {INITRD_MAX_ENTRIES} entries ({len(entries)} entries, spec §2.4)"
        )

    with tarfile.open(initrd_path, "w", format=tarfile.USTAR_FORMAT) as tf:
        for arcname, is_dir, data, mode in entries:
            ti = tarfile.TarInfo(name=arcname)
            ti.uid = 0
            ti.gid = 0
            ti.uname = ""
            ti.gname = ""
            ti.mtime = 0
            ti.mode = mode
            if is_dir:
                ti.type = tarfile.DIRTYPE
                ti.size = 0
                tf.addfile(ti)
            else:
                ti.type = tarfile.REGTYPE
                ti.size = len(data)
                tf.addfile(ti, io.BytesIO(data))

    print(f"[TTOS] Built initrd: {initrd_path} ({initrd_path.stat().st_size} bytes, {len(entries)} entries)")
    return initrd_path


def ensure_limine(build_dir: Path) -> tuple[Path, Path]:
    limine_dir = build_dir / "limine"
    default_limine_dir = ROOT_DIR / "build" / "limine"

    if not limine_dir.exists() and default_limine_dir.exists():
        limine_dir = default_limine_dir
    elif not limine_dir.exists():
        git = find_tool(["git"])
        if not git:
            raise RuntimeError("git is required to clone Limine v8.x-binary.")
        run_cmd([
            git, "clone",
            "https://github.com/limine-bootloader/limine.git",
            "--branch=v8.x-binary",
            "--depth=1",
            str(limine_dir),
        ])

    if os.name == "nt":
        limine_cli = limine_dir / "limine.exe"
        if not limine_cli.is_file():
            raise RuntimeError(f"Expected {limine_cli} in Limine v8.x-binary repo.")
        return limine_dir, limine_cli

    limine_cli = limine_dir / "limine"
    if not limine_cli.is_file():
        run_cmd(["make", "-C", str(limine_dir)])
    return limine_dir, limine_cli


def ensure_ttfs_img(img_path: Path, overwrite: bool = False) -> Path:
    img_path.parent.mkdir(parents=True, exist_ok=True)
    if overwrite or not img_path.exists():
        with img_path.open("wb") as f:
            f.write(b"\x00" * TTFS_IMG_SIZE)
        action = "Created fresh" if overwrite else "Initialized"
        print(f"[TTOS] {action} TTFS disk image: {img_path} ({TTFS_IMG_SIZE} bytes)")
    return img_path


# ---------------------------------------------------------------------------
# Pure Python ISO 9660 + Rock Ridge (SP/NM) + El Torito (BIOS & UEFI) Writer
# ---------------------------------------------------------------------------

def both_u16(val: int) -> bytes:
    return struct.pack("<H", val) + struct.pack(">H", val)


def both_u32(val: int) -> bytes:
    return struct.pack("<I", val) + struct.pack(">I", val)


def make_iso_83(name: str, is_dir: bool, used: set[str]) -> bytes:
    clean = re.sub(r"[^A-Z0-9_]", "_", name.upper())
    if is_dir:
        base = (clean[:8] or "DIR")
        cand = base
        idx = 1
        while cand in used:
            suffix = f"_{idx}"
            cand = base[: 8 - len(suffix)] + suffix
            idx += 1
        used.add(cand)
        return cand.encode("ascii")

    if "." in name:
        stem, ext = name.rsplit(".", 1)
    else:
        stem, ext = name, ""
    stem_c = re.sub(r"[^A-Z0-9_]", "_", stem.upper())[:8] or "FILE"
    ext_c = re.sub(r"[^A-Z0-9_]", "_", ext.upper())[:3]
    cand_core = f"{stem_c}.{ext_c}" if ext_c else stem_c
    idx = 1
    while cand_core in used:
        suffix = f"_{idx}"
        s_trim = stem_c[: max(1, 8 - len(suffix))] + suffix
        cand_core = f"{s_trim}.{ext_c}" if ext_c else s_trim
        idx += 1
    used.add(cand_core)
    return f"{cand_core};1".encode("ascii")


@dataclass
class IsoFile:
    name: str
    iso_name: bytes
    data: bytearray
    lba: int = 0


@dataclass
class IsoDir:
    name: str
    iso_name: bytes
    parent: IsoDir | None = None
    subdirs: list[IsoDir] = field(default_factory=list)
    files: list[IsoFile] = field(default_factory=list)
    lba: int = 0
    size: int = 0
    path_idx: int = 1


def build_dir_record(
    lba: int,
    size: int,
    is_dir: bool,
    file_id: bytes,
    sys_use: bytes = b"",
) -> bytes:
    rec_date = bytes([2026 - 1900, 11, 19, 12, 0, 0, 0])
    flags = 0x02 if is_dir else 0x00

    body = bytearray()
    body.append(0)
    body.append(0)
    body.extend(both_u32(lba))
    body.extend(both_u32(size))
    body.extend(rec_date)
    body.append(flags)
    body.append(0)
    body.append(0)
    body.extend(both_u16(1))
    body.append(len(file_id))
    body.extend(file_id)
    if (len(file_id) % 2) == 0:
        body.append(0)
    body.extend(sys_use)
    if (len(body) % 2) == 1:
        body.append(0)

    body[0] = len(body)
    return bytes(body)


def serialize_dir_records(d: IsoDir, is_root: bool) -> bytes:
    parent_lba = d.parent.lba if d.parent else d.lba
    parent_size = d.parent.size if d.parent else d.size

    dot_su = b"SP\x07\x01\xBE\xEF\x00" if is_root else b""
    records: list[bytes] = [
        build_dir_record(d.lba, d.size, True, b"\x00", dot_su),
        build_dir_record(parent_lba, parent_size, True, b"\x01"),
    ]

    children: list[tuple[bytes, bool, IsoDir | IsoFile]] = []
    for sd in d.subdirs:
        children.append((sd.iso_name, True, sd))
    for fl in d.files:
        children.append((fl.iso_name, False, fl))
    children.sort(key=lambda item: item[0])

    for iso_name, is_dir, node in children:
        name_bytes = node.name.encode("utf-8")
        nm_su = b"NM" + bytes([5 + len(name_bytes), 1, 0]) + name_bytes
        if is_dir:
            assert isinstance(node, IsoDir)
            records.append(build_dir_record(node.lba, node.size, True, iso_name, nm_su))
        else:
            assert isinstance(node, IsoFile)
            records.append(build_dir_record(node.lba, len(node.data), False, iso_name, nm_su))

    out = bytearray()
    for rec in records:
        pos_in_sec = len(out) % SECTOR_SIZE
        if pos_in_sec + len(rec) > SECTOR_SIZE:
            out.extend(b"\x00" * (SECTOR_SIZE - pos_in_sec))
        out.extend(rec)

    rem = len(out) % SECTOR_SIZE
    if rem != 0:
        out.extend(b"\x00" * (SECTOR_SIZE - rem))
    return bytes(out)


def build_iso_python(
    iso_path: Path,
    kernel_elf: Path,
    initrd_tar: Path,
    limine_dir: Path,
    limine_conf_bytes: bytes,
) -> None:
    root = IsoDir(name="", iso_name=b"\x00")
    root_used: set[str] = set()

    boot_dir = IsoDir("boot", make_iso_83("boot", True, root_used), parent=root)
    efi_dir = IsoDir("EFI", make_iso_83("EFI", True, root_used), parent=root)
    root.subdirs.extend([boot_dir, efi_dir])

    boot_used: set[str] = set()
    limine_sub = IsoDir("limine", make_iso_83("limine", True, boot_used), parent=boot_dir)
    ttos_elf_file = IsoFile(
        "ttos.elf",
        make_iso_83("ttos.elf", False, boot_used),
        bytearray(kernel_elf.read_bytes()),
    )
    initrd_file = IsoFile(
        "initrd.tar",
        make_iso_83("initrd.tar", False, boot_used),
        bytearray(initrd_tar.read_bytes()),
    )
    boot_dir.subdirs.append(limine_sub)
    boot_dir.files.extend([ttos_elf_file, initrd_file])

    limine_used: set[str] = set()
    bios_cd_file = IsoFile(
        "limine-bios-cd.bin",
        make_iso_83("limine-bios-cd.bin", False, limine_used),
        bytearray((limine_dir / "limine-bios-cd.bin").read_bytes()),
    )
    uefi_cd_file = IsoFile(
        "limine-uefi-cd.bin",
        make_iso_83("limine-uefi-cd.bin", False, limine_used),
        bytearray((limine_dir / "limine-uefi-cd.bin").read_bytes()),
    )
    limine_sub.files.extend([
        IsoFile(
            "limine.conf",
            make_iso_83("limine.conf", False, limine_used),
            bytearray(limine_conf_bytes),
        ),
        IsoFile(
            "limine-bios.sys",
            make_iso_83("limine-bios.sys", False, limine_used),
            bytearray((limine_dir / "limine-bios.sys").read_bytes()),
        ),
        bios_cd_file,
        uefi_cd_file,
    ])

    efi_used: set[str] = set()
    efi_boot_dir = IsoDir("BOOT", make_iso_83("BOOT", True, efi_used), parent=efi_dir)
    efi_dir.subdirs.append(efi_boot_dir)

    efi_boot_used: set[str] = set()
    efi_boot_dir.files.extend([
        IsoFile(
            "BOOTX64.EFI",
            make_iso_83("BOOTX64.EFI", False, efi_boot_used),
            bytearray((limine_dir / "BOOTX64.EFI").read_bytes()),
        ),
        IsoFile(
            "BOOTIA32.EFI",
            make_iso_83("BOOTIA32.EFI", False, efi_boot_used),
            bytearray((limine_dir / "BOOTIA32.EFI").read_bytes()),
        ),
    ])

    all_dirs: list[IsoDir] = []
    queue: list[IsoDir] = [root]
    while queue:
        cur = queue.pop(0)
        cur.path_idx = len(all_dirs) + 1
        all_dirs.append(cur)
        for sd in sorted(cur.subdirs, key=lambda x: x.iso_name):
            queue.append(sd)

    for idx, d in enumerate(all_dirs):
        d.size = len(serialize_dir_records(d, is_root=(idx == 0)))

    def make_path_table(little_endian: bool) -> bytes:
        fmt_u32 = "<I" if little_endian else ">I"
        fmt_u16 = "<H" if little_endian else ">H"
        pt = bytearray()
        for d in all_dirs:
            ident = d.iso_name
            parent_idx = d.parent.path_idx if d.parent else 1
            pt.append(len(ident))
            pt.append(0)
            pt.extend(struct.pack(fmt_u32, d.lba))
            pt.extend(struct.pack(fmt_u16, parent_idx))
            pt.extend(ident)
            if len(ident) % 2 == 1:
                pt.append(0)
        return bytes(pt)

    l_table_lba = 20
    pt_len = len(make_path_table(True))
    pt_sectors = max(1, (pt_len + SECTOR_SIZE - 1) // SECTOR_SIZE)
    m_table_lba = l_table_lba + pt_sectors
    next_lba = m_table_lba + pt_sectors

    for d in all_dirs:
        d.lba = next_lba
        next_lba += max(1, d.size // SECTOR_SIZE)

    all_files: list[IsoFile] = []
    for d in all_dirs:
        for fl in sorted(d.files, key=lambda x: x.iso_name):
            fl.lba = next_lba
            sectors = max(1, (len(fl.data) + SECTOR_SIZE - 1) // SECTOR_SIZE)
            next_lba += sectors
            all_files.append(fl)

    total_sectors = next_lba

    # Patch El Torito Boot Info Table inside limine-bios-cd.bin (offsets 8..63)
    bios_len = len(bios_cd_file.data)
    padded_payload = bytes(bios_cd_file.data[64:])
    if len(padded_payload) % 4 != 0:
        padded_payload += b"\x00" * (4 - (len(padded_payload) % 4))
    checksum = sum(
        struct.unpack_from("<I", padded_payload, i)[0]
        for i in range(0, len(padded_payload), 4)
    ) & 0xFFFFFFFF
    struct.pack_into("<IIII", bios_cd_file.data, 8, 16, bios_cd_file.lba, bios_len, checksum)
    bios_cd_file.data[24:64] = b"\x00" * 40

    # Sector 16: Primary Volume Descriptor
    pvd = bytearray(SECTOR_SIZE)
    pvd[0] = 1
    pvd[1:6] = b"CD001"
    pvd[6] = 1
    pvd[8:40] = b"TTOS".ljust(32, b" ")
    pvd[40:72] = b"TTOS_1_0".ljust(32, b" ")
    pvd[80:88] = both_u32(total_sectors)
    pvd[120:124] = both_u16(1)
    pvd[124:128] = both_u16(1)
    pvd[128:132] = both_u16(SECTOR_SIZE)
    pvd[132:140] = both_u32(pt_len)
    struct.pack_into("<I", pvd, 140, l_table_lba)
    struct.pack_into(">I", pvd, 148, m_table_lba)
    root_rec = build_dir_record(root.lba, root.size, True, b"\x00")
    assert len(root_rec) == 34
    pvd[156:190] = root_rec
    pvd[190:318] = b" ".ljust(128, b" ")
    pvd[318:446] = b" ".ljust(128, b" ")
    pvd[446:574] = b" ".ljust(128, b" ")
    pvd[574:702] = b"TTOS_ISO_BUILDER".ljust(128, b" ")
    pvd[702:813] = b" ".ljust(111, b" ")
    ts = b"2026111912000000\x00"
    pvd[813:881] = ts * 4
    pvd[881] = 1

    # Sector 17: El Torito Boot Record Volume Descriptor
    boot_rec = bytearray(SECTOR_SIZE)
    boot_rec[0] = 0
    boot_rec[1:6] = b"CD001"
    boot_rec[6] = 1
    boot_rec[7:39] = b"EL TORITO SPECIFICATION".ljust(32, b"\x00")
    struct.pack_into("<I", boot_rec, 71, 19)

    # Sector 18: Volume Descriptor Set Terminator
    term = bytearray(SECTOR_SIZE)
    term[0] = 255
    term[1:6] = b"CD001"
    term[6] = 1

    # Sector 19: El Torito Boot Catalog (BIOS + UEFI)
    catalog = bytearray(SECTOR_SIZE)
    val_entry = bytearray(32)
    val_entry[0] = 0x01
    val_entry[1] = 0x00
    val_entry[4:28] = b"TTOS 1.0 Bootable ISO".ljust(24, b" ")
    val_entry[30] = 0x55
    val_entry[31] = 0xAA
    word_sum = sum(struct.unpack_from("<H", val_entry, i)[0] for i in range(0, 32, 2))
    struct.pack_into("<H", val_entry, 28, (-word_sum) & 0xFFFF)
    catalog[0:32] = val_entry

    bios_entry = bytearray(32)
    bios_entry[0] = 0x88
    bios_entry[1] = 0x00
    struct.pack_into("<H", bios_entry, 6, 4)
    struct.pack_into("<I", bios_entry, 8, bios_cd_file.lba)
    catalog[32:64] = bios_entry

    efi_hdr = bytearray(32)
    efi_hdr[0] = 0x91
    efi_hdr[1] = 0xEF
    struct.pack_into("<H", efi_hdr, 2, 1)
    catalog[64:96] = efi_hdr

    efi_entry = bytearray(32)
    efi_entry[0] = 0x88
    efi_entry[1] = 0x00
    efi_sectors_512 = min(0xFFFF, (len(uefi_cd_file.data) + 511) // 512)
    struct.pack_into("<H", efi_entry, 6, efi_sectors_512)
    struct.pack_into("<I", efi_entry, 8, uefi_cd_file.lba)
    catalog[96:128] = efi_entry

    l_table = make_path_table(True).ljust(pt_sectors * SECTOR_SIZE, b"\x00")
    m_table = make_path_table(False).ljust(pt_sectors * SECTOR_SIZE, b"\x00")

    iso_path.parent.mkdir(parents=True, exist_ok=True)
    with iso_path.open("wb") as f:
        f.write(b"\x00" * (16 * SECTOR_SIZE))
        f.write(pvd)
        f.write(boot_rec)
        f.write(term)
        f.write(catalog)
        f.write(l_table)
        f.write(m_table)

        for idx, d in enumerate(all_dirs):
            f.write(serialize_dir_records(d, is_root=(idx == 0)))

        for fl in all_files:
            f.write(fl.data)
            rem = len(fl.data) % SECTOR_SIZE
            if rem != 0:
                f.write(b"\x00" * (SECTOR_SIZE - rem))


def build_iso(
    build_dir: Path,
    iso_path: Path,
    kernel_elf: Path,
    initrd_tar: Path,
    limine_dir: Path,
    limine_cli: Path,
    limine_conf_bytes: bytes,
) -> Path:
    xorriso = find_tool(["xorriso"])
    if xorriso:
        iso_root = build_dir / "iso_root"
        if iso_root.exists():
            shutil.rmtree(iso_root)
        (iso_root / "boot" / "limine").mkdir(parents=True, exist_ok=True)
        (iso_root / "EFI" / "BOOT").mkdir(parents=True, exist_ok=True)

        shutil.copy2(kernel_elf, iso_root / "boot" / "ttos.elf")
        shutil.copy2(initrd_tar, iso_root / "boot" / "initrd.tar")
        (iso_root / "boot" / "limine" / "limine.conf").write_bytes(limine_conf_bytes)
        for fn in ("limine-bios.sys", "limine-bios-cd.bin", "limine-uefi-cd.bin"):
            shutil.copy2(limine_dir / fn, iso_root / "boot" / "limine" / fn)
        shutil.copy2(limine_dir / "BOOTX64.EFI", iso_root / "EFI" / "BOOT" / "BOOTX64.EFI")
        shutil.copy2(limine_dir / "BOOTIA32.EFI", iso_root / "EFI" / "BOOT" / "BOOTIA32.EFI")

        run_cmd([
            xorriso, "-as", "mkisofs", "-R", "-r", "-J",
            "-b", "boot/limine/limine-bios-cd.bin",
            "-no-emul-boot", "-boot-load-size", "4", "-boot-info-table",
            "-hfsplus", "-apm-block-size", "2048",
            "--efi-boot", "boot/limine/limine-uefi-cd.bin",
            "-efi-boot-part", "--efi-boot-image", "--protective-msdos-label",
            str(iso_root), "-o", str(iso_path),
        ])
    else:
        print("[TTOS] Building ISO 9660 + Rock Ridge + El Torito image via Python...")
        build_iso_python(iso_path, kernel_elf, initrd_tar, limine_dir, limine_conf_bytes)

    for attempt in range(5):
        try:
            run_cmd([str(limine_cli), "bios-install", str(iso_path)])
            break
        except subprocess.CalledProcessError:
            if attempt == 4:
                raise
            print("[TTOS] Waiting briefly for file handle release before retrying bios-install...")
            time.sleep(1.0)
    print(f"[TTOS] Created bootable ISO: {iso_path} ({iso_path.stat().st_size} bytes)")
    return iso_path


def make_test_limine_conf(base_conf_text: str, stealth: bool, echo_port: int) -> bytes:
    """Create the test limine.conf (spec rev 6 §3.2, §11.2).

    timeout: 0, default_entry: 1 (normal) | 2 (stealth), and every cmdline gets
    " selftest=1 nettest=<echo_port> aitest=1" appended (tokens already present
    in the base line are replaced, so the result never carries duplicates).
    """
    if not 1 <= echo_port <= 65535:
        raise RuntimeError(f"invalid echo port for the test cmdline: {echo_port}")
    default_entry = 2 if stealth else 1
    extra_tokens = ["selftest=1", f"nettest={echo_port}", "aitest=1"]
    out_lines: list[str] = []
    inserted_default = False

    for line in base_conf_text.splitlines():
        stripped = line.strip()
        if stripped.startswith("timeout:"):
            out_lines.append("timeout: 0")
            out_lines.append(f"default_entry: {default_entry}")
            inserted_default = True
        elif stripped.startswith("default_entry:"):
            continue
        elif stripped.startswith("cmdline:"):
            indent = line[: len(line) - len(line.lstrip())]
            tokens = stripped[len("cmdline:"):].split()
            tokens = [
                t for t in tokens
                if t != "selftest=1" and t != "aitest=1" and not t.startswith("nettest=")
            ]
            out_lines.append(f"{indent}cmdline: {' '.join([*tokens, *extra_tokens])}")
        else:
            out_lines.append(line)

    if not inserted_default:
        out_lines.insert(0, f"default_entry: {default_entry}")
        out_lines.insert(0, "timeout: 0")

    return ("\n".join(out_lines) + "\n").encode("utf-8")


def run_qemu_interactive(iso_path: Path, ttfs_img: Path, stealth: bool) -> int:
    qemu = find_tool(["qemu-system-x86_64"], QEMU_DIRS)
    if not qemu:
        raise RuntimeError("qemu-system-x86_64 not found.")
    if stealth:
        print("[TTOS] Select 'Stealth / RAM-Only Privacy Mode' in the Limine boot menu.")
    # COM1 = serial log on stdio, COM2 = TCP server for the AI host bridge,
    # E1000 with slirp user networking and an inbound forward of port 8000.
    cmd = [
        qemu,
        "-M", "pc",
        "-m", "512M",
        "-cdrom", str(iso_path),
        "-drive", f"file={ttfs_img},format=raw,if=ide,index=0",
        "-serial", "stdio",
        "-serial", f"tcp:127.0.0.1:{RUN_COM2_PORT},server=on,wait=off",
        "-netdev", f"user,id=net0,hostfwd=tcp:127.0.0.1:{RUN_HOSTFWD_PORT}-:{RUN_HOSTFWD_PORT}",
        "-device", f"e1000,netdev=net0,mac={NIC_MAC}",
        "-rtc", "base=localtime",
        "-vga", "std",
    ]
    print("[TTOS] KI-Bridge: python scripts/ai_bridge.py (--echo ohne Ollama)")
    run_cmd(cmd)
    return 0


class HostHarness:
    """Host services of the M6 test (spec rev 6 §11.2), all bound to 127.0.0.1.

    - TCP echo on echo_port: sends "TTOS-ECHO 1\\n" after accept, then mirrors every
      byte, closes after 10 s idle, connections in parallel, counts connections.
    - UDP echo on the same echo_port: returns every datagram unchanged, counts.
    - AI bridge mock on ai_port: accepts the COM2 connection of QEMU and serves it
      with ttai_host.BridgeSession in echo mode, model "ttos-test"; counts Q requests.
    - Inbound probe: after the guest logs TTOS_NET_PROBE_IN port=7777, up to 3 TCP
      connects (1 s apart, 1 s timeout) to 127.0.0.1:<in_port>, which QEMU forwards
      to guest port 7777. Failures are expected (the firewall must block).
    """

    PORT_ATTEMPTS = 10

    def __init__(self) -> None:
        self.ttai_host = _import_script("ttai_host")
        self.stop_event = threading.Event()
        self.lock = threading.Lock()
        self.echo_port = 0
        self.ai_port = 0
        self.in_port = 0
        self.tcp_connections = 0
        self.udp_datagrams = 0
        self.probe_done = False
        self.probe_attempts = 0
        self.sessions: list = []
        self.threads: list[threading.Thread] = []
        self.conn_sockets: list[socket.socket] = []
        self._tcp_srv: socket.socket | None = None
        self._udp_srv: socket.socket | None = None
        self._ai_srv: socket.socket | None = None
        self._probe_thread: threading.Thread | None = None

    # ---- setup ---------------------------------------------------------------------

    def choose_ports(self) -> None:
        """echo_port: TCP and UDP bound with the same number (max. 10 attempts);
        ai_port: listening socket of the AI mock (kept open so QEMU can connect);
        in_port: free port (bind to 0, close) for the hostfwd rule."""
        for _ in range(self.PORT_ATTEMPTS):
            tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            try:
                tcp.bind(("127.0.0.1", 0))
                port = tcp.getsockname()[1]
                udp.bind(("127.0.0.1", port))
            except OSError:
                tcp.close()
                udp.close()
                continue
            self._tcp_srv, self._udp_srv, self.echo_port = tcp, udp, port
            break
        else:
            raise RuntimeError("no free TCP+UDP echo port on 127.0.0.1 after 10 attempts")

        ai = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        ai.bind(("127.0.0.1", 0))
        self._ai_srv = ai
        self.ai_port = ai.getsockname()[1]

        for _ in range(self.PORT_ATTEMPTS):
            probe = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            try:
                probe.bind(("127.0.0.1", 0))
                port = probe.getsockname()[1]
            finally:
                probe.close()
            if port not in (self.echo_port, self.ai_port):
                self.in_port = port
                break
        else:
            raise RuntimeError("no free inbound forward port on 127.0.0.1")

    def start(self) -> None:
        """Start all services; they are ready when this returns."""
        if self._tcp_srv is None or self._udp_srv is None or self._ai_srv is None:
            raise RuntimeError("host harness: choose_ports() must run before start()")
        self._tcp_srv.listen(8)
        self._tcp_srv.settimeout(0.5)
        self._udp_srv.settimeout(0.5)
        self._ai_srv.listen(2)
        self._ai_srv.settimeout(0.5)
        for target, name in (
            (self._tcp_accept_loop, "echo-tcp"),
            (self._udp_loop, "echo-udp"),
            (self._ai_accept_loop, "ai-mock"),
        ):
            self._spawn(target, name)
        print(f"[TTOS] Host harness: echo_port={self.echo_port} (tcp+udp) ai_port={self.ai_port} "
              f"in_port={self.in_port} -> guest :{TEST_INBOUND_GUEST_PORT}")

    # ---- services --------------------------------------------------------------------

    def _spawn(self, target, name: str, *args) -> threading.Thread:
        t = threading.Thread(target=target, args=args, name=name, daemon=True)
        with self.lock:
            self.threads.append(t)
        t.start()
        return t

    def _tcp_accept_loop(self) -> None:
        srv = self._tcp_srv
        while not self.stop_event.is_set():
            try:
                conn, _ = srv.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            with self.lock:
                self.tcp_connections += 1
                self.conn_sockets.append(conn)
            self._spawn(self._tcp_echo_conn, "echo-tcp-conn", conn)

    def _tcp_echo_conn(self, conn: socket.socket) -> None:
        try:
            conn.settimeout(ECHO_IDLE_TIMEOUT_S)
            conn.sendall(ECHO_GREETING)
            while not self.stop_event.is_set():
                try:
                    data = conn.recv(4096)
                except socket.timeout:
                    return          # 10 s idle
                if not data:
                    return
                conn.sendall(data)
        except OSError:
            return
        finally:
            try:
                conn.close()
            except OSError:
                pass

    def _udp_loop(self) -> None:
        srv = self._udp_srv
        while not self.stop_event.is_set():
            try:
                data, addr = srv.recvfrom(65535)
            except socket.timeout:
                continue
            except ConnectionResetError:
                continue            # Windows: ICMP port unreachable of an earlier send
            except OSError:
                return
            with self.lock:
                self.udp_datagrams += 1
            try:
                srv.sendto(data, addr)
            except OSError:
                pass

    def _ai_accept_loop(self) -> None:
        srv = self._ai_srv
        while not self.stop_event.is_set():
            try:
                conn, _ = srv.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            session = self.ttai_host.BridgeSession(conn, self.ttai_host.echo_answer, TEST_AI_MODEL)
            with self.lock:
                self.sessions.append(session)
                self.conn_sockets.append(conn)
            self._spawn(session.serve_forever, "ai-mock-session")

    @property
    def ai_questions(self) -> int:
        with self.lock:
            return sum(s.questions for s in self.sessions)

    # ---- inbound probe -------------------------------------------------------------------

    def trigger_probe(self) -> None:
        """Start the inbound probe thread once."""
        if self._probe_thread is None:
            self._probe_thread = self._spawn(self._probe, "inbound-probe")

    def _probe(self) -> None:
        for attempt in range(3):
            if self.stop_event.is_set():
                return
            if attempt > 0:
                time.sleep(1.0)
            try:
                with socket.create_connection(("127.0.0.1", self.in_port), timeout=1.0) as s:
                    s.sendall(b"probe\n")
            except OSError:
                pass                # expected: the guest firewall drops the SYN
            with self.lock:
                self.probe_attempts += 1
                self.probe_done = True

    def wait_probe(self, timeout: float) -> None:
        if self._probe_thread is not None:
            self._probe_thread.join(timeout)

    # ---- teardown ---------------------------------------------------------------------------

    def close(self) -> None:
        """Close every service and connection (also after errors)."""
        self.stop_event.set()
        with self.lock:
            sessions = list(self.sessions)
            conns = list(self.conn_sockets)
            threads = list(self.threads)
        for s in sessions:
            s.stop()
        for sock in (self._tcp_srv, self._udp_srv, self._ai_srv, *conns):
            if sock is None:
                continue
            try:
                sock.close()
            except OSError:
                pass
        for t in threads:
            if t is not threading.current_thread():
                t.join(2.0)


def run_qemu_test(
    build_dir: Path,
    kernel_elf: Path,
    initrd_tar: Path,
    limine_dir: Path,
    limine_cli: Path,
    stealth: bool,
) -> int:
    qemu = find_tool(["qemu-system-x86_64"], QEMU_DIRS)
    if not qemu:
        raise RuntimeError("qemu-system-x86_64 not found.")

    harness = HostHarness()
    log_text = ""
    timed_out = True
    try:
        # 1./2. Ports and host services (ready before QEMU starts)
        harness.choose_ports()
        harness.start()

        # 3. Test limine.conf with the extra cmdline tokens
        base_conf = (ROOT_DIR / "boot" / "limine.conf").read_text(encoding="utf-8")
        test_conf = make_test_limine_conf(base_conf, stealth=stealth, echo_port=harness.echo_port)
        test_iso = build_dir / "ttos-test.iso"
        build_iso(build_dir, test_iso, kernel_elf, initrd_tar, limine_dir, limine_cli, test_conf)

        test_img = ensure_ttfs_img(build_dir / "ttfs-test.img", overwrite=True)
        serial_log = build_dir / "serial-test.log"
        if serial_log.exists():
            serial_log.unlink()

        # 4. QEMU: COM1 -> log file, COM2 -> AI mock, E1000 + slirp with inbound forward
        cmd = [
            qemu,
            "-M", "pc",
            "-m", "512M",
            "-cdrom", str(test_iso),
            "-drive", f"file={test_img},format=raw,if=ide,index=0",
            "-serial", f"file:{serial_log}",
            "-serial", f"tcp:127.0.0.1:{harness.ai_port}",
            "-netdev", f"user,id=net0,hostfwd=tcp:127.0.0.1:{harness.in_port}-:{TEST_INBOUND_GUEST_PORT}",
            "-device", f"e1000,netdev=net0,mac={NIC_MAC}",
            "-rtc", "base=localtime",
            "-vga", "std",
            "-display", "none",
            "-no-reboot",
        ]
        print(f"[TTOS] Running headless QEMU test ({'stealth' if stealth else 'normal'}):")
        print(f"[TTOS]   {' '.join(cmd)}")

        proc = subprocess.Popen(cmd, cwd=str(ROOT_DIR))
        deadline = time.monotonic() + QEMU_TEST_TIMEOUT_S
        stop_markers = ("TTOS_USER_OK", "TTOS_USER_FAIL", "TTOS_PANIC")

        try:
            # 5./6. Log loop every 250 ms: inbound probe trigger, stop markers, timeout
            while time.monotonic() < deadline:
                if serial_log.exists():
                    log_text = serial_log.read_text(encoding="utf-8", errors="replace")
                    if PROBE_MARKER in log_text:
                        harness.trigger_probe()
                    if any(m in log_text for m in stop_markers):
                        time.sleep(0.3)
                        log_text = serial_log.read_text(encoding="utf-8", errors="replace")
                        timed_out = False
                        break
                if proc.poll() is not None:
                    if serial_log.exists():
                        log_text = serial_log.read_text(encoding="utf-8", errors="replace")
                    timed_out = False
                    break
                time.sleep(0.25)
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()

        harness.wait_probe(5.0)
        tcp_n = harness.tcp_connections
        udp_n = harness.udp_datagrams
        ai_n = harness.ai_questions
        probe_ok = harness.probe_done
    finally:
        # 8. Close every host service, also on errors
        harness.close()

    print("[TTOS] --- Serial Log ---")
    print(log_text.rstrip())
    print("[TTOS] --- End Serial Log ---")
    if timed_out:
        print(f"[TTOS][WARN] QEMU test timed out after {QEMU_TEST_TIMEOUT_S:.0f} s.")

    # 7. Marker check (spec rev 6 §11.3)
    forbidden = [
        "TTOS_PANIC",
        "CPU EXCEPTION",
        "TTOS_USER_FAIL",
        "TTOS_TTFS_CORRUPT",
        "PY_SELFTEST FAIL",
        "JS_SELFTEST FAIL",
        "TS_SELFTEST FAIL",
        "strip-check: Abweichung",
        "TTOS_CRYPTO_FAIL",
        "TTOS_NET_NONE",
        "TTOS_COM2_NONE",
        "PY_NET_FAIL",
        "JS_NET_FAIL",
        "[nettest] FAIL",
    ]
    for bad in forbidden:
        if bad in log_text:
            print(f"[TTOS][FAIL] Forbidden marker found in serial log: {bad}")
            return 1
    if re.search(r"mathtest[^\r\n]*FAIL", log_text):
        print("[TTOS][FAIL] Forbidden mathtest FAIL found in serial log")
        return 1

    required = ["TTOS_INITRD_OK files="]
    if stealth:
        required.append("TTOS_TTFS_OK mode=stealth disk=0 unlocked=1")
    else:
        required.append("TTOS_TTFS_FORMAT reason=empty")
        required.append("TTOS_TTFS_OK mode=normal disk=1 unlocked=0")
    required += [
        "TTOS_SANDBOX_OK",
        "TTOS_CRYPTO_OK sha256=ok blake3=ok chacha20=ok",
        f"TTOS_NET_OK nic=e1000 mac={NIC_MAC}",
        "TTOS_COM2_OK",
        "TTOS_FPU_OK mode=fxsave",
        "TTOS_SCHED_OK",
        "TTOS_WM_OK",
        "TTOS_BOOT_OK",
        "TTOS_PROC_SPAWN pid=1 name=selftest",
        "TTOS_USER_OK",
    ]

    cursor = 0
    for marker in required:
        idx = log_text.find(marker, cursor)
        if idx < 0:
            if marker in log_text:
                print(f"[TTOS][FAIL] Marker appeared out of order: {marker}")
            else:
                print(f"[TTOS][FAIL] Missing required marker: {marker}")
            return 1
        cursor = idx + len(marker)

    user_ok_pos = log_text.find("TTOS_USER_OK")
    before_ok = log_text[:user_ok_pos] if user_ok_pos >= 0 else ""
    mandatory_lines = [
        # M5b / M5c (unchanged)
        "[selftest] 16 fpu_basic ok",
        "[selftest] 17 fpu_isolation ok",
        "[selftest] 19 tt_ui ok",
        "[selftest] 20 libm ok",
        "[selftest] 21 python ok",
        "PY_SELFTEST OK",
        "[py] 14 json ok",
        "[py] 15 re ok",
        "[selftest] 22 stdio_file ok",
        "[selftest] 23 js ok",
        "[selftest] 24 ts ok",
        "[selftest] 25 ts_strip ok",
        "JS_SELFTEST OK",
        "TS_SELFTEST OK",
        # M6
        "TTOS_NET_DHCP ip=10.0.2.15/24 gw=10.0.2.2",
        f"TTOS_AI_BRIDGE state=connected model={TEST_AI_MODEL}",
        f"TTOS_FW_BLOCK dir=in proto=tcp dport={TEST_INBOUND_GUEST_PORT}",
        "TTOS_NET_KILLSWITCH on=1",
        "[selftest] 26 net_up ok",
        "[selftest] 27 net_ping ok",
        "[selftest] 28 net_tcp ok",
        "[selftest] 29 net_udp ok",
        "[selftest] 30 fw_inbound ok",
        "[selftest] 31 py_socket ok",
        "[selftest] 32 js_socket ok",
        "[selftest] 33 ai_bridge ok",
        "[selftest] 34 killswitch ok",
        "PY_NET_OK",
        "JS_NET_OK",
    ]
    for req_line in mandatory_lines:
        if req_line not in before_ok:
            print(f"[TTOS][FAIL] Missing mandatory line before TTOS_USER_OK: {req_line}")
            return 1

    mode_str = "stealth" if stealth else "normal"
    print(f"[TTOS][PASS] All {len(required)} markers and {len(mandatory_lines)} mandatory lines verified ({mode_str}).")

    # 7. Host check (spec rev 6 §11.2)
    host_failures: list[str] = []
    if tcp_n < 3:
        host_failures.append(f"tcp echo connections {tcp_n} < 3")
    if udp_n < 3:
        host_failures.append(f"udp echo datagrams {udp_n} < 3")
    if ai_n < 1:
        host_failures.append(f"ai requests {ai_n} < 1")
    if not probe_ok:
        host_failures.append("inbound probe not executed")
    if host_failures:
        for what in host_failures:
            print(f"[TTOS][FAIL] host check: {what}")
        return 1
    print(f"[TTOS][PASS] host checks: tcp={tcp_n} udp={udp_n} ai={ai_n} probe=1")
    return 0


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="TTOS 1.0 Build & Bootable ISO Builder")
    parser.add_argument("--run", action="store_true", help="Launch interactive QEMU after build")
    parser.add_argument("--test", action="store_true", help="Build test ISO and run headless QEMU selftest")
    parser.add_argument("--stealth", action="store_true", help="Use Stealth RAM-Only mode with --run / --test")
    parser.add_argument("--build-dir", type=Path, default=None, help="Override build directory")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(sys.argv[1:] if argv is None else argv)

    if args.build_dir is not None:
        build_dir = args.build_dir.resolve()
        iso_file = build_dir / "ttos-1.0.iso"
    else:
        build_dir = ROOT_DIR / "build"
        iso_file = ROOT_DIR / "ttos-1.0.iso"

    build_dir.mkdir(parents=True, exist_ok=True)

    try:
        kernel_elf = build_kernel(build_dir)
        built_apps = build_userspace(build_dir)
        initrd_tar = build_initrd(build_dir, built_apps)
        limine_dir, limine_cli = ensure_limine(build_dir)
        ttfs_img = ensure_ttfs_img(build_dir / "ttfs.img", overwrite=False)

        limine_conf_bytes = (ROOT_DIR / "boot" / "limine.conf").read_bytes()
        build_iso(build_dir, iso_file, kernel_elf, initrd_tar, limine_dir, limine_cli, limine_conf_bytes)

        if args.test:
            return run_qemu_test(build_dir, kernel_elf, initrd_tar, limine_dir, limine_cli, stealth=args.stealth)
        if args.run:
            return run_qemu_interactive(iso_file, ttfs_img, stealth=args.stealth)
        return 0
    except RuntimeError as exc:
        print(f"[TTOS][ERROR] {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
