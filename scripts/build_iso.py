#!/usr/bin/env python3
"""
TTOS 1.0 Canonical Build, Initrd & Bootable ISO 9660 Builder (spec §2, §3.2, §11).
Works natively on Windows (LLVM/Clang + Rust + Python) and Linux/WSL2.
"""

from __future__ import annotations

import argparse
import io
import os
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import time
from dataclasses import dataclass, field
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
SECTOR_SIZE = 2048
TTFS_IMG_SIZE = 1024 * 1024  # 1 MiB (256 * 4 KiB blocks)
APP_NAME_RE = re.compile(r"^[a-z0-9_]{1,24}$")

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

    # Compile Rust #![no_std] kernel modules into static library
    rustc = find_tool(["rustc"], [Path.home() / ".cargo" / "bin"])
    if not rustc:
        raise RuntimeError(
            "rustc with target x86_64-unknown-none is required for TTOS Rust kernel modules."
        )
    rust_lib = build_dir / "libttos_rust.a"
    rust_lib.parent.mkdir(parents=True, exist_ok=True)
    run_cmd([
        rustc,
        "--edition=2021",
        "--target=x86_64-unknown-none",
        "--crate-type=staticlib",
        "--crate-name=ttos_rust",
        "-C", "opt-level=2",
        "-C", "panic=abort",
        "-C", "code-model=kernel",
        "-C", "relocation-model=static",
        "-C", "target-feature=-sse,-sse2",
        "-o", str(rust_lib),
        str(ROOT_DIR / "rust_modules" / "lib.rs"),
    ])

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
    """Build libttos, libm, TT-UI, all C11 apps and MicroPython (spec rev 4 §2.2, §2.4, §2.6)."""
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

    # Build MicroPython runtime /bin/python.elf (spec §2.6, §7.7)
    scripts_dir = str(Path(__file__).resolve().parent)
    if scripts_dir not in sys.path:
        sys.path.insert(0, scripts_dir)
    import build_micropython  # noqa: PLC0415

    mp_objs = build_micropython.build_objects(build_dir, cc, user_cflags)
    python_elf = link_user_elf("python", mp_objs)
    mp_manifest = ROOT_DIR / "userspace" / "runtimes" / "micropython" / "app.manifest"
    built_apps.append(("python", python_elf, mp_manifest if mp_manifest.is_file() else None))

    return built_apps


def build_initrd(build_dir: Path, built_apps: list[tuple[str, Path, Path | None]]) -> Path:
    """Create reproducible sorted POSIX USTAR initrd.tar (spec §2.4)."""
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
    if len(entries) > 256:
        raise RuntimeError(f"initrd.tar exceeds 256 entries ({len(entries)} entries, spec §2.4)")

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


def make_test_limine_conf(base_conf_text: str, stealth: bool) -> bytes:
    """Create test limine.conf with timeout: 0, default_entry: 1|2, and selftest=1 (spec §3.2)."""
    default_entry = 2 if stealth else 1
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
            if "selftest=1" not in stripped:
                out_lines.append(f"{line} selftest=1")
            else:
                out_lines.append(line)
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
    cmd = [
        qemu,
        "-M", "pc",
        "-m", "512M",
        "-cdrom", str(iso_path),
        "-drive", f"file={ttfs_img},format=raw,if=ide,index=0",
        "-serial", "stdio",
        "-rtc", "base=localtime",
        "-vga", "std",
    ]
    run_cmd(cmd)
    return 0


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

    base_conf = (ROOT_DIR / "boot" / "limine.conf").read_text(encoding="utf-8")
    test_conf = make_test_limine_conf(base_conf, stealth=stealth)
    test_iso = build_dir / "ttos-test.iso"
    build_iso(build_dir, test_iso, kernel_elf, initrd_tar, limine_dir, limine_cli, test_conf)

    test_img = ensure_ttfs_img(build_dir / "ttfs-test.img", overwrite=True)
    serial_log = build_dir / "serial-test.log"
    if serial_log.exists():
        serial_log.unlink()

    cmd = [
        qemu,
        "-M", "pc",
        "-m", "512M",
        "-cdrom", str(test_iso),
        "-drive", f"file={test_img},format=raw,if=ide,index=0",
        "-serial", f"file:{serial_log}",
        "-rtc", "base=localtime",
        "-vga", "std",
        "-display", "none",
        "-no-reboot",
    ]
    print(f"[TTOS] Running headless QEMU test ({'stealth' if stealth else 'normal'}):")
    print(f"[TTOS]   {' '.join(cmd)}")

    proc = subprocess.Popen(cmd, cwd=str(ROOT_DIR))
    timeout_s = 150.0
    deadline = time.monotonic() + timeout_s
    stop_markers = ("TTOS_USER_OK", "TTOS_USER_FAIL", "TTOS_PANIC")
    log_text = ""

    try:
        while time.monotonic() < deadline:
            if serial_log.exists():
                log_text = serial_log.read_text(encoding="utf-8", errors="replace")
                if any(m in log_text for m in stop_markers):
                    time.sleep(0.3)
                    log_text = serial_log.read_text(encoding="utf-8", errors="replace")
                    break
            if proc.poll() is not None:
                if serial_log.exists():
                    log_text = serial_log.read_text(encoding="utf-8", errors="replace")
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

    print("[TTOS] --- Serial Log ---")
    print(log_text.rstrip())
    print("[TTOS] --- End Serial Log ---")

    forbidden = [
        "TTOS_PANIC",
        "CPU EXCEPTION",
        "TTOS_USER_FAIL",
        "TTOS_TTFS_CORRUPT",
        "PY_SELFTEST FAIL",
    ]
    for bad in forbidden:
        if bad in log_text:
            print(f"[TTOS][FAIL] Forbidden marker found in serial log: {bad}")
            return 1
    if re.search(r"mathtest[^\r\n]*FAIL", log_text):
        print("[TTOS][FAIL] Forbidden mathtest FAIL found in serial log")
        return 1

    if stealth:
        required = [
            "TTOS_INITRD_OK files=",
            "TTOS_TTFS_OK mode=stealth disk=0 unlocked=1",
            "TTOS_SANDBOX_OK",
            "TTOS_FPU_OK mode=fxsave",
            "TTOS_SCHED_OK",
            "TTOS_WM_OK",
            "TTOS_BOOT_OK",
            "TTOS_PROC_SPAWN pid=1 name=selftest",
            "TTOS_USER_OK",
        ]
    else:
        required = [
            "TTOS_INITRD_OK files=",
            "TTOS_TTFS_FORMAT reason=empty",
            "TTOS_TTFS_OK mode=normal disk=1 unlocked=0",
            "TTOS_SANDBOX_OK",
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
        "[selftest] 16 fpu_basic ok",
        "[selftest] 17 fpu_isolation ok",
        "[selftest] 19 tt_ui ok",
        "[selftest] 20 libm ok",
        "[selftest] 21 python ok",
        "PY_SELFTEST OK",
    ]
    for req_line in mandatory_lines:
        if req_line not in before_ok:
            print(f"[TTOS][FAIL] Missing mandatory line before TTOS_USER_OK: {req_line}")
            return 1

    mode_str = "stealth" if stealth else "normal"
    print(f"[TTOS][PASS] All {len(required)} markers and {len(mandatory_lines)} mandatory lines verified ({mode_str}).")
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
