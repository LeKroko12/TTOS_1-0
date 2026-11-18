#!/usr/bin/env python3
"""
TTOS 1.0 Native Build & Bootable ISO 9660 Builder
Works natively on Windows (LLVM/Clang + Python) and Linux/WSL2.
"""

from __future__ import annotations

import os
import re
import shutil
import struct
import subprocess
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
BUILD_DIR = ROOT_DIR / "build"
LIMINE_DIR = BUILD_DIR / "limine"
KERNEL_ELF = BUILD_DIR / "ttos.elf"
ISO_FILE = ROOT_DIR / "ttos-1.0.iso"
SECTOR_SIZE = 2048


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
    """Convert NASM x86_64 syntax to GAS .intel_syntax noprefix."""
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


def build_kernel() -> None:
    llvm_dirs = [Path(r"C:\Program Files\LLVM\bin")]
    cxx = find_tool(["clang++"], llvm_dirs)
    ld = find_tool(["ld.lld"], llvm_dirs)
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
        f"-I{ROOT_DIR / 'kernel' / 'include'}",
        f"-I{ROOT_DIR / 'kernel'}",
    ]

    objects: list[Path] = []

    # Assemble x86_64 ASM sources
    nasm = find_tool(["nasm"], [Path(r"C:\Program Files\NASM")])
    for asm_src in sorted((ROOT_DIR / "kernel").rglob("*.asm")):
        rel = asm_src.relative_to(ROOT_DIR)
        obj = BUILD_DIR / f"{rel}.o"
        obj.parent.mkdir(parents=True, exist_ok=True)
        if nasm:
            run_cmd([nasm, "-f", "elf64", "-g", "-F", "dwarf", str(asm_src), "-o", str(obj)])
        else:
            gas_src = BUILD_DIR / f"{rel}.s"
            nasm_to_gas(asm_src, gas_src)
            run_cmd([cxx, "--target=x86_64-unknown-none-elf", "-c", str(gas_src), "-o", str(obj)])
        objects.append(obj)

    # Compile C++ kernel sources
    for cpp_src in sorted((ROOT_DIR / "kernel").rglob("*.cpp")):
        rel = cpp_src.relative_to(ROOT_DIR)
        obj = BUILD_DIR / f"{rel}.o"
        obj.parent.mkdir(parents=True, exist_ok=True)
        run_cmd([cxx, *cxx_flags, "-c", str(cpp_src), "-o", str(obj)])
        objects.append(obj)

    # Compile Rust #![no_std] kernel modules into static library
    rustc = find_tool(["rustc"], [Path.home() / ".cargo" / "bin"])
    if not rustc:
        raise RuntimeError(
            "rustc with target x86_64-unknown-none is required for Phase 4 Rust kernel modules."
        )
    rust_lib = BUILD_DIR / "libttos_rust.a"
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
        "-o", str(KERNEL_ELF),
    ])
    print(f"[TTOS] Linked kernel: {KERNEL_ELF}")


def ensure_limine() -> Path:
    if not LIMINE_DIR.exists():
        git = find_tool(["git"])
        if not git:
            raise RuntimeError("git is required to clone Limine v8.x-binary.")
        run_cmd([
            git, "clone",
            "https://github.com/limine-bootloader/limine.git",
            "--branch=v8.x-binary",
            "--depth=1",
            str(LIMINE_DIR),
        ])

    if os.name == "nt":
        limine_cli = LIMINE_DIR / "limine.exe"
        if not limine_cli.is_file():
            raise RuntimeError(f"Expected {limine_cli} in Limine v8.x-binary repo.")
        return limine_cli

    limine_cli = LIMINE_DIR / "limine"
    if not limine_cli.is_file():
        run_cmd(["make", "-C", str(LIMINE_DIR)])
    return limine_cli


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
    # ISO 9660 recording date: 2026-11-18 12:00:00 UTC
    rec_date = bytes([2026 - 1900, 11, 18, 12, 0, 0, 0])
    flags = 0x02 if is_dir else 0x00

    body = bytearray()
    body.append(0)  # placeholder record length
    body.append(0)  # extended attribute length
    body.extend(both_u32(lba))
    body.extend(both_u32(size))
    body.extend(rec_date)
    body.append(flags)
    body.append(0)  # file unit size
    body.append(0)  # interleave gap
    body.extend(both_u16(1))  # volume sequence number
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


def build_iso_python(iso_path: Path) -> None:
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
        bytearray(KERNEL_ELF.read_bytes()),
    )
    boot_dir.subdirs.append(limine_sub)
    boot_dir.files.append(ttos_elf_file)

    limine_used: set[str] = set()
    bios_cd_file = IsoFile(
        "limine-bios-cd.bin",
        make_iso_83("limine-bios-cd.bin", False, limine_used),
        bytearray((LIMINE_DIR / "limine-bios-cd.bin").read_bytes()),
    )
    uefi_cd_file = IsoFile(
        "limine-uefi-cd.bin",
        make_iso_83("limine-uefi-cd.bin", False, limine_used),
        bytearray((LIMINE_DIR / "limine-uefi-cd.bin").read_bytes()),
    )
    limine_sub.files.extend([
        IsoFile(
            "limine.conf",
            make_iso_83("limine.conf", False, limine_used),
            bytearray((ROOT_DIR / "boot" / "limine.conf").read_bytes()),
        ),
        IsoFile(
            "limine-bios.sys",
            make_iso_83("limine-bios.sys", False, limine_used),
            bytearray((LIMINE_DIR / "limine-bios.sys").read_bytes()),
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
            bytearray((LIMINE_DIR / "BOOTX64.EFI").read_bytes()),
        ),
        IsoFile(
            "BOOTIA32.EFI",
            make_iso_83("BOOTIA32.EFI", False, efi_boot_used),
            bytearray((LIMINE_DIR / "BOOTIA32.EFI").read_bytes()),
        ),
    ])

    # Breadth-first directory list for Path Tables & extent layout
    all_dirs: list[IsoDir] = []
    queue: list[IsoDir] = [root]
    while queue:
        cur = queue.pop(0)
        cur.path_idx = len(all_dirs) + 1
        all_dirs.append(cur)
        for sd in sorted(cur.subdirs, key=lambda x: x.iso_name):
            queue.append(sd)

    # Pass 1: Compute exact byte sizes of all directory extents
    for idx, d in enumerate(all_dirs):
        d.size = len(serialize_dir_records(d, is_root=(idx == 0)))

    # Build L-Path and M-Path tables to know their sector counts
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

    # Fixed descriptor & catalog sectors:
    # 0..15: System area, 16: PVD, 17: Boot Record, 18: Terminator, 19: Boot Catalog
    l_table_lba = 20
    pt_len = len(make_path_table(True))
    pt_sectors = max(1, (pt_len + SECTOR_SIZE - 1) // SECTOR_SIZE)
    m_table_lba = l_table_lba + pt_sectors

    next_lba = m_table_lba + pt_sectors

    # Assign directory LBAs
    for d in all_dirs:
        d.lba = next_lba
        next_lba += max(1, d.size // SECTOR_SIZE)

    # Assign file LBAs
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
    ts = b"2026111812000000\x00"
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
    val_entry[1] = 0x00  # x86 BIOS
    val_entry[4:28] = b"TTOS 1.0 Bootable ISO".ljust(24, b" ")
    val_entry[30] = 0x55
    val_entry[31] = 0xAA
    word_sum = sum(struct.unpack_from("<H", val_entry, i)[0] for i in range(0, 32, 2))
    struct.pack_into("<H", val_entry, 28, (-word_sum) & 0xFFFF)
    catalog[0:32] = val_entry

    # Default BIOS Boot Entry (4 * 512-byte sectors = 2048 bytes)
    bios_entry = bytearray(32)
    bios_entry[0] = 0x88  # Bootable
    bios_entry[1] = 0x00  # No emulation
    struct.pack_into("<H", bios_entry, 6, 4)
    struct.pack_into("<I", bios_entry, 8, bios_cd_file.lba)
    catalog[32:64] = bios_entry

    # UEFI Section Header
    efi_hdr = bytearray(32)
    efi_hdr[0] = 0x91  # Final section header
    efi_hdr[1] = 0xEF  # EFI platform
    struct.pack_into("<H", efi_hdr, 2, 1)
    catalog[64:96] = efi_hdr

    # UEFI Section Entry
    efi_entry = bytearray(32)
    efi_entry[0] = 0x88
    efi_entry[1] = 0x00
    efi_sectors_512 = min(0xFFFF, (len(uefi_cd_file.data) + 511) // 512)
    struct.pack_into("<H", efi_entry, 6, efi_sectors_512)
    struct.pack_into("<I", efi_entry, 8, uefi_cd_file.lba)
    catalog[96:128] = efi_entry

    # Serialize L-Table & M-Table with final LBAs
    l_table = make_path_table(True).ljust(pt_sectors * SECTOR_SIZE, b"\x00")
    m_table = make_path_table(False).ljust(pt_sectors * SECTOR_SIZE, b"\x00")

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


def build_iso(limine_cli: Path) -> None:
    xorriso = find_tool(["xorriso"])
    if xorriso:
        iso_root = BUILD_DIR / "iso_root"
        if iso_root.exists():
            shutil.rmtree(iso_root)
        (iso_root / "boot" / "limine").mkdir(parents=True, exist_ok=True)
        (iso_root / "EFI" / "BOOT").mkdir(parents=True, exist_ok=True)

        shutil.copy2(KERNEL_ELF, iso_root / "boot" / "ttos.elf")
        shutil.copy2(ROOT_DIR / "boot" / "limine.conf", iso_root / "boot" / "limine" / "limine.conf")
        for fn in ("limine-bios.sys", "limine-bios-cd.bin", "limine-uefi-cd.bin"):
            shutil.copy2(LIMINE_DIR / fn, iso_root / "boot" / "limine" / fn)
        shutil.copy2(LIMINE_DIR / "BOOTX64.EFI", iso_root / "EFI" / "BOOT" / "BOOTX64.EFI")
        shutil.copy2(LIMINE_DIR / "BOOTIA32.EFI", iso_root / "EFI" / "BOOT" / "BOOTIA32.EFI")

        run_cmd([
            xorriso, "-as", "mkisofs", "-R", "-r", "-J",
            "-b", "boot/limine/limine-bios-cd.bin",
            "-no-emul-boot", "-boot-load-size", "4", "-boot-info-table",
            "-hfsplus", "-apm-block-size", "2048",
            "--efi-boot", "boot/limine/limine-uefi-cd.bin",
            "-efi-boot-part", "--efi-boot-image", "--protective-msdos-label",
            str(iso_root), "-o", str(ISO_FILE),
        ])
    else:
        print("[TTOS] Building ISO 9660 + Rock Ridge + El Torito image via Python...")
        build_iso_python(ISO_FILE)

    # Retry briefly on Windows in case Defender/Indexer holds a short scan lock on the new ISO
    for attempt in range(5):
        try:
            run_cmd([str(limine_cli), "bios-install", str(ISO_FILE)])
            break
        except subprocess.CalledProcessError:
            if attempt == 4:
                raise
            print("[TTOS] Waiting briefly for file handle release before retrying bios-install...")
            time.sleep(1.0)
    print(f"[TTOS] Created bootable ISO: {ISO_FILE} ({ISO_FILE.stat().st_size} bytes)")


def main() -> int:
    build_kernel()
    limine_cli = ensure_limine()
    build_iso(limine_cli)
    return 0


if __name__ == "__main__":
    sys.exit(main())
