#!/usr/bin/env python3
"""TTOS 1.0 - build the MicroPython runtime objects for /bin/python.elf (spec rev 6 §2.6, §7.7, §7.12).

Owner: sched_abi. `build_objects` has a FROZEN signature and is called by
scripts/build_iso.py (kernel_core), which links the returned objects together
with the TT-UI, libm and libttos objects into build/user/python.elf.

Standalone use (self-check, spec §2.5):

    python scripts/build_micropython.py --build-dir <path>

compiles with the userspace flags of spec §2.2 and prints the object list.
Everything is written below <path>/user_obj/micropython/.

Pipeline (mirrors upstream py/mkrules.mk, without make):
  1. genhdr/mpversion.h          py/makeversionhdr.py
  2. genhdr/qstr.i.last          py/makeqstrdefs.py pp  (clang -E -DNO_QSTR over all sources)
  3. genhdr/qstrdefs.collected.h py/makeqstrdefs.py split/cat qstr
     genhdr/moduledefs.h         py/makeqstrdefs.py split/cat module + py/makemoduledefs.py
     genhdr/root_pointers.h      py/makeqstrdefs.py split/cat root_pointer + py/make_root_pointers.py
  4. genhdr/qstrdefs.generated.h clang -E over py/qstrdefs.h + port/qstrdefsport.h + collected,
                                 then py/makeqstrdata.py
  5. compile every source to obj/<origin>__<name>.o

Sources: upstream/py/*.c (minus PY_EXCLUDE), upstream/extmod/modjson.c and
upstream/extmod/modre.c (modre.c pulls lib/re1.5/*.c in via #include), the
shared gchelper and all port/*.c / port/*.S. All C sources take part in the
qstr / module / root pointer scan. Required port modules (REQUIRED_PORT_SOURCES)
are checked explicitly, among them port/modsocket.c (module `socket`, rev 6 §7.12).
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
MP_DIR = ROOT_DIR / "userspace" / "runtimes" / "micropython"
UPSTREAM_DIR = MP_DIR / "upstream"
PORT_DIR = MP_DIR / "port"
MP_VERSION = "1.24.1"

MISSING_HINT = "MicroPython fehlt: python scripts/fetch_runtimes.py ausfuehren"
EXTMOD_HINT = "MicroPython extmod fehlt: python scripts/fetch_runtimes.py --only micropython ausfuehren"

# upstream/py/*.c that are not part of the TTOS port. Everything else in py/
# is compiled (most files reduce to nothing when their feature is disabled
# in port/mpconfigport.h).
PY_EXCLUDE = {
    # native/inline assemblers & emitters (MICROPY_EMIT_* = 0)
    "asmarm.c", "asmbase.c", "asmrv32.c", "asmthumb.c", "asmx64.c", "asmx86.c", "asmxtensa.c",
    "emitinlinethumb.c", "emitinlinextensa.c", "emitnarm.c", "emitnative.c", "emitndebug.c",
    "emitnrv32.c", "emitnthumb.c", "emitnx64.c", "emitnx86.c", "emitnxtensa.c", "emitnxtensawin.c",
    # non-local-return backends for other architectures; nlrx64.c is used (MICROPY_NLR_X64)
    "nlraarch64.c", "nlrmips.c", "nlrpowerpc.c", "nlrrv32.c", "nlrrv64.c", "nlrsetjmp.c",
    "nlrthumb.c", "nlrx86.c", "nlrxtensa.c",
    # threads (MICROPY_PY_THREAD = 0), sys.settrace, bytecode dumper, frozen modules.
    # modio.c is compiled since M5c (MICROPY_PY_IO = 1, spec §7.7).
    "modthread.c", "profile.c", "showbc.c", "frozenmod.c",
}

# extmod sources of the json / re modules (spec §2.6). lib/re1.5/*.c is not
# compiled on its own: modre.c includes those files.
EXTMOD_SOURCES = ["extmod/modjson.c", "extmod/modre.c"]

# Port modules that must exist (registered via MP_REGISTER_MODULE and found by the
# module scan). modsocket.c: Python module `socket` (spec rev 6 §7.12).
REQUIRED_PORT_SOURCES = ["main.c", "modttos.c", "modtime.c", "modtt_ui.c", "file.c", "modsocket.c"]

# Shared runtime helpers used by the port (MICROPY_GCREGS_SETJMP = 1 -> generic helper).
SHARED_SOURCES = ["shared/runtime/gchelper_generic.c"]

# Upstream warnings that are disabled for upstream sources only (spec §2.2).
# Port sources are compiled with the plain userspace flags and must be clean.
UPSTREAM_WNO = [
    "-Wno-unused-parameter",
    "-Wno-sign-compare",
    "-Wno-missing-field-initializers",
    "-Wno-unused-but-set-variable",
    "-Wno-implicit-fallthrough",
    "-Wno-gnu-folding-constant",
    "-Wno-unused-function",
]

# Generators that must not be preprocessed for qstr extraction (upstream: SRC_QSTR_IGNORE = py/nlr%).
QSTR_IGNORE_PREFIX = "nlr"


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


def _check_upstream() -> None:
    py_dir = UPSTREAM_DIR / "py"
    version_file = UPSTREAM_DIR / "VERSION"
    if not py_dir.is_dir() or not (py_dir / "mpconfig.h").is_file() or not version_file.is_file():
        raise RuntimeError(MISSING_HINT)
    version = version_file.read_text(encoding="ascii", errors="replace").strip()
    if version != MP_VERSION:
        raise RuntimeError(
            f"MicroPython {version} gefunden, erwartet {MP_VERSION}: python scripts/fetch_runtimes.py ausfuehren"
        )
    if not PORT_DIR.is_dir() or not (PORT_DIR / "mpconfigport.h").is_file():
        raise RuntimeError(f"MicroPython-Port fehlt: {PORT_DIR}")
    for name in REQUIRED_PORT_SOURCES:
        if not (PORT_DIR / name).is_file():
            raise RuntimeError(f"MicroPython-Port unvollstaendig: {PORT_DIR / name} fehlt")
    for rel in EXTMOD_SOURCES:
        if not (UPSTREAM_DIR / rel).is_file():
            raise RuntimeError(EXTMOD_HINT)
    if not (UPSTREAM_DIR / "lib" / "re1.5" / "re1.5.h").is_file():
        raise RuntimeError(EXTMOD_HINT)


def _run(cmd: list[str], *, cwd: Path | None = None, env: dict[str, str] | None = None,
         stdin_data: bytes | None = None, capture: bool = False) -> bytes:
    proc = subprocess.run(
        [str(c) for c in cmd],
        cwd=str(cwd) if cwd else None,
        env=env,
        input=stdin_data,
        stdout=subprocess.PIPE if capture else None,
        stderr=subprocess.PIPE,
    )
    if proc.returncode != 0:
        err = proc.stderr.decode("utf-8", errors="replace").strip()
        short = " ".join(str(c) for c in cmd[:3])
        raise RuntimeError(f"MicroPython-Build fehlgeschlagen ({short} ...): {err.splitlines()[-1] if err else proc.returncode}"
                           + (f"\n{err}" if err else ""))
    if proc.stderr:
        msg = proc.stderr.decode("utf-8", errors="replace").strip()
        if msg:
            print(msg, file=sys.stderr)
    return proc.stdout if capture else b""


def _sources() -> list[tuple[str, Path, bool]]:
    """(object prefix, source path, is_upstream) for every compiled source."""
    out: list[tuple[str, Path, bool]] = []
    for src in sorted((UPSTREAM_DIR / "py").glob("*.c")):
        if src.name not in PY_EXCLUDE:
            out.append(("py", src, True))
    for rel in EXTMOD_SOURCES:
        src = UPSTREAM_DIR / rel
        if not src.is_file():
            raise RuntimeError(EXTMOD_HINT)
        out.append(("extmod", src, True))
    for rel in SHARED_SOURCES:
        src = UPSTREAM_DIR / rel
        if not src.is_file():
            raise RuntimeError(MISSING_HINT)
        out.append(("shared", src, True))
    for src in sorted(PORT_DIR.glob("*.c")) + sorted(PORT_DIR.glob("*.S")):
        out.append(("port", src, False))
    return out


def _mp_cflags(user_cflags: list[str], out_dir: Path) -> list[str]:
    flags = ["-std=gnu11" if f == "-std=c11" else f for f in user_cflags]
    if "-std=gnu11" not in flags:
        flags.append("-std=gnu11")
    flags += [f"-I{PORT_DIR}", f"-I{UPSTREAM_DIR}", f"-I{out_dir}"]
    return flags


def _gen_headers(clang: str, cflags: list[str], out_dir: Path, sources: list[tuple[str, Path, bool]]) -> None:
    genhdr = out_dir / "genhdr"
    genhdr.mkdir(parents=True, exist_ok=True)
    py_dir = UPSTREAM_DIR / "py"
    py = sys.executable

    # 1. version header (the vendored tree has no git metadata of its own)
    env = dict(os.environ)
    env["MICROPY_GIT_TAG"] = f"v{MP_VERSION}"
    env["MICROPY_GIT_HASH"] = ""
    _run([py, py_dir / "makeversionhdr.py", genhdr / "mpversion.h"], env=env, capture=True)

    # 2. preprocess every C source with -DNO_QSTR for qstr / module / root pointer extraction
    c_sources = [str(src) for _, src, _ in sources
                 if src.suffix == ".c" and not src.name.startswith(QSTR_IGNORE_PREFIX)]
    qstr_flags = [*cflags, "-DNO_QSTR"]
    qstr_i = genhdr / "qstr.i.last"
    _run([py, py_dir / "makeqstrdefs.py", "pp", clang, "-E", "output", qstr_i,
          "cflags", *qstr_flags, "cxxflags", "sources", *c_sources,
          "dependencies", "changed_sources"], capture=True)

    # 3. split + cat for qstr, module and root pointer registrations
    for mode, split_dir, collected in (
        ("qstr", genhdr / "qstr", genhdr / "qstrdefs.collected.h"),
        ("module", genhdr / "module", genhdr / "moduledefs.collected"),
        ("root_pointer", genhdr / "root_pointer", genhdr / "root_pointers.collected"),
    ):
        if split_dir.exists():
            shutil.rmtree(split_dir)
        split_dir.mkdir(parents=True)
        _run([py, py_dir / "makeqstrdefs.py", "split", mode, qstr_i, split_dir, "_"], capture=True)
        _run([py, py_dir / "makeqstrdefs.py", "cat", mode, "_", split_dir, collected], capture=True)

    moduledefs = _run([py, py_dir / "makemoduledefs.py", genhdr / "moduledefs.collected"], capture=True)
    (genhdr / "moduledefs.h").write_bytes(moduledefs)
    root_ptrs = _run([py, py_dir / "make_root_pointers.py", genhdr / "root_pointers.collected"], capture=True)
    (genhdr / "root_pointers.h").write_bytes(root_ptrs)

    # 4. qstrdefs.generated.h: protect Q(...) lines from the preprocessor, run clang -E, unprotect
    parts = [py_dir / "qstrdefs.h", PORT_DIR / "qstrdefsport.h", genhdr / "qstrdefs.collected.h"]
    combined = b""
    for p in parts:
        data = p.read_bytes()
        if data and not data.endswith(b"\n"):
            data += b"\n"
        combined += data
    wrapped = re.sub(rb"(?m)^(Q\(.*\))\r?$", rb'"\1"', combined)
    pre = _run([clang, *cflags, "-E", "-P", "-x", "c", "-"], stdin_data=wrapped, capture=True)
    unwrapped = re.sub(rb'(?m)^"(Q\(.*\))"\r?$', rb"\1", pre)
    preprocessed = genhdr / "qstrdefs.preprocessed.h"
    preprocessed.write_bytes(unwrapped)
    qdata = _run([py, py_dir / "makeqstrdata.py", preprocessed], capture=True)
    (genhdr / "qstrdefs.generated.h").write_bytes(qdata)


def _object_name(prefix: str, src: Path) -> str:
    return f"{prefix}__{src.name}.o"


def build_objects(build_dir: Path, clang: str, user_cflags: list[str]) -> list[Path]:
    """Generate MicroPython headers and compile upstream py/ + extmod/ + port/ sources.

    build_dir   : the build directory of build_iso.py (e.g. build/)
    clang       : absolute path of clang
    user_cflags : the userspace C flags of spec §2.2 (without -c/-o)
    returns     : object files under build_dir/user_obj/micropython/, to be linked into bin/python.elf
    raises      : RuntimeError with a one-line German/English hint, e.g. when upstream/ is missing
                  ("MicroPython fehlt: python scripts/fetch_runtimes.py ausfuehren")
    Writes only below build_dir/user_obj/micropython/. Uses sys.executable for the upstream
    generators (makeqstrdefs.py, makeqstrdata.py, makemoduledefs.py, makeversionhdr.py,
    make_root_pointers.py) and `clang -E` with the same flags as preprocessor.
    """
    _check_upstream()
    if not clang or not Path(clang).is_file():
        raise RuntimeError(f"clang nicht gefunden: {clang}")

    out_dir = Path(build_dir).resolve() / "user_obj" / "micropython"
    obj_dir = out_dir / "obj"
    obj_dir.mkdir(parents=True, exist_ok=True)

    cflags = _mp_cflags(list(user_cflags), out_dir)
    sources = _sources()
    _gen_headers(clang, cflags, out_dir, sources)

    def compile_one(item: tuple[str, Path, bool]) -> Path:
        prefix, src, upstream = item
        obj = obj_dir / _object_name(prefix, src)
        if src.suffix == ".S":
            cmd = [clang, "--target=x86_64-unknown-none-elf", f"-I{PORT_DIR}", "-c", str(src), "-o", str(obj)]
        else:
            cmd = [clang, *cflags, *(UPSTREAM_WNO if upstream else []), "-c", str(src), "-o", str(obj)]
        _run(cmd)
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
    ap = argparse.ArgumentParser(description="Build the TTOS MicroPython objects (spec §2.6)")
    ap.add_argument("--build-dir", required=True, help="output root; objects go to <dir>/user_obj/micropython/")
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
    print(f"[micropython] {len(objs)} objects", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
