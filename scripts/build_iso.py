#!/usr/bin/env python3
"""
TTOS 1.0 Canonical Build, Initrd & Bootable ISO 9660 Builder (spec rev 10 §2, §3.2, §11).
Works natively on Windows (LLVM/Clang + Rust/Cargo + Python) and Linux/WSL2.

  python scripts/build_iso.py                     build everything (dev kernel, Rust, userspace, ISO)
  python scripts/build_iso.py --run [--stealth] [--virtio]
                                                  + interactive QEMU (E1000 or VirtIO-Net, COM2 server)
  python scripts/build_iso.py --test              + test runs A (E1000, selftest) and B (VirtIO,
                                                    static IP, persistence) on the same disk image
  python scripts/build_iso.py --test --stealth    + stealth run A with the zero-trace image check
  python scripts/build_iso.py --release [--no-smoke]
                                                  release kernel (TTOS_RELEASE=1), release initrd and
                                                  limine.conf, ISO + SHA256SUMS in build/release,
                                                  then the smoke boot (ACPI power button)
  ... [--model <name>[,<name>...]]                models for models.tar (default stories260K, always
                                                  included; the first name becomes /models/default)
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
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
import tempfile
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
SECTOR_SIZE = 2048
TTFS_IMG_SIZE = 1024 * 1024  # 1 MiB (256 * 4 KiB blocks)
APP_NAME_RE = re.compile(r"^[a-z0-9_]{1,24}$")
INITRD_MAX_ENTRIES = 256      # initrd entry limit (spec §2.4)
QEMU_TIMEOUT_A_S = 660.0      # total timeout of test run A, normal and stealth (spec rev 10 §11.2)
QEMU_TIMEOUT_B_S = 300.0      # total timeout of test run B (spec rev 10 §11.2)
ACPI_POWEROFF_WAIT_S = 45.0   # after TTOS_USER_OK/_FAIL: wait for the guest's ACPI power-off
QEMU_CPU = "qemu64,+smep,+smap"   # every QEMU call (spec rev 7 §11.2)

# Network / COM2 setup of QEMU (spec rev 6 §11.2, rev 7 §11.2)
NIC_MAC = "52:54:00:12:34:56"     # E1000 (run A, --run, release smoke)
NIC_MAC_B = "52:54:00:12:34:57"   # VirtIO-Net (run B, --run --virtio)
RUN_COM2_PORT = 4555          # --run: COM2 TCP server for scripts/ai_bridge.py
RUN_HOSTFWD_PORT = 8000       # --run: host 127.0.0.1:8000 -> guest :8000
TEST_INBOUND_GUEST_PORT = 7777
TEST_AI_MODEL = "ttos-test"
ECHO_GREETING = b"TTOS-ECHO 1\n"
ECHO_IDLE_TIMEOUT_S = 10.0
PROBE_MARKER = "TTOS_NET_PROBE_IN port=7777"
TEST_PERSIST_GUEST_PORT = 7778
PROBE2_MARKER = "TTOS_NET_PROBE_IN port=7778"
PERSIST_OK_LINE = "[nettest] persist ok"
STATIC_IP_GUEST = "10.0.2.16"
STATIC_IP_TOKEN = "ip=10.0.2.16/24,10.0.2.2,10.0.2.3"

# Dev-only cmdline tokens (spec rev 7 §3.3); forbidden in a release limine.conf.
TEST_TOKEN_PREFIXES = ("selftest=", "nettest=", "aitest=", "testunlock=", "persist=", "poweroff=")
# Initrd paths left out of the release initrd (spec rev 7 §2.9 step 3).
RELEASE_INITRD_EXCLUDE = frozenset({
    "bin/selftest.elf",
    "bin/selftest.manifest",
    "bin/nettest.elf",
    "bin/nettest.manifest",
    "share/python/selftest.py",
    "share/python/net_selftest.py",
    "share/js/selftest.js",
    "share/js/selftest_ts.ts",
    "share/js/net_selftest.js",
    "share/js/net_async.js",          # spec rev 9 §2.9 (test script of selftest 45)
    "bin/admintest.elf",              # spec rev 10 §2.9 (selftest 52)
    "bin/admintest.manifest",
    "share/python/ui_ext_test.py",    # spec rev 10 §2.9 (selftest 51)
    "share/js/ui_ext_test.js",
})
# Product programs that must be inside the release initrd (spec rev 9 §2.9, rev 10 §2.9).
RELEASE_INITRD_REQUIRED = (
    "bin/llm.elf",
    "bin/llm.manifest",
    "bin/tt_monitor.elf",
    "bin/tt_monitor.manifest",
    "bin/tt_files.elf",
    "bin/tt_files.manifest",
    "bin/tt_code.elf",
    "bin/tt_code.manifest",
    "bin/tt_ai.elf",
    "bin/tt_ai.manifest",
    "bin/tt_settings.elf",
    "bin/tt_settings.manifest",
    "share/THIRD_PARTY.txt",
)
RELEASE_INITRD_EXCLUDE_DIR = "share/js/tests"
SMOKE_DESKTOP_TIMEOUT_S = 120.0   # release smoke: wait for TTOS_DESKTOP_READY (spec rev 7 §11.7)
SMOKE_SETTLE_S = 2.0              # then wait 2 s before the power button

# Local LLM engine and model container (spec rev 8 §0.1, §2.9-§2.11)
LLAMA2C_COMMIT = "350e04fe35433e6d2941dce5a1f53308f87058eb"
TINYLLAMAS_REV = "0bd21da7698eaf29a0d7de3992de8a46ef624add"
TINYLLAMAS_URL = "https://huggingface.co/karpathy/tinyllamas"
LLAMA2C_URL = "https://github.com/karpathy/llama2.c"
MODEL_DATASET = "TinyStories (CDLA-Sharing-1.0)"
MODEL_DATASET_LONG = "TinyStories (roneneldan/TinyStories), CDLA-Sharing-1.0, arXiv:2305.07759"
DEFAULT_MODEL = "stories260K"
MODELS_TAR_MIN = 1024                 # ModelStore accepts 1 KiB .. 1 GiB (spec rev 8 §5.13)
MODELS_TAR_MAX = 1 << 30
MODELS_TAR_MAX_ENTRIES = 64


@dataclass(frozen=True)
class ModelSpec:
    """Source files of one model for models.tar (spec rev 8 §2.11 no. 2)."""
    name: str
    params: str          # "260K" / "15M"
    model_file: str      # source file name of model.bin
    model_lock: str      # runtimes.lock key of model.bin
    tok_file: str        # source file name of tokenizer.bin
    tok_lock: str        # runtimes.lock key of tokenizer.bin
    optional: bool       # True: build/downloads/models/<name>/ (fetch_runtimes.py --only model:<name>)


MODEL_SPECS = {
    "stories260K": ModelSpec("stories260K", "260K", "stories260K.bin",
                             "model:stories260K/stories260K.bin", "tok512.bin",
                             "model:stories260K/tok512.bin", False),
    "stories15M": ModelSpec("stories15M", "15M", "stories15M.bin",
                            "model-opt:stories15M/stories15M.bin", "tokenizer.bin",
                            "model-opt:stories15M/tokenizer.bin", True),
}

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


def build_kernel(
    build_dir: Path,
    release: bool = False,
    rust_lib: Path | None = None,
    obj_dir: Path | None = None,
    out_elf: Path | None = None,
) -> Path:
    """Compile and link the kernel (spec rev 7 §2.2).

    Dev build: -DTTOS_RELEASE=0, objects under <build>, ELF <build>/ttos.elf.
    Release build (spec rev 7 §2.9): -DTTOS_RELEASE=1, objects under `obj_dir`
    (<build>/release/obj), ELF `out_elf` (<build>/release/ttos.elf).
    `rust_lib`: an already built staticlib; None builds it via Cargo.
    """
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
        f"-DTTOS_RELEASE={1 if release else 0}",
    ]
    if obj_dir is None:
        obj_dir = build_dir
    obj_dir.mkdir(parents=True, exist_ok=True)

    objects: list[Path] = []

    # Assemble x86_64 ASM sources
    nasm = find_tool(["nasm"], NASM_DIRS)
    for asm_src in sorted((ROOT_DIR / "kernel").rglob("*.asm")):
        rel = asm_src.relative_to(ROOT_DIR)
        obj = obj_dir / f"{rel}.o"
        obj.parent.mkdir(parents=True, exist_ok=True)
        if nasm:
            run_cmd([nasm, "-f", "elf64", "-g", "-F", "dwarf", str(asm_src), "-o", str(obj)])
        else:
            gas_src = obj_dir / f"{rel}.s"
            nasm_to_gas(asm_src, gas_src)
            run_cmd([cxx, "--target=x86_64-unknown-none-elf", "-c", str(gas_src), "-o", str(obj)])
        objects.append(obj)

    # Compile C++ kernel sources
    for cpp_src in sorted((ROOT_DIR / "kernel").rglob("*.cpp")):
        rel = cpp_src.relative_to(ROOT_DIR)
        obj = obj_dir / f"{rel}.o"
        obj.parent.mkdir(parents=True, exist_ok=True)
        run_cmd([cxx, *cxx_flags, "-c", str(cpp_src), "-o", str(obj)])
        objects.append(obj)

    # Rust #![no_std] kernel modules via the Cargo workspace (spec rev 6 §2.8)
    if rust_lib is None:
        rust_lib = build_rust(build_dir)

    # Link ELF64 Higher-Half kernel
    kernel_elf = out_elf if out_elf is not None else build_dir / "ttos.elf"
    kernel_elf.parent.mkdir(parents=True, exist_ok=True)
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
    print(f"[TTOS] Linked {'release' if release else 'dev'} kernel: {kernel_elf}")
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

    # Local LLM engine /bin/llm.elf (llama2.c port, spec rev 8 §2.4, §2.10, §7.18).
    # build_objects verifies upstream/ against runtimes.lock and adds the port flags.
    build_llm = _import_script("build_llm")
    llm_objs = build_llm.build_objects(cc, list(user_cflags), build_dir)
    llm_elf = link_user_elf("llm", llm_objs)
    llm_manifest = ROOT_DIR / "userspace" / "runtimes" / "llama2c" / "app.manifest"
    if not llm_manifest.is_file():
        raise RuntimeError(f"{llm_manifest} fehlt (bin/llm.manifest, spec rev 8 §2.4)")
    built_apps.append(("llm", llm_elf, llm_manifest))
    print(f"[TTOS] llm.elf size: {llm_elf.stat().st_size} bytes ({llm_elf.stat().st_size / 1024:.1f} KiB)")

    return built_apps


def build_initrd(
    build_dir: Path,
    built_apps: list[tuple[str, Path, Path | None]],
    out_path: Path | None = None,
    exclude=None,
    extra_files: list[tuple[str, bytes]] | None = None,
) -> Path:
    """Create reproducible sorted POSIX USTAR initrd.tar (spec §2.4).

    userspace/share/** (including share/js/**) is copied to share/**.
    More than INITRD_MAX_ENTRIES entries abort the build.
    `out_path`: target file (default <build>/initrd.tar). `exclude(arcname)`:
    entries for which it returns True are left out (release initrd, spec rev 7
    §2.9 step 3). `extra_files`: generated files (arcname, data), e.g.
    share/THIRD_PARTY.txt (spec rev 8 §2.4); they replace a file of the same name.
    """
    initrd_path = out_path if out_path is not None else build_dir / "initrd.tar"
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

    for arcname, data in extra_files or []:
        clean = arcname.strip("/")
        if "/" in clean:
            add_dir(clean.rsplit("/", 1)[0])
        if any(e[0] == clean for e in entries):
            print(f"[TTOS] Initrd: {clean} replaced by the generated file")
            entries = [e for e in entries if e[0] != clean]
        entries.append((clean, False, bytes(data), 0o644))

    if exclude is not None:
        entries = [e for e in entries if not exclude(e[0])]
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


# ---------------------------------------------------------------------------
# Model container models.tar and third-party notices (spec rev 8 §2.9, §2.11)
# ---------------------------------------------------------------------------

@dataclass
class ModelData:
    """One verified model for models.tar (spec rev 8 §2.11)."""
    spec: ModelSpec
    model: bytes
    tokenizer: bytes
    header: dict
    sha256_model: str
    sha256_tokenizer: str

    @property
    def name(self) -> str:
        return self.spec.name


def parse_model_names(arg: str | None) -> list[str]:
    """--model <name>[,<name>...] (spec rev 8 §2.1): known names only, no
    duplicates, the first name becomes the default, stories260K is always included."""
    names: list[str] = []
    for raw in (arg or DEFAULT_MODEL).split(","):
        name = raw.strip()
        if not name:
            continue
        if name not in MODEL_SPECS:
            raise RuntimeError(f"unbekanntes Modell '{name}' (bekannt: {', '.join(MODEL_SPECS)})")
        if name not in names:
            names.append(name)
    if not names:
        names.append(DEFAULT_MODEL)
    if DEFAULT_MODEL not in names:
        names.append(DEFAULT_MODEL)
    return names


def read_runtimes_lock() -> dict[str, tuple[str, str]]:
    """file:/model:/model-opt: lines of userspace/runtimes/runtimes.lock:
    key -> (version, sha256 hex). crate: lines and plain runtime lines are ignored."""
    lock = ROOT_DIR / "userspace" / "runtimes" / "runtimes.lock"
    if not lock.is_file():
        raise RuntimeError(f"{lock} fehlt")
    out: dict[str, tuple[str, str]] = {}
    for line in lock.read_text(encoding="utf-8").splitlines():
        parts = line.split()
        if len(parts) != 3 or not parts[2].startswith("sha256="):
            continue
        if not parts[0].startswith(("file:", "model:", "model-opt:")):
            continue
        out[parts[0]] = (parts[1], parts[2][len("sha256="):].lower())
    return out


def _verified_source(path: Path, lock_key: str, lock: dict[str, tuple[str, str]]) -> tuple[bytes, str]:
    if lock_key not in lock:
        raise RuntimeError(f"runtimes.lock: Zeile '{lock_key}' fehlt (spec rev 8 §2.10)")
    data = path.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    if digest != lock[lock_key][1]:
        raise RuntimeError(f"SHA-256 von {path} weicht von runtimes.lock ab ({lock_key}): {digest}")
    return data, digest


def collect_models(model_names: list[str]) -> list[ModelData]:
    """Load and verify the model sources (spec rev 8 §2.11 no. 1-3): SHA-256
    against runtimes.lock, 28-byte header within the limits of §7.18 no. 3."""
    llm_ref = _import_script("llm_ref")
    lock = read_runtimes_lock()
    models: list[ModelData] = []
    for name in model_names:
        spec = MODEL_SPECS.get(name)
        if spec is None:
            raise RuntimeError(f"unbekanntes Modell '{name}'")
        if spec.optional:
            src_dir = ROOT_DIR / "build" / "downloads" / "models" / name
            hint = f"python scripts/fetch_runtimes.py --only model:{name}"
        else:
            src_dir = ROOT_DIR / "userspace" / "models" / name
            hint = "python scripts/fetch_runtimes.py --only models"
        model_path = src_dir / spec.model_file
        tok_path = src_dir / spec.tok_file
        for p in (model_path, tok_path):
            if not p.is_file():
                raise RuntimeError(f"Modelldatei {p} fehlt. Zuerst: {hint}")
        model, sha_m = _verified_source(model_path, spec.model_lock, lock)
        tok, sha_t = _verified_source(tok_path, spec.tok_lock, lock)
        try:
            header = llm_ref.parse_header(model)
            llm_ref.Tokenizer(tok, header["vocab"])
        except ValueError as exc:
            raise RuntimeError(f"Modell {name}: Header-/Tokenizer-Pruefung fehlgeschlagen: {exc}") from exc
        models.append(ModelData(spec, model, tok, header, sha_m, sha_t))
    return models


def _model_info_txt(m: ModelData) -> bytes:
    h = m.header
    lines = [
        f"name={m.name}",
        "format=llama2c-v0",
        f"params={m.spec.params}",
        f"dim={h['dim']}",
        f"hidden={h['hidden_dim']}",
        f"layers={h['n_layers']}",
        f"heads={h['n_heads']}",
        f"kv_heads={h['n_kv_heads']}",
        f"vocab={h['vocab']}",
        f"seq={h['seq_len']}",
        f"shared_classifier={1 if h['shared'] else 0}",
        "license=MIT",
        f"source={TINYLLAMAS_URL}",
        f"revision={TINYLLAMAS_REV}",
        f"dataset={MODEL_DATASET}",
        f"sha256_model={m.sha256_model}",
        f"sha256_tokenizer={m.sha256_tokenizer}",
    ]
    return ("\n".join(lines) + "\n").encode("ascii")


def _model_license_txt(m: ModelData) -> bytes:
    lines = [
        f"TinyStories {m.name} - llama2.c checkpoint (model.bin) and tokenizer (tokenizer.bin)",
        "",
        "License: MIT (according to the model card of karpathy/tinyllamas;",
        "         the repository contains no separate LICENSE file)",
        f"Source:  {TINYLLAMAS_URL}",
        f"Revision: {TINYLLAMAS_REV}",
        f"Training data: {MODEL_DATASET_LONG}",
        f"Engine: llama2.c {LLAMA2C_COMMIT} (MIT, Copyright (c) 2023 Andrej)",
        "Full notices: /share/THIRD_PARTY.txt",
    ]
    return ("\n".join(lines) + "\n").encode("ascii")


def _models_readme_txt(models: list[ModelData]) -> bytes:
    lines = [
        "TTOS 1.0 - models.tar (boot module, read-only below /models)",
        "",
        f"Default model: {models[0].name} (see /models/default)",
        "",
        "Models:",
    ]
    for m in models:
        h = m.header
        lines.append(f"  {m.name}: params={m.spec.params} dim={h['dim']} hidden={h['hidden_dim']} "
                     f"layers={h['n_layers']} heads={h['n_heads']} kv_heads={h['n_kv_heads']} "
                     f"vocab={h['vocab']} seq={h['seq_len']} license=MIT")
    lines += [
        "",
        "Format: llama2.c checkpoint v0 (<name>/model.bin), llama2.c tokenizer (<name>/tokenizer.bin).",
        f"Source: {TINYLLAMAS_URL} (revision {TINYLLAMAS_REV})",
        f"Training data: {MODEL_DATASET_LONG}",
        "The models continue English children's stories; they are not chat models.",
        "Licenses: see /share/THIRD_PARTY.txt",
    ]
    return ("\n".join(lines) + "\n").encode("ascii")


def models_tar_entries(models: list[ModelData]) -> list[tuple[str, bool, bytes, int]]:
    """Sorted archive entries (arcname, is_dir, data, mode) of spec rev 8 §2.11 no. 4."""
    entries: list[tuple[str, bool, bytes, int]] = [
        ("README.txt", False, _models_readme_txt(models), 0o444),
        ("default", False, (models[0].name + "\n").encode("ascii"), 0o444),
    ]
    for m in models:
        entries += [
            (f"{m.name}/", True, b"", 0o555),
            (f"{m.name}/model.bin", False, m.model, 0o444),
            (f"{m.name}/tokenizer.bin", False, m.tokenizer, 0o444),
            (f"{m.name}/info.txt", False, _model_info_txt(m), 0o444),
            (f"{m.name}/LICENSE.txt", False, _model_license_txt(m), 0o444),
        ]
    entries.sort(key=lambda e: e[0])
    return entries


def write_ustar(path: Path, entries: list[tuple[str, bool, bytes, int]]) -> None:
    """Deterministic USTAR (mtime 0, uid/gid 0, empty uname/gname), entry order as given."""
    path.parent.mkdir(parents=True, exist_ok=True)
    with tarfile.open(path, "w", format=tarfile.USTAR_FORMAT) as tf:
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


def build_models_tar(build_dir: Path, models: list[ModelData] | list[str],
                     out_path: Path | None = None) -> Path:
    """Create <build>/models.tar (spec rev 8 §2.11) for every build (dev, test,
    release): Limine aborts if a module_path is missing. `models` are verified
    ModelData objects or model names (verified here); the first is the default."""
    if models and isinstance(models[0], str):
        models = collect_models(list(models))  # type: ignore[arg-type]
    if not models:
        raise RuntimeError("models.tar: keine Modelle")
    names = [m.name for m in models]  # type: ignore[union-attr]
    if DEFAULT_MODEL not in names:
        raise RuntimeError(f"models.tar: {DEFAULT_MODEL} fehlt")
    entries = models_tar_entries(models)  # type: ignore[arg-type]
    if len(entries) > MODELS_TAR_MAX_ENTRIES:
        raise RuntimeError(f"models.tar: {len(entries)} Eintraege > {MODELS_TAR_MAX_ENTRIES}")
    tar_path = out_path if out_path is not None else build_dir / "models.tar"
    write_ustar(tar_path, entries)
    size = tar_path.stat().st_size
    if not MODELS_TAR_MIN <= size <= MODELS_TAR_MAX:
        raise RuntimeError(f"models.tar: Groesse {size} ausserhalb 1 KiB .. 1 GiB")
    print(f"[TTOS] models.tar: {len(names)} Modelle ({', '.join(names)}), "
          f"{size / (1024 * 1024):.1f} MiB, default={names[0]}")
    return tar_path


def read_models_tar_member(tar_path: Path, member: str) -> bytes | None:
    """Content of a regular file in models.tar, None if missing."""
    with tarfile.open(tar_path, "r") as tf:
        try:
            ti = tf.getmember(member)
        except KeyError:
            return None
        if not ti.isfile():
            return None
        f = tf.extractfile(ti)
        return f.read() if f is not None else None


def limine_version() -> str:
    """Limine version from build/limine (git tag of the v8.x-binary clone)."""
    limine_dir = ROOT_DIR / "build" / "limine"
    git = find_tool(["git"])
    if git and (limine_dir / ".git").exists():
        try:
            res = subprocess.run([git, "describe", "--tags"], cwd=str(limine_dir),
                                 capture_output=True, text=True, timeout=20)
            tag = res.stdout.strip()
            if res.returncode == 0 and re.fullmatch(r"[A-Za-z0-9._-]{1,64}", tag):
                return tag
        except (OSError, subprocess.SubprocessError):
            pass
    return "v8.x-binary"


def vendored_crates() -> list[tuple[str, str, str]]:
    """(name, version, license) of every crate in rust_modules/vendor (Cargo.toml [package])."""
    vendor = ROOT_DIR / "rust_modules" / "vendor"
    crates: list[tuple[str, str, str]] = []
    if not vendor.is_dir():
        return crates
    for d in sorted(vendor.iterdir(), key=lambda p: p.name.lower()):
        toml = d / "Cargo.toml"
        if not d.is_dir() or not toml.is_file():
            continue
        fields: dict[str, str] = {}
        in_package = False
        for line in toml.read_text(encoding="utf-8", errors="replace").splitlines():
            stripped = line.strip()
            if stripped.startswith("["):
                in_package = stripped == "[package]"
                continue
            if not in_package:
                continue
            m = re.match(r'^(name|version|license)\s*=\s*"([^"]*)"', stripped)
            if m and m.group(1) not in fields:
                fields[m.group(1)] = m.group(2)
        crates.append((fields.get("name", d.name), fields.get("version", "?"),
                       fields.get("license", "see crate")))
    return crates


def make_third_party_text(models: list[ModelData]) -> bytes:
    """THIRD_PARTY.txt (ASCII, spec rev 8 §2.9 no. 4), identical for
    share/THIRD_PARTY.txt and <build>/release/THIRD_PARTY.txt."""
    lic_path = ROOT_DIR / "userspace" / "runtimes" / "llama2c" / "upstream" / "LICENSE"
    if not lic_path.is_file():
        raise RuntimeError(f"{lic_path} fehlt (python scripts/fetch_runtimes.py --only llama2c)")
    llama_license = lic_path.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n").rstrip("\n")
    sep = "=" * 72
    lines = [
        "TTOS 1.0 - Third-party software and data",
        "",
        sep,
        "Limine",
        f"Version: {limine_version()}",
        "License: BSD-2-Clause",
        "Source:  https://github.com/limine-bootloader/limine (branch v8.x-binary)",
        "",
        sep,
        "MicroPython 1.24.1",
        "Version: 1.24.1",
        "License: MIT",
        "Source:  https://micropython.org/",
        "",
        "QuickJS 2025-04-26",
        "Version: 2025-04-26",
        "License: MIT",
        "Source:  https://bellard.org/quickjs/",
        "",
        sep,
        "llama2.c",
        f"Version: commit {LLAMA2C_COMMIT} (2024-05-29)",
        "License: MIT (Copyright (c) 2023 Andrej)",
        f"Source:  {LLAMA2C_URL}",
        "",
        llama_license,
        "",
    ]
    for m in models:
        lines += [
            sep,
            f"TinyStories {m.name}",
            f"Version: karpathy/tinyllamas revision {TINYLLAMAS_REV}",
            "License: MIT (model card)",
            f"Source:  {TINYLLAMAS_URL}",
            f"Training data: {MODEL_DATASET_LONG}",
            f"SHA-256 model.bin:     {m.sha256_model}",
            f"SHA-256 tokenizer.bin: {m.sha256_tokenizer}",
            "",
        ]
    lines += [sep, "Rust crates (rust_modules/vendor)"]
    for name, version, lic in vendored_crates():
        lines.append(f"{name} {version} {lic}")
    text = "\n".join(lines) + "\n"
    return text.encode("ascii", errors="replace")


THIRD_PARTY_REQUIRED = ("llama2.c", LLAMA2C_COMMIT, "TinyStories stories260K", "CDLA-Sharing-1.0")


def verify_third_party(data: bytes) -> None:
    """--release control of spec rev 8 §11.7: RuntimeError if a required line is missing."""
    text = data.decode("ascii", errors="replace")
    missing = [req for req in THIRD_PARTY_REQUIRED if req not in text]
    if missing:
        raise RuntimeError(f"THIRD_PARTY.txt: fehlende Angaben {', '.join(missing)}")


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
    models_tar: Path,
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
    models_file = IsoFile(
        "models.tar",
        make_iso_83("models.tar", False, boot_used),
        bytearray(models_tar.read_bytes()),
    )
    boot_dir.subdirs.append(limine_sub)
    boot_dir.files.extend([ttos_elf_file, initrd_file, models_file])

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
    models_tar: Path,
    limine_dir: Path,
    limine_cli: Path,
    limine_conf_bytes: bytes,
    force_python: bool = False,
) -> Path:
    """Bootable ISO with boot/ttos.elf, boot/initrd.tar and boot/models.tar
    (second Limine module, spec rev 8 §2.11 no. 5)."""
    xorriso = None if force_python else find_tool(["xorriso"])
    if xorriso:
        iso_root = build_dir / "iso_root"
        if iso_root.exists():
            shutil.rmtree(iso_root)
        (iso_root / "boot" / "limine").mkdir(parents=True, exist_ok=True)
        (iso_root / "EFI" / "BOOT").mkdir(parents=True, exist_ok=True)

        shutil.copy2(kernel_elf, iso_root / "boot" / "ttos.elf")
        shutil.copy2(initrd_tar, iso_root / "boot" / "initrd.tar")
        shutil.copy2(models_tar, iso_root / "boot" / "models.tar")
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
        build_iso_python(iso_path, kernel_elf, initrd_tar, models_tar, limine_dir, limine_conf_bytes)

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


def strip_test_tokens(tokens: list[str], drop_ip: bool = False) -> list[str]:
    """Remove every dev test token (spec rev 7 §3.3) and optionally ip=..."""
    out: list[str] = []
    for tok in tokens:
        if tok.startswith(TEST_TOKEN_PREFIXES):
            continue
        if drop_ip and tok.startswith("ip="):
            continue
        out.append(tok)
    return out


def test_tokens_for_run(run: str, echo_port: int, stealth: bool = False) -> list[str]:
    """Tokens appended to every cmdline of a test limine.conf (spec rev 8 §3.2).
    Stealth run A has no COM2 and therefore no aitest=1."""
    if not 1 <= echo_port <= 65535:
        raise RuntimeError(f"invalid echo port for the test cmdline: {echo_port}")
    if run == "A" and stealth:
        return ["selftest=1", f"nettest={echo_port}", "testunlock=1", "persist=1", "poweroff=1"]
    if run == "A":
        return ["selftest=1", f"nettest={echo_port}", "aitest=1", "testunlock=1",
                "persist=1", "poweroff=1"]
    if run == "B":
        return ["selftest=1", f"nettest={echo_port}", "testunlock=1", "persist=2",
                "poweroff=1", STATIC_IP_TOKEN]
    raise RuntimeError(f"unknown test run: {run}")


def make_test_limine_conf(base_conf_text: str, stealth: bool, echo_port: int, run: str = "A") -> bytes:
    """Create the test limine.conf (spec rev 8 §3.2, §11.2).

    timeout: 0, default_entry: 1 (normal) | 2 (stealth; run A only). Test tokens
    already present in a base cmdline are removed (run B also drops ip=), then
    the tokens of the run are appended, so the result never carries duplicates:
      run A normal : selftest=1 nettest=<p> aitest=1 testunlock=1 persist=1 poweroff=1
      run A stealth: selftest=1 nettest=<p> testunlock=1 persist=1 poweroff=1
      run B        : selftest=1 nettest=<p> testunlock=1 persist=2 poweroff=1 ip=10.0.2.16/24,...
    Every other line (both module_path lines included) is kept unchanged.
    """
    if run == "B" and stealth:
        raise RuntimeError("test run B uses the normal entry only")
    default_entry = 2 if stealth else 1
    extra_tokens = test_tokens_for_run(run, echo_port, stealth)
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
            tokens = strip_test_tokens(stripped[len("cmdline:"):].split(), drop_ip=(run == "B"))
            out_lines.append(f"{indent}cmdline: {' '.join([*tokens, *extra_tokens])}")
        else:
            out_lines.append(line)

    if not inserted_default:
        out_lines.insert(0, f"default_entry: {default_entry}")
        out_lines.insert(0, "timeout: 0")

    return ("\n".join(out_lines) + "\n").encode("utf-8")


# ---------------------------------------------------------------------------
# Release build (spec rev 7 §2.9, §9.9)
# ---------------------------------------------------------------------------

def make_release_limine_conf(base_conf_text: str) -> bytes:
    """Release limine.conf: first line "editor_enabled: no", rest as boot/limine.conf
    (timeout: 3 stays). Existing editor_enabled lines are replaced."""
    lines = [ln for ln in base_conf_text.splitlines() if not ln.strip().startswith("editor_enabled:")]
    return ("\n".join(["editor_enabled: no", *lines]) + "\n").encode("utf-8")


def verify_release_limine_conf(conf_text: str) -> None:
    """Release config control (spec rev 7 §2.9 step 4). RuntimeError on violation."""
    lines = conf_text.splitlines()
    if not lines or lines[0].strip() != "editor_enabled: no":
        raise RuntimeError("release limine.conf: first line must be 'editor_enabled: no'")
    for ln in lines:
        stripped = ln.strip()
        if stripped.startswith("editor_enabled:") and stripped != "editor_enabled: no":
            raise RuntimeError(f"release limine.conf: editor not disabled ({stripped})")
        if not stripped.startswith("cmdline:"):
            continue
        for tok in stripped[len("cmdline:"):].split():
            if tok.startswith(TEST_TOKEN_PREFIXES):
                raise RuntimeError(f"release limine.conf contains test token '{tok}'")


def release_initrd_excluded(arcname: str) -> bool:
    """True for initrd paths that must not ship in a release (spec rev 7 §2.9 step 3)."""
    name = arcname.strip("/")
    return name in RELEASE_INITRD_EXCLUDE or name == RELEASE_INITRD_EXCLUDE_DIR or \
        name.startswith(RELEASE_INITRD_EXCLUDE_DIR + "/")


def verify_release_initrd(initrd_path: Path) -> None:
    """Release initrd control: RuntimeError if any test program/script is inside."""
    with tarfile.open(initrd_path, "r") as tf:
        bad = sorted(n for n in tf.getnames() if release_initrd_excluded(n))
    if bad:
        raise RuntimeError(f"release initrd contains test files: {', '.join(bad)}")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def git_short_hash() -> str:
    git = find_tool(["git"])
    if not git:
        return "unknown"
    try:
        res = subprocess.run([git, "rev-parse", "--short", "HEAD"], cwd=str(ROOT_DIR),
                             capture_output=True, text=True, timeout=20)
    except (OSError, subprocess.SubprocessError):
        return "unknown"
    out = res.stdout.strip()
    if res.returncode != 0 or not re.fullmatch(r"[0-9a-fA-F]{4,40}", out):
        return "unknown"
    return out


def write_release_metadata(rel_dir: Path, iso: Path, kernel_elf: Path, initrd: Path,
                           models_tar: Path, third_party: Path, models: list[ModelData]) -> None:
    """SHA256SUMS and RELEASE.txt (ASCII, spec rev 8 §2.9 step 6, rev 10 §2.9: spec=10)."""
    files = [iso, kernel_elf, initrd, models_tar, third_party]
    sums = "".join(f"{sha256_file(p)}  {p.name}\n" for p in files)
    (rel_dir / "SHA256SUMS").write_bytes(sums.encode("ascii"))
    build_time = datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0)
    lines = [
        "TTOS 1.0.0",
        "kind=release",
        "spec=10",
        f"build_time={build_time.isoformat().replace('+00:00', 'Z')}",
        f"git={git_short_hash()}",
        *[f"size {p.name}={p.stat().st_size}" for p in (iso, kernel_elf, initrd)],
        *[f"model {m.name} params={m.spec.params} sha256={m.sha256_model} license=MIT" for m in models],
        f"engine llama2.c {LLAMA2C_COMMIT} license=MIT",
    ]
    (rel_dir / "RELEASE.txt").write_bytes(("\n".join(lines) + "\n").encode("ascii"))
    print(f"[TTOS] Release metadata: {rel_dir / 'SHA256SUMS'}, {rel_dir / 'RELEASE.txt'}")


def verify_iso_contains(iso: Path, data: bytes, what: str) -> None:
    """RuntimeError unless `data` is stored as one sector-aligned extent in the ISO
    (spec rev 8 §11.7: models.tar in the release ISO)."""
    iso_bytes = iso.read_bytes()
    probe = data[:SECTOR_SIZE]
    pos = iso_bytes.find(probe)
    while pos >= 0:
        if pos % SECTOR_SIZE == 0 and iso_bytes[pos:pos + len(data)] == data:
            return
        pos = iso_bytes.find(probe, pos + 1)
    raise RuntimeError(f"{iso.name}: {what} fehlt in der ISO")


def build_release(
    build_dir: Path,
    built_apps: list[tuple[str, Path, Path | None]],
    rust_lib: Path,
    smoke: bool,
    models_tar: Path,
    models: list[ModelData],
    third_party: bytes,
) -> int:
    """Release build (spec rev 8 §2.9) into <build>/release, then the smoke boot (§11.7).

    The dev kernel and ttos-1.0.iso are neither built nor touched.
    """
    rel_dir = build_dir / "release"
    rel_dir.mkdir(parents=True, exist_ok=True)

    # 2. Release kernel (-DTTOS_RELEASE=1)
    kernel_elf = build_kernel(build_dir, release=True, rust_lib=rust_lib,
                              obj_dir=rel_dir / "obj", out_elf=rel_dir / "ttos.elf")

    # 3. Release initrd without test programs (llm.elf/llm.manifest,
    #    share/THIRD_PARTY.txt and the ring-3 apps tt_monitor/tt_files/tt_code/
    #    tt_ai/tt_settings stay, spec rev 8 §2.9 no. 1, rev 9 §2.9, rev 10 §2.9) + control
    initrd = build_initrd(build_dir, built_apps, out_path=rel_dir / "initrd.tar",
                          exclude=release_initrd_excluded,
                          extra_files=[("share/THIRD_PARTY.txt", third_party)])
    verify_release_initrd(initrd)
    with tarfile.open(initrd, "r") as tf:
        names = set(tf.getnames())
    missing = [n for n in RELEASE_INITRD_REQUIRED if n not in names]
    if missing:
        raise RuntimeError(f"release initrd: {', '.join(missing)} fehlt")
    print("[TTOS] Release initrd control: no test programs inside, llm.elf, tt_monitor.elf, "
          "tt_files.elf, tt_code.elf, tt_ai.elf, tt_settings.elf and THIRD_PARTY.txt present.")

    # 4. Release limine.conf + control
    base_conf = (ROOT_DIR / "boot" / "limine.conf").read_text(encoding="utf-8")
    conf_bytes = make_release_limine_conf(base_conf)
    verify_release_limine_conf(conf_bytes.decode("utf-8"))
    (rel_dir / "limine.conf").write_bytes(conf_bytes)
    print("[TTOS] Release limine.conf control: editor off, no test tokens.")

    # 4b. models.tar (copy of <build>/models.tar) and THIRD_PARTY.txt (spec rev 8 §2.9 no. 2, 4)
    rel_models = rel_dir / "models.tar"
    shutil.copyfile(models_tar, rel_models)
    if read_models_tar_member(rel_models, f"{DEFAULT_MODEL}/model.bin") is None:
        raise RuntimeError(f"release models.tar: {DEFAULT_MODEL}/model.bin fehlt")
    rel_third_party = rel_dir / "THIRD_PARTY.txt"
    rel_third_party.write_bytes(third_party)
    verify_third_party(rel_third_party.read_bytes())
    print("[TTOS] Release models.tar and THIRD_PARTY.txt control: ok.")

    # 5. ISO with the Python ISO builder (boot/models.tar included) + control
    limine_dir, limine_cli = ensure_limine(build_dir)
    iso = rel_dir / "ttos-1.0-release.iso"
    build_iso(rel_dir, iso, kernel_elf, initrd, rel_models, limine_dir, limine_cli, conf_bytes,
              force_python=True)
    verify_iso_contains(iso, rel_models.read_bytes(), "boot/models.tar")
    print("[TTOS] Release ISO control: boot/models.tar present.")

    # 6. SHA256SUMS, RELEASE.txt
    write_release_metadata(rel_dir, iso, kernel_elf, initrd, rel_models, rel_third_party, models)

    # 7. Smoke boot
    if smoke:
        ok, reason = run_release_smoke(rel_dir, iso)
        if ok:
            print("[TTOS][PASS] release smoke")
        else:
            print(f"[TTOS][FAIL] release smoke: {reason}")
            return 1
    else:
        print("[TTOS] Release smoke skipped (--no-smoke).")

    # 8. Summary
    print(f"[TTOS] Release-ISO: {iso} ({iso.stat().st_size / (1024 * 1024):.1f} MiB)")
    return 0


# ---------------------------------------------------------------------------
# QEMU: interactive run, host harness, test runs A/B, release smoke (spec rev 7 §11)
# ---------------------------------------------------------------------------

def run_qemu_interactive(iso_path: Path, ttfs_img: Path, stealth: bool, virtio: bool = False) -> int:
    qemu = find_tool(["qemu-system-x86_64"], QEMU_DIRS)
    if not qemu:
        raise RuntimeError("qemu-system-x86_64 not found.")
    if stealth:
        print("[TTOS] Select 'Stealth / RAM-Only Privacy Mode' in the Limine boot menu.")
    nic = (f"virtio-net-pci,netdev=net0,mac={NIC_MAC_B},disable-modern=on" if virtio
           else f"e1000,netdev=net0,mac={NIC_MAC}")
    # COM1 = serial log on stdio, COM2 = TCP server for the AI host bridge,
    # E1000 (or legacy VirtIO-Net) with slirp and an inbound forward of port 8000.
    cmd = [
        qemu,
        "-M", "pc",
        "-m", "512M",
        "-cpu", QEMU_CPU,
        "-cdrom", str(iso_path),
        "-drive", f"file={ttfs_img},format=raw,if=ide,index=0",
        "-serial", "stdio",
        "-serial", f"tcp:127.0.0.1:{RUN_COM2_PORT},server=on,wait=off",
        "-netdev", f"user,id=net0,hostfwd=tcp:127.0.0.1:{RUN_HOSTFWD_PORT}-:{RUN_HOSTFWD_PORT}",
        "-device", nic,
        "-rtc", "base=localtime",
        "-vga", "std",
    ]
    print("[TTOS] KI-Bridge: python scripts/ai_bridge.py (--echo ohne Ollama)")
    run_cmd(cmd)
    return 0


def free_local_port(exclude: set[int], attempts: int = 10) -> int:
    """A currently free TCP port on 127.0.0.1 (bind to 0, close), not in `exclude`."""
    for _ in range(attempts):
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        finally:
            s.close()
        if port not in exclude:
            return port
    raise RuntimeError("no free TCP port on 127.0.0.1")


# ---------------------------------------------------------------------------
# Keyboard script of the test harness: QEMU monitor "sendkey" (spec rev 9 §11.9, rev 10 §11.9)
# ---------------------------------------------------------------------------

MONITOR_CONNECT_S = 10.0       # retry the monitor connection up to 10 s after the QEMU start
MONITOR_REPLY_TIMEOUT_S = 5.0  # wait for the next "(qemu)" prompt
MONITOR_KEY_GAP_S = 0.15       # pause after every key
KBD_EXPECTED_CPS = "e4,f6,fc,df,c4,d6,dc,20ac,a7,b0,61,31"   # selftest 46 (spec rev 9 §11.4)
VAULT_TEST_PASSWORD = "tresor-test"                           # vault of the fs selftest (run A)
VAULT_M7C_PASSWORD = "tresor-m7c"                             # new vault password of selftest 56 (run B)
TTFS_TEST_PASSWORD = "ttos"                                   # TTFS password of the test image
TTFS_M7C_PASSWORD = "ttos-m7c"                                # admintest ttfs, first change (run A normal)
TT_CODE_TYPED_TEXT = "\n# \u00e4\u00f6"                       # typed into /tmp/m7c_run.py (selftest 54)


@dataclass(frozen=True)
class KeyTrigger:
    """One trigger of the keyboard script (spec rev 10 §11.9): the `occurrence`-th
    complete serial line that contains **every** substring of `needles` sends
    `keys` once. Lines containing only some of the substrings do not count."""
    needles: tuple[str, ...]
    occurrence: int
    keys: tuple[str, ...]

    def __post_init__(self) -> None:
        needles = (self.needles,) if isinstance(self.needles, str) else tuple(self.needles)
        if not needles or any(not n for n in needles):
            raise ValueError("KeyTrigger: at least one non-empty substring required")
        if self.occurrence < 1:
            raise ValueError("KeyTrigger: occurrence starts at 1")
        if not self.keys:
            raise ValueError("KeyTrigger: no keys")
        object.__setattr__(self, "needles", needles)
        object.__setattr__(self, "keys", tuple(self.keys))

    def matches(self, line: str) -> bool:
        return all(n in line for n in self.needles)

    def find(self, lines: list[str]) -> int | None:
        """Index of the line of the `occurrence`-th match, None if not (yet) logged."""
        seen = 0
        for idx, line in enumerate(lines):
            if self.matches(line):
                seen += 1
                if seen == self.occurrence:
                    return idx
        return None

    def describe(self) -> str:
        what = " + ".join(f"'{n}'" for n in self.needles)
        return f"occurrence {self.occurrence} of {what}"


def _typed_keys(text: str) -> tuple[str, ...]:
    """QEMU keys that type `text` on the DE guest (a-z, 0-9, '-' = slash)."""
    keys: list[str] = []
    for ch in text:
        if ch == "-":
            keys.append("slash")
        elif ch.isascii() and (ch.islower() or ch.isdigit()):
            keys.append({"y": "z", "z": "y"}.get(ch, ch))   # QWERTZ swaps Y and Z
        else:
            raise ValueError(f"keyboard script: no key for {ch!r}")
    return tuple(keys)


def _password_keys(*fields: str) -> tuple[str, ...]:
    """Fields of a password popup separated by tab, confirmed with ret."""
    keys: list[str] = []
    for i, f in enumerate(fields):
        if i:
            keys.append("tab")
        keys.extend(_typed_keys(f))
    keys.append("ret")
    return tuple(keys)


# QEMU key names refer to the physical US position; the guest uses DE-QWERTZ.
KBD_KEYS_A = ("apostrophe", "semicolon", "bracket_left", "minus", "shift-apostrophe",
              "shift-semicolon", "shift-bracket_left", "alt_r-e", "shift-3", "shift-grave_accent",
              "a", "1", "ret")
# TT-Code (selftest 54): end of text, Enter, '#' (DE: backslash), space, 'ä', 'ö', Ctrl+S.
TT_CODE_KEYS = ("ctrl-end", "ret", "backslash", "spc", "apostrophe", "semicolon", "ctrl-s")
TTFS_CHANGE_KEYS_1 = _password_keys(TTFS_TEST_PASSWORD, TTFS_M7C_PASSWORD, TTFS_M7C_PASSWORD)
TTFS_CHANGE_KEYS_2 = _password_keys(TTFS_M7C_PASSWORD, TTFS_TEST_PASSWORD, TTFS_TEST_PASSWORD)
VAULT_ACCESS_KEYS = _password_keys(VAULT_TEST_PASSWORD)
VAULT_CHANGE_KEYS = _password_keys(VAULT_TEST_PASSWORD, VAULT_M7C_PASSWORD, VAULT_M7C_PASSWORD)
VAULT_UNLOCK_NEW_KEYS = _password_keys(VAULT_M7C_PASSWORD)

# Run A, normal mode (spec rev 10 §11.9 table, triggers 1-10)
RUN_A_KEY_TRIGGERS = (
    KeyTrigger(("TTOS_PROMPT_OPEN", "cap=net_raw"), 1, ("esc",)),                           # 1 nettest raw deny
    KeyTrigger(("TTOS_PROMPT_OPEN", "cap=net_raw"), 2, ("alt-e",)),                         # 2 nettest raw allow
    KeyTrigger(("TTOS_PROMPT_OPEN", "app=admintest", "cap=sys_admin"), 1, ("esc",)),        # 3 admintest deny
    KeyTrigger(("TTOS_PROMPT_OPEN", "app=admintest", "cap=sys_admin"), 2, ("alt-e",)),      # 4 admintest allow
    KeyTrigger(("TTOS_VAULT_PROMPT_OPEN", "mode=ttfs_change"), 1, TTFS_CHANGE_KEYS_1),     # 5 ttos -> ttos-m7c
    KeyTrigger(("TTOS_VAULT_PROMPT_OPEN", "mode=ttfs_change"), 2, TTFS_CHANGE_KEYS_2),     # 6 ttos-m7c -> ttos
    KeyTrigger(("[kbd] ready",), 1, KBD_KEYS_A),                                            # 7 selftest 46
    KeyTrigger(("[tt_code] ready path=/tmp/m7c_run.py",), 1, TT_CODE_KEYS),                 # 8 type + save
    KeyTrigger(("[tt_code] saved path=/tmp/m7c_run.py",), 1, ("f5",)),                      # 9 run
    KeyTrigger(("TTOS_PROMPT_OPEN", "app=python", "cap=fs_read"), 1, ("alt-e",)),           # 10 python fs_read
)
# Run A, stealth mode: triggers 1-4 and 7-10 (no password popups, spec rev 10 §11.9).
RUN_A_STEALTH_KEY_TRIGGERS = (*RUN_A_KEY_TRIGGERS[0:4], *RUN_A_KEY_TRIGGERS[6:10])
# Run B (spec rev 10 §11.9)
RUN_B_KEY_TRIGGERS = (
    KeyTrigger(("TTOS_VAULT_PROMPT_OPEN", "mode=access"), 1, VAULT_ACCESS_KEYS),            # 1 selftest 48
    KeyTrigger(("TTOS_VAULT_PROMPT_OPEN", "mode=unlock"), 1, ("esc",)),                     # 2 selftest 48
    KeyTrigger(("TTOS_VAULT_PROMPT_OPEN", "mode=vault_change"), 1, VAULT_CHANGE_KEYS),      # 3 selftest 56
    KeyTrigger(("TTOS_VAULT_PROMPT_OPEN", "mode=unlock"), 2, VAULT_UNLOCK_NEW_KEYS),        # 4 selftest 56
)


def key_triggers_for_run(run: str, stealth: bool = False) -> tuple[KeyTrigger, ...]:
    """Keyboard script of a test run (spec rev 10 §11.9)."""
    if run == "B":
        return RUN_B_KEY_TRIGGERS
    return RUN_A_STEALTH_KEY_TRIGGERS if stealth else RUN_A_KEY_TRIGGERS


# Host-side model of the guest keyboard for the consistency check of the key
# lists: QEMU key -> scancode set 1, DE-QWERTZ code points (spec rev 9 §5.14).
_QEMU_LETTER_ROWS = (("qwertyuiop", 0x10), ("asdfghjkl", 0x1E), ("zxcvbnm", 0x2C))
QEMU_KEY_SCANCODE: dict[str, int] = {
    "esc": 0x01, "1": 0x02, "2": 0x03, "3": 0x04, "4": 0x05, "5": 0x06, "6": 0x07, "7": 0x08,
    "8": 0x09, "9": 0x0A, "0": 0x0B, "minus": 0x0C, "equal": 0x0D, "bracket_left": 0x1A,
    "bracket_right": 0x1B, "ret": 0x1C, "semicolon": 0x27, "apostrophe": 0x28,
    "grave_accent": 0x29, "backslash": 0x2B, "comma": 0x33, "dot": 0x34, "slash": 0x35,
    "spc": 0x39, "tab": 0x0F, "f5": 0x3F,
    "home": 0x47, "end": 0x4F,   # QEMU sends these with the E0 prefix (extended keys)
}
# Keys without a character (special != NONE in the guest, spec rev 9 §5.14).
QEMU_SPECIAL_SCANCODES = frozenset({0x01, 0x1C, 0x0F, 0x3F, 0x47, 0x4F})
for _row, _base in _QEMU_LETTER_ROWS:
    for _i, _c in enumerate(_row):
        QEMU_KEY_SCANCODE[_c] = _base + _i
# DE-QWERTZ: scancode -> (plain, Shift, AltGr) code point, 0 = no character.
DE_KEY_CPS: dict[int, tuple[int, int, int]] = {
    0x28: (0xE4, 0xC4, 0), 0x27: (0xF6, 0xD6, 0), 0x1A: (0xFC, 0xDC, 0),
    0x0C: (0xDF, 0x3F, 0x5C), 0x29: (0x5E, 0xB0, 0), 0x0D: (0xB4, 0x60, 0),
    0x02: (0x31, 0x21, 0), 0x03: (0x32, 0x22, 0xB2), 0x04: (0x33, 0xA7, 0xB3),
    0x05: (0x34, 0x24, 0), 0x06: (0x35, 0x25, 0), 0x07: (0x36, 0x26, 0),
    0x08: (0x37, 0x2F, 0x7B), 0x09: (0x38, 0x28, 0x5B), 0x0A: (0x39, 0x29, 0x5D),
    0x0B: (0x30, 0x3D, 0x7D),
    0x35: (0x2D, 0x5F, 0), 0x39: (0x20, 0x20, 0), 0x2B: (0x23, 0x27, 0),
    0x12: (0x65, 0x45, 0x20AC), 0x32: (0x6D, 0x4D, 0xB5),
}
for _row, _base in _QEMU_LETTER_ROWS:
    for _i, _c in enumerate(_row):
        _sc = _base + _i
        if _sc in DE_KEY_CPS:
            continue
        _de = {"y": "z", "z": "y"}.get(_c, _c)          # QWERTZ swaps Y and Z
        DE_KEY_CPS[_sc] = (ord(_de), ord(_de.upper()), 0x40 if _c == "q" else 0)


def de_key_cp(qemu_key: str) -> int:
    """Code point the DE guest produces for a QEMU sendkey name; 0 = none or special."""
    parts = qemu_key.split("-")
    mods, base = set(parts[:-1]), parts[-1]
    if not mods <= {"shift", "alt", "alt_r", "ctrl"}:
        raise RuntimeError(f"keyboard script: unsupported modifier in '{qemu_key}'")
    sc = QEMU_KEY_SCANCODE.get(base)
    if sc is None:
        raise RuntimeError(f"keyboard script: unknown QEMU key '{qemu_key}'")
    if sc in QEMU_SPECIAL_SCANCODES:
        return 0                                         # Esc, Enter, Tab, F5, Home/End: special keys
    if "ctrl" in mods:
        return 0                                         # Ctrl: cp = 0 (spec rev 9 §5.14)
    plain, shifted, altgr = DE_KEY_CPS.get(sc, (0, 0, 0))
    if "alt_r" in mods:
        return altgr
    return shifted if "shift" in mods else plain


def typed_text(keys: tuple[str, ...]) -> str:
    """Host model of what a key list types (spec rev 9 §5.14): 'ret' -> newline,
    'tab' -> tab, keys without a code point (Esc, F5, Ctrl+x, ...) -> nothing."""
    out: list[str] = []
    for key in keys:
        cp = de_key_cp(key)                  # validates the key name and the modifiers
        parts = key.split("-")
        if "ctrl" in parts[:-1]:
            continue
        if parts[-1] == "ret":
            out.append("\n")
        elif parts[-1] == "tab":
            out.append("\t")
        elif cp:
            out.append(chr(cp))
    return "".join(out)


def password_fields(keys: tuple[str, ...]) -> list[str]:
    """Fields typed into a password popup: text up to the final 'ret', split at 'tab'."""
    if not keys or keys[-1] != "ret":
        raise RuntimeError("keyboard script: password keys must end with ret")
    text = typed_text(keys[:-1])
    if "\n" in text:
        raise RuntimeError("keyboard script: password keys contain ret before the end")
    return text.split("\t")


def verify_key_scripts() -> None:
    """RuntimeError if the key lists of §11.9 do not produce what the guest
    checks expect (DE layout of spec rev 9 §5.14, rev 10 §11.9)."""
    if KBD_KEYS_A[-1] != "ret":
        raise RuntimeError("keyboard script: [kbd] keys must end with ret")
    cps = ",".join(f"{de_key_cp(k):x}" for k in KBD_KEYS_A[:-1])
    if cps != KBD_EXPECTED_CPS:
        raise RuntimeError(f"keyboard script: [kbd] keys give cps={cps}, expected {KBD_EXPECTED_CPS}")
    if de_key_cp("alt-e") != ord("e"):
        raise RuntimeError("keyboard script: alt-e must report ch 'e' (popup 'Einmal erlauben')")
    if len(RUN_A_KEY_TRIGGERS) != 10 or len(RUN_A_STEALTH_KEY_TRIGGERS) != 8 or len(RUN_B_KEY_TRIGGERS) != 4:
        raise RuntimeError("keyboard script: expected 10 (run A), 8 (run A stealth) and 4 (run B) triggers")
    if any("mode=ttfs_change" in n for t in RUN_A_STEALTH_KEY_TRIGGERS for n in t.needles):
        raise RuntimeError("keyboard script: stealth run A must not contain the TTFS password triggers")
    expected_pw = (
        ("run A trigger 5", RUN_A_KEY_TRIGGERS[4].keys, [TTFS_TEST_PASSWORD, TTFS_M7C_PASSWORD, TTFS_M7C_PASSWORD]),
        ("run A trigger 6", RUN_A_KEY_TRIGGERS[5].keys, [TTFS_M7C_PASSWORD, TTFS_TEST_PASSWORD, TTFS_TEST_PASSWORD]),
        ("run B trigger 1", RUN_B_KEY_TRIGGERS[0].keys, [VAULT_TEST_PASSWORD]),
        ("run B trigger 3", RUN_B_KEY_TRIGGERS[2].keys, [VAULT_TEST_PASSWORD, VAULT_M7C_PASSWORD, VAULT_M7C_PASSWORD]),
        ("run B trigger 4", RUN_B_KEY_TRIGGERS[3].keys, [VAULT_M7C_PASSWORD]),
    )
    for what, keys, fields in expected_pw:
        got = password_fields(keys)
        if got != fields:
            raise RuntimeError(f"keyboard script: {what} types {got}, expected {fields}")
    code_keys = RUN_A_KEY_TRIGGERS[7].keys
    if code_keys[0] != "ctrl-end" or code_keys[-1] != "ctrl-s":
        raise RuntimeError("keyboard script: TT-Code keys must start with ctrl-end and end with ctrl-s")
    code_text = typed_text(code_keys)
    if code_text != TT_CODE_TYPED_TEXT:
        raise RuntimeError(f"keyboard script: TT-Code keys type {code_text!r}, expected {TT_CODE_TYPED_TEXT!r}")
    if RUN_A_KEY_TRIGGERS[8].keys != ("f5",):
        raise RuntimeError("keyboard script: run A trigger 9 must send f5")
    for idx in (1, 3, 9):
        if RUN_A_KEY_TRIGGERS[idx].keys != ("alt-e",):
            raise RuntimeError(f"keyboard script: run A trigger {idx + 1} must send alt-e")
    for idx in (0, 2):
        if RUN_A_KEY_TRIGGERS[idx].keys != ("esc",):
            raise RuntimeError(f"keyboard script: run A trigger {idx + 1} must send esc")
    if RUN_B_KEY_TRIGGERS[1].keys != ("esc",):
        raise RuntimeError("keyboard script: run B trigger 2 must send esc")
    for trig in (*RUN_A_KEY_TRIGGERS, *RUN_B_KEY_TRIGGERS):
        for key in trig.keys:
            de_key_cp(key)   # every key name must be known


def complete_lines(log_text: str) -> list[str]:
    """Serial lines terminated by a newline (a partial last line is ignored)."""
    end = log_text.rfind("\n")
    if end < 0:
        return []
    return log_text[:end].split("\n")


class MonitorKeys:
    """Keyboard script of one test run (spec rev 9 §11.9, rev 10 §11.9).

    on_log() (QEMU poll loop) detects triggers in log order, each exactly once,
    and queues them. A worker thread connects to the QEMU monitor (retries up to
    10 s), reads the greeting up to "(qemu)", then sends "sendkey <key>" per key,
    reads each reply up to "(qemu)" and waits 150 ms. close() ends the connection
    with shutdown(SHUT_WR) before closing (no unread data, CR kernel_core M7a).
    """

    def __init__(self, port: int, triggers: tuple[KeyTrigger, ...]) -> None:
        self.port = port
        self.triggers = tuple(triggers)
        self.fired = [False] * len(self.triggers)
        self.done = [False] * len(self.triggers)
        self.error = ""
        self.keys_sent = 0
        self._lock = threading.Lock()
        self._pending: list[int] = []
        self._wake = threading.Event()
        self._stop = threading.Event()
        self._sock: socket.socket | None = None
        self._thread: threading.Thread | None = None

    # ---- QEMU poll loop -------------------------------------------------------------

    def start(self) -> None:
        """Start the worker (connects to the monitor); idempotent."""
        if self._thread is None:
            self._thread = threading.Thread(target=self._worker, name="qemu-monitor-keys", daemon=True)
            self._thread.start()

    def on_log(self, log_text: str) -> None:
        self.start()   # the first call comes right after the QEMU start
        if all(self.fired):
            return
        lines = complete_lines(log_text)
        ready: list[tuple[int, int]] = []
        for i, trig in enumerate(self.triggers):
            if not self.fired[i]:
                pos = trig.find(lines)
                if pos is not None:
                    ready.append((pos, i))
        if not ready:
            return
        with self._lock:
            for _, i in sorted(ready):
                self.fired[i] = True
                self._pending.append(i)
        self._wake.set()

    # ---- worker ---------------------------------------------------------------------

    def _read_prompt(self, s: socket.socket) -> bool:
        """Read until the next "(qemu)" prompt; False on timeout or EOF."""
        buf = b""
        deadline = time.monotonic() + MONITOR_REPLY_TIMEOUT_S
        while b"(qemu)" not in buf:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                return False
            s.settimeout(min(remaining, 1.0))
            try:
                chunk = s.recv(4096)
            except socket.timeout:
                continue
            if not chunk:
                return False
            buf += chunk
        return True

    def _connect(self) -> socket.socket | None:
        deadline = time.monotonic() + MONITOR_CONNECT_S
        last = "no attempt"
        while not self._stop.is_set() and time.monotonic() < deadline:
            try:
                s = socket.create_connection(("127.0.0.1", self.port), timeout=1.0)
            except OSError as exc:
                last = str(exc) or exc.__class__.__name__
                time.sleep(0.25)
                continue
            try:
                if self._read_prompt(s):
                    return s
                last = "no (qemu) greeting"
            except OSError as exc:
                last = str(exc) or exc.__class__.__name__
            s.close()
        if not self._stop.is_set():
            self.error = f"no connection to 127.0.0.1:{self.port} within {MONITOR_CONNECT_S:.0f} s ({last})"
        return None

    def _worker(self) -> None:
        s = self._connect()
        if s is None:
            return
        self._sock = s
        while not self._stop.is_set():
            with self._lock:
                idx = self._pending.pop(0) if self._pending else None
                if idx is None:
                    self._wake.clear()
            if idx is None:
                self._wake.wait(0.25)
                continue
            try:
                for key in self.triggers[idx].keys:
                    s.sendall(f"sendkey {key}\n".encode("ascii"))
                    if not self._read_prompt(s):
                        raise OSError(f"no (qemu) prompt after 'sendkey {key}'")
                    self.keys_sent += 1
                    time.sleep(MONITOR_KEY_GAP_S)
            except OSError as exc:
                self.error = f"trigger {idx + 1}: {exc}"
                return
            self.done[idx] = True

    # ---- teardown and result --------------------------------------------------------

    def close(self) -> None:
        self._stop.set()
        self._wake.set()
        if self._thread is not None:
            self._thread.join(MONITOR_CONNECT_S + MONITOR_REPLY_TIMEOUT_S + 2.0)
        s = self._sock
        self._sock = None
        if s is not None:
            try:
                s.shutdown(socket.SHUT_WR)
            except OSError:
                pass
            try:
                s.close()
            except OSError:
                pass

    def result(self) -> tuple[bool, str]:
        """(passed, result line of spec rev 9 §11.9); call after close()."""
        if self.error:
            return False, f"[TTOS][FAIL] monitor: {self.error}"
        for i in range(len(self.triggers)):
            if not (self.fired[i] and self.done[i]):
                return False, f"[TTOS][FAIL] keys: trigger {i + 1} not fired"
        return True, f"[TTOS][PASS] keys: {len(self.triggers)} triggers fired"


class HostHarness:
    """Host services of the test runs (spec rev 8 §11.2), all bound to 127.0.0.1.

    - TCP echo on echo_port: sends "TTOS-ECHO 1\\n" after accept, then mirrors every
      byte, closes after 10 s idle, connections in parallel, counts connections.
    - UDP echo on the same echo_port: returns every datagram unchanged, counts.
    - Run A normal only: AI bridge mock on ai_port (COM2 of QEMU,
      ttai_host.BridgeSession in echo mode, model "ttos-test", counts Q requests).
      Stealth run A has no COM2 and no AI mock (ai=0).
    - Run A (normal and stealth): the inbound probe:
      after TTOS_NET_PROBE_IN port=7777 up to 3 TCP connects (1 s apart, 1 s
      timeout) to 127.0.0.1:<in_port> -> guest 7777. Failures are expected.
    - Run B only: probe 2: after TTOS_NET_PROBE_IN port=7778 up to 5 attempts
      (1 s apart) while "[nettest] persist ok" is not logged yet: connect to
      127.0.0.1:<in_port2> (3 s timeout) -> 10.0.2.16:7778, send "probe\\n",
      keep the connection open for 3 s, close.
    - Runs A and B (spec rev 9 §11.2, §11.9): QEMU monitor on mon_port and the
      keyboard script (MonitorKeys) with the triggers of the run.
    """

    PORT_ATTEMPTS = 10

    def __init__(self, run: str = "A", stealth: bool = False) -> None:
        if run not in ("A", "B"):
            raise RuntimeError(f"unknown test run: {run}")
        if run == "B" and stealth:
            raise RuntimeError("test run B has no stealth variant")
        self.run = run
        self.stealth = stealth
        self.with_ai = run == "A" and not stealth
        self.ttai_host = _import_script("ttai_host") if self.with_ai else None
        self.stop_event = threading.Event()
        self.lock = threading.Lock()
        self.echo_port = 0
        self.ai_port = 0
        self.in_port = 0
        self.in_port2 = 0
        self.mon_port = 0
        self.keys: MonitorKeys | None = None
        self.tcp_connections = 0
        self.udp_datagrams = 0
        self.probe_done = False
        self.probe_attempts = 0
        self.probe2_done = False
        self.probe2_attempts = 0
        self.latest_log = ""
        self.sessions: list = []
        self.threads: list[threading.Thread] = []
        self.conn_sockets: list[socket.socket] = []
        self._tcp_srv: socket.socket | None = None
        self._udp_srv: socket.socket | None = None
        self._ai_srv: socket.socket | None = None
        self._probe_thread: threading.Thread | None = None
        self._probe2_thread: threading.Thread | None = None

    # ---- setup ---------------------------------------------------------------------

    def choose_ports(self) -> None:
        """echo_port: TCP and UDP bound with the same number (max. 10 attempts);
        run A: in_port and, in normal mode, ai_port (listening socket of the AI
        mock, kept open so QEMU can connect); run B: in_port2 (free ports for the
        hostfwd rule)."""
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

        if self.run == "A":
            if self.with_ai:
                ai = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                ai.bind(("127.0.0.1", 0))
                self._ai_srv = ai
                self.ai_port = ai.getsockname()[1]
            self.in_port = free_local_port({self.echo_port, self.ai_port}, self.PORT_ATTEMPTS)
            used = {self.echo_port, self.ai_port, self.in_port}
        else:
            self.in_port2 = free_local_port({self.echo_port}, self.PORT_ATTEMPTS)
            used = {self.echo_port, self.in_port2}
        # QEMU monitor for the keyboard script (spec rev 9 §11.2, §11.9)
        self.mon_port = free_local_port(used, self.PORT_ATTEMPTS)
        self.keys = MonitorKeys(self.mon_port, key_triggers_for_run(self.run, self.stealth))

    def start(self) -> None:
        """Start all services; they are ready when this returns."""
        if self._tcp_srv is None or self._udp_srv is None or (self.with_ai and self._ai_srv is None):
            raise RuntimeError("host harness: choose_ports() must run before start()")
        self._tcp_srv.listen(8)
        self._tcp_srv.settimeout(0.5)
        self._udp_srv.settimeout(0.5)
        services = [(self._tcp_accept_loop, "echo-tcp"), (self._udp_loop, "echo-udp")]
        if self.with_ai and self._ai_srv is not None:
            self._ai_srv.listen(2)
            self._ai_srv.settimeout(0.5)
            services.append((self._ai_accept_loop, "ai-mock"))
        for target, name in services:
            self._spawn(target, name)
        if self.with_ai:
            print(f"[TTOS] Host harness A: echo_port={self.echo_port} (tcp+udp) ai_port={self.ai_port} "
                  f"in_port={self.in_port} -> guest :{TEST_INBOUND_GUEST_PORT} mon_port={self.mon_port}")
        elif self.run == "A":
            print(f"[TTOS] Host harness A (stealth, no COM2/AI mock): echo_port={self.echo_port} "
                  f"(tcp+udp) in_port={self.in_port} -> guest :{TEST_INBOUND_GUEST_PORT} "
                  f"mon_port={self.mon_port}")
        else:
            print(f"[TTOS] Host harness B: echo_port={self.echo_port} (tcp+udp) "
                  f"in_port2={self.in_port2} -> {STATIC_IP_GUEST}:{TEST_PERSIST_GUEST_PORT} "
                  f"mon_port={self.mon_port}")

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
        if not self.with_ai:
            return 0
        with self.lock:
            return sum(s.questions for s in self.sessions)

    # ---- log hook (called by the QEMU log loop every 250 ms) ----------------------------

    def on_log(self, log_text: str) -> None:
        with self.lock:
            self.latest_log = log_text
        if self.keys is not None:
            self.keys.on_log(log_text)
        if self.run == "A" and PROBE_MARKER in log_text:
            self.trigger_probe()
        if self.run == "B" and PROBE2_MARKER in log_text:
            self.trigger_probe2()

    # ---- inbound probe (run A) -------------------------------------------------------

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

    # ---- probe 2: persistent firewall rule (run B) -----------------------------------------

    def trigger_probe2(self) -> None:
        """Start the probe-2 thread once."""
        if self._probe2_thread is None:
            self._probe2_thread = self._spawn(self._probe2, "inbound-probe2")

    def _persist_ok_logged(self) -> bool:
        with self.lock:
            return PERSIST_OK_LINE in self.latest_log

    def _probe2(self) -> None:
        for attempt in range(5):
            if self.stop_event.is_set() or self._persist_ok_logged():
                return
            if attempt > 0:
                time.sleep(1.0)
                if self._persist_ok_logged():
                    return
            try:
                with socket.create_connection(("127.0.0.1", self.in_port2), timeout=3.0) as s:
                    s.sendall(b"probe\n")
                    # keep the connection open for 3 s so the guest can recv()
                    self.stop_event.wait(3.0)
            except OSError:
                pass
            with self.lock:
                self.probe2_attempts += 1
                self.probe2_done = True

    def wait_probes(self, timeout: float) -> None:
        for t in (self._probe_thread, self._probe2_thread):
            if t is not None:
                t.join(timeout)

    # ---- teardown ---------------------------------------------------------------------------

    def close(self) -> None:
        """Close every service and connection (also after errors)."""
        self.stop_event.set()
        if self.keys is not None:
            self.keys.close()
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


@dataclass
class QemuResult:
    log_text: str
    status: str            # "poweroff" | "panic" | "timeout" | "no_poweroff" | "early_exit"
    exit_code: int | None  # QEMU exit code if it ended by itself
    poweroff_s: float      # seconds from the trigger to the QEMU exit
    trigger_seen: bool


def read_serial_log(serial_log: Path) -> str:
    if not serial_log.exists():
        return ""
    try:
        return serial_log.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""


def run_qemu_session(
    cmd: list[str],
    serial_log: Path,
    total_timeout: float,
    trigger_markers: tuple[str, ...],
    on_log=None,
) -> QemuResult:
    """Run one headless QEMU boot with the stop logic of spec rev 7 §11.2.

    - TTOS_PANIC: QEMU is killed at once (status "panic").
    - After a trigger (a marker in `trigger_markers`, or on_log(log) returning
      True) QEMU is NOT stopped: the harness waits up to 45 s for QEMU to end
      by itself (ACPI power-off). Otherwise it is killed ("no_poweroff").
    - Without a trigger the total timeout applies ("timeout"); a QEMU exit
      before the trigger is "early_exit".
    The serial log is polled every 250 ms; on_log(log_text) runs on each poll.
    """
    print(f"[TTOS]   {' '.join(cmd)}")
    proc = subprocess.Popen(cmd, cwd=str(ROOT_DIR))
    start = time.monotonic()
    trigger_at: float | None = None
    status = "timeout"
    exit_code: int | None = None
    log_text = ""
    try:
        while True:
            log_text = read_serial_log(serial_log)
            fired = False
            if on_log is not None:
                fired = bool(on_log(log_text))
            if "TTOS_PANIC" in log_text:
                status = "panic"
                break
            if trigger_at is None and (fired or any(m in log_text for m in trigger_markers)):
                trigger_at = time.monotonic()
            rc = proc.poll()
            if rc is not None:
                time.sleep(0.3)
                log_text = read_serial_log(serial_log)
                exit_code = rc
                # The guest may log the trigger and power off between two polls.
                if trigger_at is None and any(m in log_text for m in trigger_markers):
                    trigger_at = time.monotonic()
                status = "poweroff" if trigger_at is not None else "early_exit"
                break
            now = time.monotonic()
            if trigger_at is not None:
                if now - trigger_at > ACPI_POWEROFF_WAIT_S:
                    status = "no_poweroff"
                    break
            elif now - start > total_timeout:
                status = "timeout"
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
            log_text = read_serial_log(serial_log) or log_text
    end = time.monotonic()
    poweroff_s = (end - trigger_at) if (trigger_at is not None and status == "poweroff") else 0.0
    return QemuResult(log_text, status, exit_code, poweroff_s, trigger_at is not None)


def report_session(res: QemuResult, label: str, total_timeout: float) -> bool:
    """Print the stop-logic verdict of one QEMU run; False = FAIL."""
    if res.status == "panic":
        print(f"[TTOS][FAIL] {label}: TTOS_PANIC in serial log")
        return False
    if res.status == "timeout":
        print(f"[TTOS][FAIL] {label}: QEMU test timed out after {total_timeout:.0f} s")
        return False
    if res.status == "early_exit":
        print(f"[TTOS][FAIL] {label}: QEMU ended before the test finished (exit={res.exit_code})")
        return False
    if res.status == "no_poweroff":
        print("[TTOS][FAIL] acpi shutdown: QEMU did not power off")
        return False
    if res.exit_code != 0:
        print(f"[TTOS][FAIL] acpi shutdown: qemu exit={res.exit_code}")
        return False
    print(f"[TTOS][PASS] acpi shutdown: qemu exit=0 after {res.poweroff_s:.1f}s")
    return True


def check_forbidden(log_text: str, forbidden: list[str]) -> str | None:
    for bad in forbidden:
        if bad in log_text:
            return f"Forbidden marker found in serial log: {bad}"
    if re.search(r"mathtest[^\r\n]*FAIL", log_text):
        return "Forbidden mathtest FAIL found in serial log"
    return None


def check_markers_in_order(log_text: str, markers: list[str]) -> str | None:
    cursor = 0
    for marker in markers:
        idx = log_text.find(marker, cursor)
        if idx < 0:
            if marker in log_text:
                return f"Marker appeared out of order: {marker}"
            return f"Missing required marker: {marker}"
        cursor = idx + len(marker)
    return None


def check_lines_present(segment: str, lines: list[str], where: str) -> str | None:
    for req in lines:
        if req not in segment:
            return f"Missing mandatory line {where}: {req}"
    return None


# ---- local LLM: host reference and guest check (spec rev 8 §11.2, §11.8) ------------

LLM_REF_PROMPT = "Once upon a time"
LLM_REF_TOKENS = 60
LLM_STREAM_RE = re.compile(r"\[llm-stream\] chunks=(\d+) bytes=(\d+) match=([01])")
LLM_IDS_RE = re.compile(r"\[llm\] ids=([0-9,]*)")
LLM_TEXT_RE = re.compile(r'\[llm\] text="((?:[^"\\\r\n]|\\.)*)"')


def run_llm_reference(models_tar: Path):
    """Reference check before the first QEMU run (spec rev 8 §11.2): llm_ref.py
    with stories260K/model.bin and tokenizer.bin from <build>/models.tar, prompt
    "Once upon a time", temperature 0, 60 tokens, compared with §11.8.
    Returns the RefResult or None (FAIL already printed)."""
    llm_ref = _import_script("llm_ref")
    model = read_models_tar_member(models_tar, f"{DEFAULT_MODEL}/model.bin")
    tok = read_models_tar_member(models_tar, f"{DEFAULT_MODEL}/tokenizer.bin")
    if model is None or tok is None:
        print(f"[TTOS][FAIL] llm reference: {DEFAULT_MODEL}/model.bin or tokenizer.bin missing in {models_tar}")
        return None
    try:
        res = llm_ref.generate_from_bytes(model, tok, LLM_REF_PROMPT, LLM_REF_TOKENS)
    except (ValueError, IndexError, struct.error) as exc:
        print(f"[TTOS][FAIL] llm reference: {exc}")
        return None
    reason = llm_ref.compare_with_reference(res)
    if reason is not None:
        print(f"[TTOS][FAIL] llm reference: {reason}")
        return None
    digest = hashlib.sha256(res.text).hexdigest()
    print(f"[TTOS][PASS] llm reference: tokens={len(res.ids)} bytes={len(res.text)} sha256={digest[:8]}... "
          f"min_margin={res.min_margin:.4f}")
    return res


def check_llm_guest(log_text: str, ref) -> str | None:
    """Guest LLM check of run A (spec rev 8 §11.2). Returns None or the reason;
    on success prints the PASS line."""
    llm_ref = _import_script("llm_ref")
    m = LLM_IDS_RE.search(log_text)
    if m is None:
        return "[llm] ids= missing"
    try:
        guest_ids = [int(x) for x in m.group(1).split(",") if x]
    except ValueError:
        return "[llm] ids= malformed"
    # Compare up to the first step whose reference margin is < 1e-3 (the
    # pinned case has min_margin 0.0711, so the whole sequence is compared).
    safe = len(ref.ids)
    for i, margin in enumerate(ref.margins):
        if margin < llm_ref.MARGIN_SAFE:
            safe = i
            break
    if safe == len(ref.ids):
        if guest_ids != ref.ids:
            first = next((i for i, (a, b) in enumerate(zip(guest_ids, ref.ids)) if a != b),
                         min(len(guest_ids), len(ref.ids)))
            return f"ids differ from the reference at step {first} (guest {len(guest_ids)} ids)"
    elif guest_ids[:safe] != ref.ids[:safe]:
        return f"ids differ from the reference before step {safe}"
    t = LLM_TEXT_RE.search(log_text)
    if t is None:
        return '[llm] text="..." missing'
    try:
        guest_text = llm_ref.unescape_text(t.group(1))
    except ValueError as exc:
        return f"[llm] text malformed: {exc}"
    if safe == len(ref.ids) and guest_text != ref.text:
        return f"text differs from the reference ({len(guest_text)} bytes, expected {len(ref.text)})"
    st = LLM_STREAM_RE.search(log_text)
    if st is None:
        return "[llm-stream] chunks=<n> bytes=<b> match=<m> missing"
    chunks, nbytes, match = int(st.group(1)), int(st.group(2)), st.group(3)
    if nbytes != len(ref.text) or match != "1":
        return f"[llm-stream] bytes={nbytes} match={match} (expected bytes={len(ref.text)} match=1)"
    if chunks < 2:
        return f"[llm-stream] chunks={chunks} < 2"
    print(f"[TTOS][PASS] llm guest: cli+stream match reference (chunks={chunks})")
    return None


TT_AI_ANSWER_PREFIX = "[tt_ai] answer "
TT_AI_ANSWER_RE = re.compile(r"\[tt_ai\] answer route=(\S+) chunks=(\d+) bytes=(\d+) fnv=([0-9a-f]{8})(?:\s|$)")
TT_AI_STREAM_BYTES = 164        # length of the reference text (spec rev 8 §11.8, rev 10 §11.2)


def fnv1a32(data: bytes) -> int:
    """FNV-1a-32 (spec rev 10 §7.29 no. 6): h = 0x811c9dc5; per byte h ^= b, h *= 0x01000193."""
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def check_tt_ai_stream(log_text: str, ref_text: bytes) -> str | None:
    """Host check "TT-AI stream" of run A (spec rev 10 §11.2): the first line with
    "[tt_ai] answer " must report route=local, bytes=164 (= len(ref_text)), the
    FNV-1a-32 of the reference bytes and chunks >= 2. Returns None (PASS line
    printed) or the reason."""
    line = next((ln for ln in log_text.split("\n") if TT_AI_ANSWER_PREFIX in ln), None)
    if line is None:
        return "[tt_ai] answer line missing"
    tail = line[line.index(TT_AI_ANSWER_PREFIX):].rstrip("\r")
    if tail.startswith(TT_AI_ANSWER_PREFIX + "error="):
        return tail[len(TT_AI_ANSWER_PREFIX):].strip()
    m = TT_AI_ANSWER_RE.match(tail)
    if m is None:
        return f"malformed line: {tail.strip()}"
    route, chunks, nbytes, fnv = m.group(1), int(m.group(2)), int(m.group(3)), m.group(4)
    if len(ref_text) != TT_AI_STREAM_BYTES:
        return f"reference text has {len(ref_text)} bytes, expected {TT_AI_STREAM_BYTES}"
    expected_fnv = f"{fnv1a32(ref_text):08x}"
    if route != "local":
        return f"route={route} (expected local)"
    if nbytes != len(ref_text):
        return f"bytes={nbytes} (expected {len(ref_text)})"
    if fnv != expected_fnv:
        return f"fnv={fnv} (expected {expected_fnv})"
    if chunks < 2:
        return f"chunks={chunks} < 2"
    print(f"[TTOS][PASS] tt_ai stream: bytes={nbytes} fnv={fnv} chunks={chunks}")
    return None


def run_a_markers(stealth: bool) -> list[str]:
    """Run A marker order (spec rev 8 §11.3), including the seed line
    TTOS_AI_ROUTE ... persist=1 between TTOS_USER_OK and TTOS_SBDB_SAVE."""
    markers = [
        "TTOS_BUILD kind=dev",
        "TTOS_CPU nx=1 smep=1 smap=1",
        "TTOS_INITRD_OK files=",
        "TTOS_MODELS_OK files=",
    ]
    if stealth:
        markers.append("TTOS_TTFS_OK mode=stealth disk=0 unlocked=1")
    else:
        markers.append("TTOS_TTFS_FORMAT reason=empty")
        markers.append("TTOS_TTFS_OK mode=normal disk=1 unlocked=0")
    markers += [
        "TTOS_SANDBOX_OK",
        "TTOS_CRYPTO_OK sha256=ok blake3=ok chacha20=ok",
        "TTOS_ACPI_OK",
        f"TTOS_NET_OK nic=e1000 mac={NIC_MAC}",
    ]
    if stealth:
        markers += ["TTOS_COM2_NONE", "TTOS_AI_ROUTE route=local source=default"]
    else:
        markers += ["TTOS_COM2_OK", "TTOS_AI_ROUTE route=host source=default"]
    if not stealth:
        markers.append("TTOS_TTFS_UNLOCK ok source=test")
    markers += [
        "TTOS_SBDB_LOAD none",
        "TTOS_FPU_OK mode=fxsave",
        "TTOS_SCHED_OK",
        "TTOS_WM_OK",
        "TTOS_BOOT_OK",
        "TTOS_PROC_SPAWN pid=1 name=selftest",
        "TTOS_USER_OK",
        RUN_A_SEED_LINE,
        "TTOS_SBDB_SAVE ok grants=2 rules=1",
        "TTOS_VAULT_TEST phase=1 ok",
        "TTOS_SHUTDOWN action=poweroff reason=selftest",
        "TTOS_RUST_WIPE ok",
        "TTOS_ZERO_TRACE ok",
        "TTOS_POWEROFF method=acpi",
    ]
    return markers


RUN_A_SEED_LINE = "TTOS_AI_ROUTE route=local source=user persist=1"   # after TTOS_USER_OK

# Lines of run A that only the normal mode (COM2 + AI mock, aitest=1) produces.
RUN_A_NORMAL_ONLY = (f"TTOS_AI_BRIDGE state=connected model={TEST_AI_MODEL}", "[selftest] 33 ai_bridge ok")

RUN_A_MANDATORY = [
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
    # M7a
    "TTOS_DESKTOP_READY",
    "[selftest] 35 clipboard ok",
    "[selftest] 36 net_static skip",
    "[selftest] 37 sbdb_persist skip",
    "[py] 17 clipboard ok",
    "[js] 19 clipboard ok",
    # M6b (spec rev 8 §11.3, both modes; [llm-stream] is checked by check_llm_guest)
    "[selftest] 38 llm_cli ok",
    "[selftest] 39 ai_local_stream ok",
    "[selftest] 40 ai_route ok",
    "[llm] model=stories260K dim=64 layers=5 heads=8 kv_heads=4 vocab=512 seq=512",
    "[llm] tokens=60 bytes=164",
    "[llm] selftest ok",
    "[llm-stream] chunks=",
    "TTOS_LLM_SERVICE start pid=",
    "TTOS_LLM_READY model=stories260K",
    "TTOS_AI_LOCAL done id=",
    # M7b (spec rev 9 §11.3, both modes)
    "[selftest] 41 sys_m7b ok",
    "[selftest] 42 tt_ui_ext ok",
    "[selftest] 43 net_poll ok",
    "[selftest] 44 net_raw ok",
    "[selftest] 45 js_async ok",
    "[selftest] 46 utf8_input ok",
    "[selftest] 47 ring3_apps ok",
    "[selftest] 48 vault_popup skip",
    "[nettest] poll ok",
    "[nettest] raw deny ok",
    "[nettest] raw capture ok",
    "[nettest] raw scan ok",
    "[nettest] raw allow ok",
    "cap=net_raw result=deny",
    "cap=net_raw result=allow",
    "TTOS_PROMPT_OPEN id=",
    "JS_ASYNC_OK",
    f"[kbd] cps={KBD_EXPECTED_CPS}",
    "[kbd] utf8=ok",
    "TTOS_APP_OPEN id=monitor pid=",
    "TTOS_APP_WINDOW id=monitor pid=",
    "TTOS_APP_OPEN id=files pid=",
    "TTOS_APP_WINDOW id=files pid=",
    "[tt_monitor] ready",
    "[tt_files] ready path=/share",
    "app=tt_files caps=0x66e",
    "app=tt_monitor caps=0x442",
    # M7c (spec rev 10 §11.3, both modes)
    "[selftest] 49 sys_m7c ok",
    "[selftest] 50 tt_ui_editor ok",
    "[selftest] 51 ui_ext ok",
    "[selftest] 52 admin ok",
    "[selftest] 53 tt_ai_stream ok",
    "[selftest] 54 tt_code ok",
    "[selftest] 55 tt_settings ok",
    "[selftest] 56 vault_passwd skip",
    "[admintest] deny ok",
    "[admintest] allow ok",
    "[admintest] ttfs ok",
    "cap=sys_admin result=deny",
    "cap=sys_admin result=allow",
    "cap=fs_read result=allow",
    "TTOS_CONFIG theme=dark by=",
    "TTOS_CONFIG kbd=us by=",
    "TTOS_NET_KILLSWITCH on=0 by=",
    "TTOS_SB_REVOKE pid=",
    "[pyui] ok",
    "[jsui] ok",
    "[jsui] run_async ok",
    "TTOS_APP_OPEN id=ai pid=",
    "TTOS_APP_WINDOW id=ai pid=",
    "[tt_ai] ready",
    "[tt_ai] answer route=local",
    "app=tt_ai caps=0x64e",
    "TTOS_APP_OPEN id=code pid=",
    "TTOS_APP_WINDOW id=code pid=",
    "[tt_code] ready path=/tmp/m7c_run.py",
    "[tt_code] saved path=/tmp/m7c_run.py",
    "[tt_code] run path=/tmp/m7c_run.py",
    "[m7c] run ok",
    "app=tt_code caps=0x24e",
    "TTOS_APP_OPEN id=settings pid=",
    "TTOS_APP_WINDOW id=settings pid=",
    "[tt_settings] ready tab=Darstellung",
    "[tt_settings] tab=KI",
    "app=tt_settings caps=0x442",
]
RUN_A_MANDATORY_NORMAL = [
    # source=user, not default: selftest 52 (`admintest allow`, SET_AI_ROUTE(g.ai_route),
    # spec rev 10 §11.4) runs before 40 and sets the same route explicitly. The default
    # choice at boot stays covered by the marker "TTOS_AI_ROUTE route=host source=default".
    "[ai-route] route=host source=user stealth=0",
    # M7c (spec rev 10 §11.3, normal mode only)
    "[admintest] ttfs ok changed=2",
    "mode=ttfs_change result=allow tries=1",
    "TTOS_CONFIG ttfs_password by=",
]
RUN_A_MANDATORY_STEALTH = [
    "[selftest] 33 ai_bridge skip",
    "[ai-route] route=local source=user stealth=1",   # see RUN_A_MANDATORY_NORMAL (admintest allow)
    "[ai-route] default=ok",
    "[ai-route] ask=ok",
    # M7c (spec rev 10 §11.3, stealth mode only)
    "[admintest] ttfs ok stealth",
]
RUN_A_MANDATORY_AFTER_OK = ["TTOS_WM_PERF frames="]


def run_a_mandatory(stealth: bool) -> list[str]:
    """Mandatory lines of run A before TTOS_USER_OK (spec rev 8 §11.3, rev 9 §11.3, rev 10 §11.3)."""
    if stealth:
        return [ln for ln in RUN_A_MANDATORY if ln not in RUN_A_NORMAL_ONLY] + RUN_A_MANDATORY_STEALTH
    return [*RUN_A_MANDATORY, *RUN_A_MANDATORY_NORMAL]

RUN_B_MARKERS = [
    "TTOS_BUILD kind=dev",
    "TTOS_CPU nx=1 smep=1 smap=1",
    "TTOS_INITRD_OK files=",
    "TTOS_MODELS_OK files=",
    "TTOS_TTFS_OK mode=normal disk=1 unlocked=0",
    "TTOS_SANDBOX_OK",
    "TTOS_CRYPTO_OK",
    "TTOS_ACPI_OK",
    f"TTOS_NET_OK nic=virtio mac={NIC_MAC_B}",
    "TTOS_NET_STATIC ip=10.0.2.16/24 gw=10.0.2.2 dns=10.0.2.3",
    "TTOS_AI_ROUTE route=local source=default",
    "TTOS_TTFS_UNLOCK ok source=test",
    "TTOS_SBDB_LOAD ok grants=2 rules=1 netcfg=0",
    "TTOS_VAULT_TEST phase=2 ok",
    "TTOS_FPU_OK",
    "TTOS_SCHED_OK",
    "TTOS_WM_OK",
    "TTOS_BOOT_OK",
    "TTOS_PROC_SPAWN pid=1 name=selftest",
    "TTOS_USER_OK",
    "TTOS_SHUTDOWN action=poweroff reason=selftest",
    "TTOS_ZERO_TRACE ok",
    "TTOS_POWEROFF method=acpi",
]
RUN_B_MANDATORY = [
    "TTOS_SBDB_APPLY app=selftest allow=0x24 deny=0x8",
    "TTOS_SBDB_APPLY app=nettest allow=0x80 deny=0x0",
    "[nettest] static ok",
    "[nettest] persist ok",
    "[selftest] 36 net_static ok",
    "[selftest] 37 sbdb_persist ok",
    # M6b (spec rev 8 §11.3)
    "TTOS_AI_ROUTE route=local source=db",
    "[selftest] 38 llm_cli skip",
    "[selftest] 39 ai_local_stream skip",
    "[selftest] 40 ai_route ok",
    "[ai-route] route=local source=db stealth=0",
    "[ai-route] default=ok",
    "[ai-route] ask=ok",
    "TTOS_LLM_READY model=stories260K",
    # M7b (spec rev 9 §11.3)
    "[selftest] 41 sys_m7b skip",
    "[selftest] 42 tt_ui_ext skip",
    "[selftest] 43 net_poll skip",
    "[selftest] 44 net_raw skip",
    "[selftest] 45 js_async skip",
    "[selftest] 46 utf8_input skip",
    "[selftest] 47 ring3_apps skip",
    "[selftest] 48 vault_popup ok",
    "TTOS_VAULT_PROMPT_OPEN id=",
    "app=selftest mode=access result=allow tries=1",
    "app=selftest mode=unlock result=deny tries=0",
    # M7c (spec rev 10 §11.3)
    "[selftest] 49 sys_m7c skip",
    "[selftest] 50 tt_ui_editor skip",
    "[selftest] 51 ui_ext skip",
    "[selftest] 52 admin skip",
    "[selftest] 53 tt_ai_stream skip",
    "[selftest] 54 tt_code skip",
    "[selftest] 55 tt_settings skip",
    "[selftest] 56 vault_passwd ok",
    "app=selftest mode=vault_change result=allow tries=1",
    "TTOS_CONFIG vault_password by=",
]

# Forbidden in every test run (rev 5 - rev 10 §11.3); TTOS_COM2_NONE is added for
# normal run A only (run B and stealth run A have no COM2 server).
FORBIDDEN_ALL = [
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
    "PY_NET_FAIL",
    "JS_NET_FAIL",
    "[nettest] FAIL",
    "TTOS_POWEROFF_FAIL",
    "TTOS_POWEROFF method=fallback",
    "TTOS_ACPI_NONE",
    "TTOS_TESTTOKEN",
    "TTOS_SBDB_CORRUPT",
    "TTOS_SBDB_SAVE fail",
    "TTOS_SBDB_LOAD fail",
    "TTOS_VAULT_TEST phase=1 FAIL",
    "TTOS_VAULT_TEST phase=2 FAIL",
    "TTOS_TTFS_UNLOCK fail",
    # M6b
    "TTOS_MODELS_NONE",
    "TTOS_MODELS_BAD",
    "[llm] selftest FAIL",
    "TTOS_LLM_SERVICE fail",
    "TTOS_LLM_SERVICE timeout",
    "TTOS_AI_LOCAL fail",
    # M7b (spec rev 9 §11.3)
    "TTOS_APP_FAIL",
    "JS_ASYNC_FAIL",
    "[kbd] FAIL",
    "[nettest] raw FAIL",
    "[tt_files] FAIL",
    "[tt_monitor] FAIL",
    "result=timeout tries=",
    # M7c (spec rev 10 §11.3). Allowed: TTOS_PROC_EXIT pid=<n> code=-9 of the tt_* apps
    # and python at shutdown, TTOS_APP_EXIT id= (no check matches them).
    "[tt_code] FAIL",
    "[tt_ai] FAIL",
    "[tt_ai] answer error=",
    "[tt_settings] FAIL",
    "[admintest] FAIL",
    "[pyui] FAIL",
    "[jsui] FAIL",
    "TTOS_HANDOFF_FAIL",
]
FORBIDDEN_A = [*FORBIDDEN_ALL, "TTOS_COM2_NONE"]
FORBIDDEN_A_STEALTH = [*FORBIDDEN_ALL, "TTOS_COM2_OK", "TTOS_AI_BRIDGE state=connected"]
FORBIDDEN_B = [
    *FORBIDDEN_ALL,
    "TTOS_TTFS_FORMAT",
    "TTOS_PROC_PREGRANT",
    "TTOS_PROC_SYSGRANT",     # no ring-3 app starts in run B (spec rev 9 §11.3, rev 10 §11.3)
    "TTOS_PROMPT ",           # vault/password popups log TTOS_VAULT_PROMPT... (allowed)
    "TTOS_NET_DHCP ip=",
    "TTOS_SBDB_STALE",
]

RELEASE_SMOKE_MARKERS = [
    "TTOS_BUILD kind=release",
    "TTOS_CPU",
    "TTOS_INITRD_OK",
    "TTOS_MODELS_OK",
    "TTOS_TTFS_FORMAT reason=empty",
    "TTOS_TTFS_OK mode=normal disk=1 unlocked=0",
    "TTOS_SANDBOX_OK",
    "TTOS_CRYPTO_OK",
    "TTOS_ACPI_OK",
    "TTOS_NET_OK nic=e1000",
    "TTOS_AI_ROUTE route=local source=default",
    "TTOS_FPU_OK",
    "TTOS_SCHED_OK",
    "TTOS_WM_OK",
    "TTOS_BOOT_OK",
    "TTOS_DESKTOP_READY",
    "TTOS_SHUTDOWN action=poweroff reason=button",
    "TTOS_ZERO_TRACE ok",
    "TTOS_POWEROFF method=acpi",
]
RELEASE_SMOKE_FORBIDDEN = [
    "selftest",
    "TTOS_PROC_SPAWN",
    "TTOS_PROC_PREGRANT",
    "TTOS_TESTTOKEN",
    "TTOS_TTFS_UNLOCK",
    "TTOS_USER_",
    "TTOS_PANIC",
    "CPU EXCEPTION",
    "TTOS_POWEROFF_FAIL",
    "TTOS_POWEROFF method=fallback",
    "TTOS_MODELS_NONE",
    "TTOS_MODELS_BAD",
]


def print_serial_log(title: str, log_text: str) -> None:
    print(f"[TTOS] --- Serial Log {title} ---")
    print(log_text.rstrip())
    print(f"[TTOS] --- End Serial Log {title} ---")


def qemu_test_cmd(qemu: str, iso: Path, img: Path, serial_log: Path, run: str,
                  harness: HostHarness) -> list[str]:
    """QEMU command line of test run A or B (spec rev 8 §11.2). Stealth run A
    (harness without AI mock) has no second -serial (no COM2). Runs A and B get
    the QEMU monitor for the keyboard script (spec rev 9 §11.2)."""
    if not harness.mon_port:
        raise RuntimeError("host harness: no QEMU monitor port (choose_ports() not called)")
    cmd = [
        qemu,
        "-M", "pc",
        "-m", "512M",
        "-cpu", QEMU_CPU,
        "-cdrom", str(iso),
        "-drive", f"file={img},format=raw,if=ide,index=0",
        "-serial", f"file:{serial_log}",
    ]
    if run == "A":
        if harness.with_ai:
            cmd += ["-serial", f"tcp:127.0.0.1:{harness.ai_port}"]
        cmd += [
            "-netdev", f"user,id=net0,hostfwd=tcp:127.0.0.1:{harness.in_port}-:{TEST_INBOUND_GUEST_PORT}",
            "-device", f"e1000,netdev=net0,mac={NIC_MAC}",
        ]
    else:
        cmd += [
            "-netdev", (f"user,id=net0,hostfwd=tcp:127.0.0.1:{harness.in_port2}-"
                        f"{STATIC_IP_GUEST}:{TEST_PERSIST_GUEST_PORT}"),
            "-device", f"virtio-net-pci,netdev=net0,mac={NIC_MAC_B},disable-modern=on",
        ]
    cmd += ["-monitor", f"tcp:127.0.0.1:{harness.mon_port},server,nowait"]
    cmd += ["-rtc", "base=localtime", "-vga", "std", "-display", "none", "-no-reboot"]
    return cmd


def report_keys(keys: MonitorKeys | None) -> bool:
    """Print the result line of the keyboard script (spec rev 9 §11.9); False = FAIL."""
    if keys is None:
        print("[TTOS][FAIL] monitor: keyboard script not set up")
        return False
    ok, line = keys.result()
    print(line)
    if not ok:
        for i, trig in enumerate(keys.triggers):
            state = "done" if keys.done[i] else ("fired" if keys.fired[i] else "not fired")
            print(f"[TTOS]   trigger {i + 1}: {trig.describe()} -> {state}")
    return ok


def run_test_a(qemu: str, build_dir: Path, kernel_elf: Path, initrd_tar: Path, models_tar: Path,
               limine_dir: Path, limine_cli: Path, stealth: bool, ref) -> int:
    """Test run A (E1000, full selftest) on a fresh image; with --stealth also
    the zero-trace image check, no COM2 and no AI mock (spec rev 8 §11.2, §11.3)."""
    mode_str = "stealth" if stealth else "normal"
    harness = HostHarness("A", stealth=stealth)
    try:
        harness.choose_ports()
        harness.start()

        base_conf = (ROOT_DIR / "boot" / "limine.conf").read_text(encoding="utf-8")
        test_conf = make_test_limine_conf(base_conf, stealth=stealth, echo_port=harness.echo_port, run="A")
        test_iso = build_dir / "ttos-test.iso"
        build_iso(build_dir, test_iso, kernel_elf, initrd_tar, models_tar, limine_dir, limine_cli, test_conf)

        test_img = ensure_ttfs_img(build_dir / "ttfs-test.img", overwrite=True)
        img_hash_before = sha256_file(test_img) if stealth else ""
        serial_log = build_dir / "serial-test.log"
        if serial_log.exists():
            serial_log.unlink()

        print(f"[TTOS] Running headless QEMU test run A ({mode_str}):")
        cmd = qemu_test_cmd(qemu, test_iso, test_img, serial_log, "A", harness)
        res = run_qemu_session(cmd, serial_log, QEMU_TIMEOUT_A_S,
                               ("TTOS_USER_OK", "TTOS_USER_FAIL"), on_log=harness.on_log)
        harness.wait_probes(5.0)
        tcp_n = harness.tcp_connections
        udp_n = harness.udp_datagrams
        ai_n = harness.ai_questions
        probe_ok = harness.probe_done
    finally:
        harness.close()

    log_text = res.log_text
    print_serial_log("A", log_text)
    keys_ok = report_keys(harness.keys)
    if not report_session(res, f"run A ({mode_str})", QEMU_TIMEOUT_A_S) or not keys_ok:
        return 1

    err = check_forbidden(log_text, FORBIDDEN_A_STEALTH if stealth else FORBIDDEN_A)
    if err:
        print(f"[TTOS][FAIL] {err}")
        return 1
    markers = run_a_markers(stealth)
    err = check_markers_in_order(log_text, markers)
    if err:
        print(f"[TTOS][FAIL] {err}")
        return 1
    mandatory = run_a_mandatory(stealth)
    ok_pos = log_text.find("TTOS_USER_OK")
    err = check_lines_present(log_text[:ok_pos], mandatory, "before TTOS_USER_OK")
    if not err:
        err = check_lines_present(log_text[ok_pos:], RUN_A_MANDATORY_AFTER_OK, "after TTOS_USER_OK")
    if err:
        print(f"[TTOS][FAIL] {err}")
        return 1
    print(f"[TTOS][PASS] run A: all {len(markers)} markers and "
          f"{len(mandatory) + len(RUN_A_MANDATORY_AFTER_OK)} mandatory lines verified ({mode_str}).")

    err = check_llm_guest(log_text[:ok_pos], ref)
    if err:
        print(f"[TTOS][FAIL] llm guest: {err}")
        return 1
    err = check_tt_ai_stream(log_text, ref.text)
    if err:
        print(f"[TTOS][FAIL] tt_ai stream: {err}")
        return 1

    host_failures: list[str] = []
    if tcp_n < 3:
        host_failures.append(f"tcp echo connections {tcp_n} < 3")
    if udp_n < 3:
        host_failures.append(f"udp echo datagrams {udp_n} < 3")
    if stealth and ai_n != 0:
        host_failures.append(f"ai requests {ai_n} != 0 (stealth has no AI mock)")
    if not stealth and ai_n < 1:
        host_failures.append(f"ai requests {ai_n} < 1")
    if not probe_ok:
        host_failures.append("inbound probe not executed")
    if host_failures:
        for what in host_failures:
            print(f"[TTOS][FAIL] host check: {what}")
        return 1
    print(f"[TTOS][PASS] host checks: tcp={tcp_n} udp={udp_n} ai={ai_n} probe=1")

    if stealth:
        if sha256_file(test_img) != img_hash_before:
            print("[TTOS][FAIL] zero-trace: disk image modified")
            return 1
        print("[TTOS][PASS] zero-trace: disk untouched")
    return 0


def run_test_b(qemu: str, build_dir: Path, kernel_elf: Path, initrd_tar: Path, models_tar: Path,
               limine_dir: Path, limine_cli: Path) -> int:
    """Test run B (VirtIO-Net, static IP, persistence) on the image of run A
    (spec rev 8 §11.2, §11.3)."""
    test_img = build_dir / "ttfs-test.img"
    if not test_img.is_file():
        print("[TTOS][FAIL] run B: disk image of run A is missing")
        return 1
    harness = HostHarness("B")
    try:
        harness.choose_ports()
        harness.start()

        base_conf = (ROOT_DIR / "boot" / "limine.conf").read_text(encoding="utf-8")
        test_conf = make_test_limine_conf(base_conf, stealth=False, echo_port=harness.echo_port, run="B")
        test_iso = build_dir / "ttos-test-b.iso"
        build_iso(build_dir, test_iso, kernel_elf, initrd_tar, models_tar, limine_dir, limine_cli, test_conf)

        serial_log = build_dir / "serial-test-b.log"
        if serial_log.exists():
            serial_log.unlink()

        print("[TTOS] Running headless QEMU test run B (virtio, static IP, persistence):")
        cmd = qemu_test_cmd(qemu, test_iso, test_img, serial_log, "B", harness)
        res = run_qemu_session(cmd, serial_log, QEMU_TIMEOUT_B_S,
                               ("TTOS_USER_OK", "TTOS_USER_FAIL"), on_log=harness.on_log)
        harness.wait_probes(10.0)
        tcp_n = harness.tcp_connections
        probe2_ok = harness.probe2_done
    finally:
        harness.close()

    log_text = res.log_text
    print_serial_log("B", log_text)
    keys_ok = report_keys(harness.keys)
    if not report_session(res, "run B", QEMU_TIMEOUT_B_S) or not keys_ok:
        return 1

    err = check_forbidden(log_text, FORBIDDEN_B)
    if err:
        print(f"[TTOS][FAIL] run B: {err}")
        return 1
    err = check_markers_in_order(log_text, RUN_B_MARKERS)
    if err:
        print(f"[TTOS][FAIL] run B: {err}")
        return 1
    ok_pos = log_text.find("TTOS_USER_OK")
    err = check_lines_present(log_text[:ok_pos], RUN_B_MANDATORY, "before TTOS_USER_OK")
    if err:
        print(f"[TTOS][FAIL] run B: {err}")
        return 1
    print(f"[TTOS][PASS] run B: all {len(RUN_B_MARKERS)} markers and "
          f"{len(RUN_B_MANDATORY)} mandatory lines verified.")

    host_failures: list[str] = []
    if tcp_n < 1:
        host_failures.append(f"tcp echo connections {tcp_n} < 1")
    if not probe2_ok:
        host_failures.append("probe 2 (port 7778) not executed")
    if host_failures:
        for what in host_failures:
            print(f"[TTOS][FAIL] host check B: {what}")
        return 1
    print(f"[TTOS][PASS] host checks B: tcp={tcp_n} probe2=1")
    return 0


def run_qemu_test(
    build_dir: Path,
    kernel_elf: Path,
    initrd_tar: Path,
    models_tar: Path,
    limine_dir: Path,
    limine_cli: Path,
    stealth: bool,
) -> int:
    """--test: reference check, run A, then (normal mode only) run B on the same
    image. --test --stealth: reference check, stealth run A with the image hash check."""
    qemu = find_tool(["qemu-system-x86_64"], QEMU_DIRS)
    if not qemu:
        raise RuntimeError("qemu-system-x86_64 not found.")
    verify_key_scripts()   # host-side consistency of the key lists with spec rev 9 §5.14, rev 10 §11.9
    ref = run_llm_reference(models_tar)
    if ref is None:
        return 1
    rc = run_test_a(qemu, build_dir, kernel_elf, initrd_tar, models_tar, limine_dir, limine_cli,
                    stealth, ref)
    if rc != 0 or stealth:
        return rc
    return run_test_b(qemu, build_dir, kernel_elf, initrd_tar, models_tar, limine_dir, limine_cli)


def send_monitor_powerdown(port: int) -> bool:
    """Connect to the QEMU monitor, read the banner, send system_powerdown."""
    for attempt in range(5):
        if attempt > 0:
            time.sleep(1.0)
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=3.0) as s:
                s.settimeout(2.0)
                banner = b""
                try:
                    while b"(qemu)" not in banner and len(banner) < 4096:
                        chunk = s.recv(1024)
                        if not chunk:
                            break
                        banner += chunk
                except socket.timeout:
                    pass
                s.sendall(b"system_powerdown\n")
                # Drain the echo until the next "(qemu)" prompt (= command executed)
                # before closing. On Windows, closing with unread data sends a TCP RST,
                # and QEMU may drop the rest of the command line before parsing it.
                reply = b""
                deadline = time.monotonic() + 5.0
                try:
                    while b"(qemu)" not in reply and time.monotonic() < deadline:
                        chunk = s.recv(4096)
                        if not chunk:
                            break
                        reply += chunk
                except (socket.timeout, OSError):
                    pass   # QEMU may already be powering off and closing the socket
                try:
                    s.shutdown(socket.SHUT_WR)
                except OSError:
                    pass
                return True
        except OSError:
            continue
    return False


def run_release_smoke(rel_dir: Path, iso: Path) -> tuple[bool, str]:
    """Release smoke boot (spec rev 8 §11.7, 1 MiB image). Returns (passed, reason)."""
    qemu = find_tool(["qemu-system-x86_64"], QEMU_DIRS)
    if not qemu:
        return False, "qemu-system-x86_64 not found"
    img = ensure_ttfs_img(rel_dir / "ttfs-smoke.img", overwrite=True)
    serial_log = rel_dir / "serial-smoke.log"
    if serial_log.exists():
        serial_log.unlink()
    mon_port = free_local_port(set())
    cmd = [
        qemu,
        "-M", "pc",
        "-m", "512M",
        "-cpu", QEMU_CPU,
        "-cdrom", str(iso),
        "-drive", f"file={img},format=raw,if=ide,index=0",
        "-serial", f"file:{serial_log}",
        "-netdev", "user,id=net0",
        "-device", f"e1000,netdev=net0,mac={NIC_MAC}",
        "-monitor", f"tcp:127.0.0.1:{mon_port},server=on,wait=off",
        "-rtc", "base=localtime",
        "-vga", "std",
        "-display", "none",
        "-no-reboot",
    ]
    state = {"ready_at": None, "sent": False, "send_failed": False}

    def on_log(log_text: str) -> bool:
        if state["sent"]:
            return True
        if state["ready_at"] is None and "TTOS_DESKTOP_READY" in log_text:
            state["ready_at"] = time.monotonic()
        if state["ready_at"] is not None and time.monotonic() - state["ready_at"] >= SMOKE_SETTLE_S:
            state["sent"] = True
            if not send_monitor_powerdown(mon_port):
                state["send_failed"] = True
            return True
        return False

    print("[TTOS] Running release smoke boot (power button via QEMU monitor):")
    res = run_qemu_session(cmd, serial_log, SMOKE_DESKTOP_TIMEOUT_S + SMOKE_SETTLE_S, (), on_log=on_log)
    print_serial_log("release smoke", res.log_text)
    if state["send_failed"]:
        return False, "QEMU monitor not reachable (system_powerdown not sent)"
    if res.status == "timeout":
        return False, f"TTOS_DESKTOP_READY not seen within {SMOKE_DESKTOP_TIMEOUT_S:.0f} s"
    if not report_session(res, "release smoke", SMOKE_DESKTOP_TIMEOUT_S):
        return False, f"QEMU run ended with status {res.status} (exit={res.exit_code})"
    err = check_forbidden(res.log_text, RELEASE_SMOKE_FORBIDDEN)
    if err:
        return False, err
    err = check_markers_in_order(res.log_text, RELEASE_SMOKE_MARKERS)
    if err:
        return False, err
    print(f"[TTOS][PASS] release smoke: all {len(RELEASE_SMOKE_MARKERS)} markers verified.")
    return True, ""


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="TTOS 1.0 Build & Bootable ISO Builder")
    parser.add_argument("--run", action="store_true", help="Launch interactive QEMU after build")
    parser.add_argument("--test", action="store_true",
                        help="Build test ISOs and run the headless QEMU test runs A (+B)")
    parser.add_argument("--stealth", action="store_true", help="Use Stealth RAM-Only mode with --run / --test")
    parser.add_argument("--virtio", action="store_true", help="--run: legacy VirtIO-Net instead of E1000")
    parser.add_argument("--release", action="store_true",
                        help="Release build (TTOS_RELEASE=1) into <build>/release plus smoke boot")
    parser.add_argument("--no-smoke", action="store_true", help="--release: skip the smoke boot")
    parser.add_argument("--model", default=None, metavar="NAME[,NAME...]",
                        help=f"models for models.tar (default {DEFAULT_MODEL}, always included; "
                             "the first name becomes /models/default)")
    parser.add_argument("--build-dir", type=Path, default=None, help="Override build directory")
    args = parser.parse_args(argv)
    if args.release and (args.run or args.test):
        parser.error("--release cannot be combined with --run or --test")
    if args.no_smoke and not args.release:
        parser.error("--no-smoke requires --release")
    if args.virtio and not args.run:
        parser.error("--virtio requires --run")
    return args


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
        # Models first (spec rev 8 §2.11): verified against runtimes.lock before
        # anything is compiled; models.tar is built for every mode.
        models = collect_models(parse_model_names(args.model))
        third_party = make_third_party_text(models)
        extra_files = [("share/THIRD_PARTY.txt", third_party)]

        if args.release:
            # spec rev 8 §2.9: verify_offline + Rust, userspace, models.tar, then the release kernel.
            rust_lib = build_rust(build_dir)
            built_apps = build_userspace(build_dir)
            models_tar = build_models_tar(build_dir, models)
            return build_release(build_dir, built_apps, rust_lib, smoke=not args.no_smoke,
                                 models_tar=models_tar, models=models, third_party=third_party)

        kernel_elf = build_kernel(build_dir)
        built_apps = build_userspace(build_dir)
        initrd_tar = build_initrd(build_dir, built_apps, extra_files=extra_files)
        models_tar = build_models_tar(build_dir, models)
        limine_dir, limine_cli = ensure_limine(build_dir)
        ttfs_img = ensure_ttfs_img(build_dir / "ttfs.img", overwrite=False)

        limine_conf_bytes = (ROOT_DIR / "boot" / "limine.conf").read_bytes()
        build_iso(build_dir, iso_file, kernel_elf, initrd_tar, models_tar, limine_dir, limine_cli,
                  limine_conf_bytes)

        if args.test:
            return run_qemu_test(build_dir, kernel_elf, initrd_tar, models_tar, limine_dir, limine_cli,
                                 stealth=args.stealth)
        if args.run:
            return run_qemu_interactive(iso_file, ttfs_img, stealth=args.stealth, virtio=args.virtio)
        return 0
    except RuntimeError as exc:
        print(f"[TTOS][ERROR] {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
