#!/usr/bin/env python3
"""TTOS 1.0 - build the QuickJS runtime objects for /bin/qjs.elf (spec rev 6 §2.2, §2.7, §7.9, §7.13).

Owner: sched_abi. `build_objects` has a FROZEN signature and is called by
scripts/build_iso.py (kernel_core), which links the returned objects together
with the TT-UI, libm and libttos objects into build/user/qjs.elf.

Standalone use (self-check, spec §2.5):

    python scripts/build_quickjs.py --build-dir <path>

compiles with the userspace flags of spec §2.2 and prints the object list.
Everything is written below <path>/user_obj/quickjs/.

Sources:
  - upstream: exactly the library sources of the pinned version (QJS_LIB_OBJS of
    the upstream Makefile without quickjs-libc), listed explicitly below;
  - port: every port/*.c and port/*.S (including mod_tt_ui.c of wm,
    ts_strip.c of rust_drivers and mod_socket.c, the native ES module "socket"
    of spec rev 6 §7.13); REQUIRED_PORT_SOURCES are checked explicitly.
There is no generator step (QuickJS ships its tables as headers).

Flags (spec §2.2), derived from the userspace flags:
  QuickJS-Port-Flags     : -std=gnu11 instead of -std=c11, -D_GNU_SOURCE
                           -DCONFIG_VERSION="2025-04-26" -fwrapv,
                           -I port/compat -I port -I upstream (in this order)
  QuickJS-Upstream-Flags : the port flags plus -include port/compat/qjs_prelude.h
                           and -Wno-... switches
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
QJS_DIR = ROOT_DIR / "userspace" / "runtimes" / "quickjs"
UPSTREAM_DIR = QJS_DIR / "upstream"
PORT_DIR = QJS_DIR / "port"
COMPAT_DIR = PORT_DIR / "compat"
PRELUDE = COMPAT_DIR / "qjs_prelude.h"
QJS_VERSION = "2025-04-26"

MISSING_HINT = "QuickJS fehlt: python scripts/fetch_runtimes.py --only quickjs ausfuehren"

# QJS_LIB_OBJS of the upstream Makefile (2025-04-26) without quickjs-libc.
UPSTREAM_SOURCES = ["quickjs.c", "libregexp.c", "libunicode.c", "cutils.c", "dtoa.c"]

# Port sources that must exist. mod_socket.c: ES module "socket" (spec rev 6 §7.13).
REQUIRED_PORT_SOURCES = [
    "main.c", "alloc.c", "loop.c", "globals.c", "loader.c", "mod_ttos.c", "mod_socket.c",
    "mod_tt_ui.c", "ts_strip.c", "stack.S",
]

# Warnings disabled for upstream sources only (spec §2.2). Port sources are
# compiled without them and must be warning-free.
UPSTREAM_WNO = [
    "-Wno-unused-parameter",
    "-Wno-sign-compare",
    "-Wno-missing-field-initializers",
    "-Wno-unused-but-set-variable",
    "-Wno-unused-variable",
    "-Wno-unused-function",
    "-Wno-implicit-fallthrough",
    "-Wno-enum-conversion",
    "-Wno-implicit-const-int-float-conversion",
    "-Wno-unknown-pragmas",
    "-Wno-unused-label",
    "-Wno-pointer-sign",
    "-Wno-format",
    "-Wno-cast-function-type-mismatch",
    "-Wno-unterminated-string-initialization",
]


def default_user_cflags() -> list[str]:
    """Userspace C flags of spec §2.2 (without -c/-o)."""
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


def _check_tree() -> None:
    if not UPSTREAM_DIR.is_dir() or not (UPSTREAM_DIR / "quickjs.h").is_file():
        raise RuntimeError(MISSING_HINT)
    for name in UPSTREAM_SOURCES:
        if not (UPSTREAM_DIR / name).is_file():
            raise RuntimeError(MISSING_HINT)
    version_file = UPSTREAM_DIR / "VERSION"
    if not version_file.is_file():
        raise RuntimeError(MISSING_HINT)
    version = version_file.read_text(encoding="ascii", errors="replace").strip()
    if version != QJS_VERSION:
        raise RuntimeError(
            f"QuickJS {version} gefunden, erwartet {QJS_VERSION}: python scripts/fetch_runtimes.py --only quickjs ausfuehren"
        )
    if not PORT_DIR.is_dir() or not (PORT_DIR / "qjs_port.h").is_file() or not PRELUDE.is_file():
        raise RuntimeError(f"QuickJS-Port fehlt: {PORT_DIR}")
    for name in REQUIRED_PORT_SOURCES:
        if not (PORT_DIR / name).is_file():
            raise RuntimeError(f"QuickJS-Port unvollstaendig: {PORT_DIR / name} fehlt")


def port_cflags(user_cflags: list[str]) -> list[str]:
    """QuickJS-Port-Flags of spec §2.2."""
    flags = ["-std=gnu11" if f == "-std=c11" else f for f in user_cflags]
    if "-std=gnu11" not in flags:
        flags.append("-std=gnu11")
    flags += [
        "-D_GNU_SOURCE",
        f'-DCONFIG_VERSION="{QJS_VERSION}"',
        "-fwrapv",
        f"-I{COMPAT_DIR}",
        f"-I{PORT_DIR}",
        f"-I{UPSTREAM_DIR}",
    ]
    return flags


def upstream_cflags(user_cflags: list[str]) -> list[str]:
    """QuickJS-Upstream-Flags of spec §2.2."""
    return [*port_cflags(user_cflags), "-include", str(PRELUDE), *UPSTREAM_WNO]


def _run(cmd: list[str]) -> None:
    proc = subprocess.run([str(c) for c in cmd], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    out = (proc.stdout + proc.stderr).decode("utf-8", errors="replace").strip()
    if proc.returncode != 0:
        last = out.splitlines()[-1] if out else str(proc.returncode)
        raise RuntimeError(f"QuickJS-Build fehlgeschlagen ({Path(str(cmd[-3])).name}): {last}"
                           + (f"\n{out}" if out else ""))
    if out:
        print(out, file=sys.stderr)


def _sources() -> list[tuple[str, Path, bool]]:
    """(object prefix, source path, is_upstream) for every compiled source."""
    out: list[tuple[str, Path, bool]] = []
    for name in UPSTREAM_SOURCES:
        out.append(("upstream", UPSTREAM_DIR / name, True))
    for src in sorted(PORT_DIR.glob("*.c")) + sorted(PORT_DIR.glob("*.S")):
        out.append(("port", src, False))
    return out


def build_objects(build_dir: Path, clang: str, user_cflags: list[str]) -> list[Path]:
    """Compile the pinned QuickJS library sources + the TTOS port.

    build_dir   : the build directory of build_iso.py (e.g. build/)
    clang       : absolute path of clang
    user_cflags : the userspace C flags of spec §2.2 (without -c/-o)
    returns     : object files under build_dir/user_obj/quickjs/, to be linked into bin/qjs.elf
    raises      : RuntimeError with a one-line hint when upstream/ is missing
                  ("QuickJS fehlt: python scripts/fetch_runtimes.py --only quickjs ausfuehren")
    Writes only below build_dir/user_obj/quickjs/. Derives the QuickJS flags of spec §2.2
    from user_cflags (replace -std=c11 by -std=gnu11, add defines/includes).
    """
    _check_tree()
    if not clang or not Path(clang).is_file():
        raise RuntimeError(f"clang nicht gefunden: {clang}")

    out_dir = Path(build_dir).resolve() / "user_obj" / "quickjs"
    obj_dir = out_dir / "obj"
    obj_dir.mkdir(parents=True, exist_ok=True)

    pflags = port_cflags(list(user_cflags))
    uflags = upstream_cflags(list(user_cflags))
    sources = _sources()

    def compile_one(item: tuple[str, Path, bool]) -> Path:
        prefix, src, upstream = item
        obj = obj_dir / f"{prefix}__{src.name}.o"
        flags = uflags if upstream else pflags
        _run([clang, *flags, "-c", str(src), "-o", str(obj)])
        return obj

    workers = max(1, min(8, os.cpu_count() or 1))
    with ThreadPoolExecutor(max_workers=workers) as pool:
        objects = list(pool.map(compile_one, sources))

    # Remove stale objects of sources that no longer exist (keeps the link list exact).
    wanted = {o.name for o in objects}
    for old in obj_dir.glob("*.o"):
        if old.name not in wanted:
            old.unlink()
    return objects


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description="Build the TTOS QuickJS objects (spec §2.7)")
    ap.add_argument("--build-dir", required=True, help="output root; objects go to <dir>/user_obj/quickjs/")
    ap.add_argument("--clang", default=None, help="path of clang (default: search PATH / LLVM dirs)")
    args = ap.parse_args(argv)

    clang = args.clang or find_clang()
    if not clang:
        print("clang nicht gefunden (LLVM installieren)", file=sys.stderr)
        return 1
    try:
        objs = build_objects(Path(args.build_dir), clang, default_user_cflags())
    except RuntimeError as exc:
        print(str(exc), file=sys.stderr)
        return 1
    for o in objs:
        print(o)
    print(f"[quickjs] {len(objs)} objects", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
