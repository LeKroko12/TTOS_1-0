#!/usr/bin/env python3
"""TTOS 1.0 - build the llama2.c engine objects for /bin/llm.elf (spec rev 8 §2.2, §2.10, §7.18).

Owner: sched_abi. `build_objects` has a FROZEN signature and is called by
scripts/build_iso.py (kernel_core), which links the returned objects together
with the TT-UI, libm and libttos objects into build/user/llm.elf.

Standalone use (self-check, spec §2.5):

    python scripts/build_llm.py --build-dir <path>

compiles with the userspace flags and prints the object list. Everything is
written below <path>/user_obj/llama2c/.

Sources:
  - upstream/run.c: unchanged (hash pinned in runtimes.lock), compiled with
    -include port/llm_compat.h -I port/compat -Dmain=llama2c_upstream_main and
    exactly the warning exceptions of spec rev 8 §2.2;
  - port/*.c: compat.c, llm_engine.c, llm_main.c (warning-free with -Wall -Wextra).
Both get -ffp-contract=off. -ffast-math, -Ofast, -mfma and -march=... are rejected.

Before compiling, upstream/run.c and upstream/LICENSE are verified offline
against the "file:llama2c/..." lines of userspace/runtimes/runtimes.lock.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
LLAMA_DIR = ROOT_DIR / "userspace" / "runtimes" / "llama2c"
UPSTREAM_DIR = LLAMA_DIR / "upstream"
PORT_DIR = LLAMA_DIR / "port"
COMPAT_DIR = PORT_DIR / "compat"
COMPAT_HEADER = PORT_DIR / "llm_compat.h"
LOCK_FILE = ROOT_DIR / "userspace" / "runtimes" / "runtimes.lock"

MISSING_HINT = "llama2.c fehlt: python scripts/fetch_runtimes.py --only llama2c ausfuehren"

# Files verified against runtimes.lock before every build (spec rev 8 §2.10).
PINNED_FILES = {
    "file:llama2c/run.c": UPSTREAM_DIR / "run.c",
    "file:llama2c/LICENSE": UPSTREAM_DIR / "LICENSE",
}

REQUIRED_PORT_FILES = [
    "llm_compat.h", "compat/sys/mman.h", "compat/fcntl.h", "compat/unistd.h",
    "compat.c", "llm_engine.h", "llm_engine.c", "llm_main.c",
]

# Spec rev 8 §2.2: exactly these warning exceptions, only for upstream/run.c.
UPSTREAM_WNO = [
    "-Wno-unused-parameter",
    "-Wno-unused-function",
    "-Wno-sign-compare",
    "-Wno-unused-variable",
    "-Wno-unused-but-set-variable",
]

FP_FLAGS = ["-ffp-contract=off"]
FORBIDDEN_EXACT = {"-ffast-math", "-Ofast", "-mfma"}
FORBIDDEN_PREFIX = ("-march=",)


def default_user_cflags() -> list[str]:
    """Userspace C flags of spec rev 5 §2.2 (as in build_iso.py, without -c/-o)."""
    return [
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


def find_clang() -> str | None:
    candidates = []
    env_dir = os.environ.get("LLVM_BIN")
    if env_dir:
        candidates.append(Path(env_dir))
    candidates += [Path("C:/Program Files/LLVM/bin"), Path("/usr/bin"), Path("/usr/local/bin")]
    for name in ("clang", "clang.exe"):
        found = shutil.which(name)
        if found:
            return found
        for d in candidates:
            p = d / name
            if p.is_file():
                return str(p)
    return None


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _read_pinned() -> dict[str, str]:
    """"file:llama2c/..." lines of runtimes.lock -> sha256 (3-field format)."""
    if not LOCK_FILE.is_file():
        raise RuntimeError(f"{LOCK_FILE} fehlt")
    pinned: dict[str, str] = {}
    for raw in LOCK_FILE.read_text(encoding="ascii").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) != 3 or not parts[2].startswith("sha256="):
            raise RuntimeError(f"runtimes.lock: ungueltige Zeile {raw!r}")
        if parts[0].startswith("file:llama2c/"):
            pinned[parts[0]] = parts[2][len("sha256="):].lower()
    return pinned


def verify_upstream() -> None:
    """Offline hash check of upstream/run.c and upstream/LICENSE (spec rev 8 §2.10)."""
    pinned = _read_pinned()
    for name, path in PINNED_FILES.items():
        expected = pinned.get(name)
        if expected is None:
            raise RuntimeError(f"runtimes.lock: Zeile {name} fehlt")
        if not path.is_file():
            raise RuntimeError(MISSING_HINT)
        digest = _sha256(path)
        if digest != expected:
            raise RuntimeError(
                f"{path.relative_to(ROOT_DIR).as_posix()}: SHA-256 {digest} passt nicht zu "
                f"runtimes.lock ({expected})")


def _check_port() -> None:
    for name in REQUIRED_PORT_FILES:
        if not (PORT_DIR / name).is_file():
            raise RuntimeError(f"llama2.c-Port unvollstaendig: {PORT_DIR / name} fehlt")


def _check_flags(cflags: list[str]) -> None:
    for f in cflags:
        if f in FORBIDDEN_EXACT or f.startswith(FORBIDDEN_PREFIX):
            raise RuntimeError(f"Flag {f} ist fuer den llama2.c-Port verboten (spec rev 8 §2.2)")


def port_cflags(cflags: list[str]) -> list[str]:
    """Flags for port/*.c: userspace flags plus -ffp-contract=off."""
    return [*cflags, *FP_FLAGS]


def upstream_cflags(cflags: list[str]) -> list[str]:
    """Flags for upstream/run.c (spec rev 8 §2.2)."""
    return [
        *cflags,
        *FP_FLAGS,
        "-include", str(COMPAT_HEADER),
        f"-I{COMPAT_DIR}",
        "-Dmain=llama2c_upstream_main",
        *UPSTREAM_WNO,
    ]


def _run(cmd: list[str], src: Path) -> None:
    proc = subprocess.run([str(c) for c in cmd], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    out = (proc.stdout + proc.stderr).decode("utf-8", errors="replace").strip()
    if proc.returncode != 0:
        last = out.splitlines()[-1] if out else str(proc.returncode)
        raise RuntimeError(f"llama2.c-Build fehlgeschlagen ({src.name}): {last}"
                           + (f"\n{out}" if out else ""))
    if out:
        print(out, file=sys.stderr)


def build_objects(cc: str, cflags: list[str], build_dir: Path) -> list[Path]:
    """Compile userspace/runtimes/llama2c (upstream/run.c with the compat include,
    port/*.c) into build_dir/user_obj/llama2c/ and return the object files.
    Verifies upstream/run.c and upstream/LICENSE against runtimes.lock first
    (offline); a mismatch or a missing file raises RuntimeError."""
    verify_upstream()
    _check_port()
    if not cc or not Path(cc).is_file():
        found = shutil.which(cc) if cc else None
        if not found:
            raise RuntimeError(f"clang nicht gefunden: {cc}")
        cc = found
    flags = list(cflags)
    _check_flags(flags)

    obj_dir = Path(build_dir).resolve() / "user_obj" / "llama2c"
    obj_dir.mkdir(parents=True, exist_ok=True)

    sources: list[tuple[str, Path, list[str]]] = [
        ("upstream", UPSTREAM_DIR / "run.c", upstream_cflags(flags)),
    ]
    pflags = port_cflags(flags)
    for src in sorted(PORT_DIR.glob("*.c")):
        sources.append(("port", src, pflags))

    def compile_one(item: tuple[str, Path, list[str]]) -> Path:
        prefix, src, f = item
        obj = obj_dir / f"{prefix}__{src.name}.o"
        _run([cc, *f, "-c", str(src), "-o", str(obj)], src)
        return obj

    workers = max(1, min(4, os.cpu_count() or 1))
    with ThreadPoolExecutor(max_workers=workers) as pool:
        objects = list(pool.map(compile_one, sources))

    # Remove stale objects of sources that no longer exist (keeps the link list exact).
    wanted = {o.name for o in objects}
    for old in obj_dir.glob("*.o"):
        if old.name not in wanted:
            old.unlink()
    return objects


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description="Build the TTOS llama2.c engine objects (spec rev 8 §2.10)")
    ap.add_argument("--build-dir", required=True, help="output root; objects go to <dir>/user_obj/llama2c/")
    ap.add_argument("--clang", default=None, help="path of clang (default: search PATH / LLVM dirs)")
    args = ap.parse_args(argv)

    clang = args.clang or find_clang()
    if not clang:
        print("clang nicht gefunden (LLVM installieren)", file=sys.stderr)
        return 1
    try:
        objs = build_objects(clang, default_user_cflags(), Path(args.build_dir))
    except RuntimeError as exc:
        print(str(exc), file=sys.stderr)
        return 1
    for o in objs:
        print(o)
    print(f"[llama2c] {len(objs)} objects", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
