#!/usr/bin/env python3
"""TTOS 1.0 - vendor the pinned script runtimes (spec rev 6 §2.6, §2.7, §2.8).

This is the only step of the TTOS build that touches the network. It is run
manually (never by build_iso.py); its result is checked into the repository:

    userspace/runtimes/runtimes.lock
    userspace/runtimes/micropython/upstream/{py/**, shared/runtime/gchelper*,
        extmod/modjson.c, extmod/modre.c, lib/re1.5/**, LICENSE, README.md, VERSION}
    userspace/runtimes/quickjs/upstream/{*.c, *.h (library only), LICENSE,
        VERSION, Changelog, Makefile}

Usage:
    python scripts/fetch_runtimes.py [--only micropython|quickjs]

Without --only both runtimes are processed in the order micropython, quickjs.
Steps per runtime:
 1. Download the pinned archive to build/downloads/ (skipped if it exists).
 2. Verify SHA-256 against userspace/runtimes/runtimes.lock
    ("<name> <version> sha256=<hex>"). Missing line -> record it (TOFU).
    Mismatch -> exit code 1. "crate:" lines (Rust crates, spec rev 6 §2.8) are
    read and ignored.
 3. Empty the upstream/ directory and extract only the whitelist
    (with path traversal protection).
 4. Write upstream/VERSION.
Exit code 0 = success.
"""

from __future__ import annotations

import argparse
import hashlib
import shutil
import sys
import tarfile
import urllib.request
from dataclasses import dataclass
from pathlib import Path, PurePosixPath
from typing import Callable

ROOT_DIR = Path(__file__).resolve().parent.parent
RUNTIMES_DIR = ROOT_DIR / "userspace" / "runtimes"
LOCK_FILE = RUNTIMES_DIR / "runtimes.lock"


# --------------------------------------------------------------------------- whitelists

def mp_wanted(rel: PurePosixPath) -> bool:
    """Spec §2.6: py/**, shared/runtime/gchelper*, extmod/modjson.c, extmod/modre.c,
    lib/re1.5/**, LICENSE, README.md. No other extmod/ header (the port provides
    extmod/modplatform.h itself)."""
    parts = rel.parts
    if not parts:
        return False
    if parts[0] == "py" and len(parts) >= 2:
        return True
    if len(parts) == 3 and parts[0] == "shared" and parts[1] == "runtime" and parts[2].startswith("gchelper"):
        return True
    if len(parts) == 2 and parts[0] == "extmod" and parts[1] in ("modjson.c", "modre.c"):
        return True
    if len(parts) >= 3 and parts[0] == "lib" and parts[1] == "re1.5":
        return True
    return len(parts) == 1 and parts[0] in ("LICENSE", "README.md")


QJS_EXCLUDED = frozenset({"qjs.c", "qjsc.c", "quickjs-libc.c", "quickjs-libc.h", "run-test262.c"})
QJS_EXTRA = frozenset({"LICENSE", "VERSION", "Changelog", "Makefile"})


def qjs_wanted(rel: PurePosixPath) -> bool:
    """Spec §2.7: top-level regular *.c/*.h except the programs, quickjs-libc and
    unicode_gen*, plus LICENSE, VERSION, Changelog, Makefile. No subdirectories."""
    parts = rel.parts
    if len(parts) != 1:
        return False
    name = parts[0]
    if name in QJS_EXTRA:
        return True
    if not (name.endswith(".c") or name.endswith(".h")):
        return False
    if name in QJS_EXCLUDED or name.startswith("unicode_gen"):
        return False
    return True


# --------------------------------------------------------------------------- runtimes

@dataclass(frozen=True)
class Runtime:
    name: str
    version: str
    url: str
    archive: str
    tar_mode: str
    upstream: Path
    wanted: Callable[[PurePosixPath], bool]


RUNTIMES: dict[str, Runtime] = {
    "micropython": Runtime(
        name="micropython",
        version="1.24.1",
        url="https://github.com/micropython/micropython/archive/refs/tags/v1.24.1.tar.gz",
        archive="micropython-1.24.1.tar.gz",
        tar_mode="r:gz",
        upstream=RUNTIMES_DIR / "micropython" / "upstream",
        wanted=mp_wanted,
    ),
    "quickjs": Runtime(
        name="quickjs",
        version="2025-04-26",
        url="https://bellard.org/quickjs/quickjs-2025-04-26.tar.xz",
        archive="quickjs-2025-04-26.tar.xz",
        tar_mode="r:xz",
        upstream=RUNTIMES_DIR / "quickjs" / "upstream",
        wanted=qjs_wanted,
    ),
}
ORDER = ("micropython", "quickjs")


# --------------------------------------------------------------------------- helpers

def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def download(url: str, dest: Path) -> None:
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(dest.suffix + ".part")
    print(f"[fetch] downloading {url}")
    req = urllib.request.Request(url, headers={"User-Agent": "ttos-fetch-runtimes"})
    try:
        with urllib.request.urlopen(req, timeout=120) as resp, tmp.open("wb") as out:
            shutil.copyfileobj(resp, out)
    except BaseException:
        if tmp.exists():
            tmp.unlink()
        raise
    tmp.replace(dest)
    print(f"[fetch] saved {dest} ({dest.stat().st_size} bytes)")


CRATE_PREFIX = "crate:"


def read_lock() -> dict[tuple[str, str], str]:
    """Runtime entries of runtimes.lock. Every line has exactly 3 fields
    ("<name> <version> sha256=<hex>"). Lines named "crate:<name>" pin the vendored
    Rust crates (spec rev 6 §2.8, owner rust_drivers); they are format-checked
    and then ignored here."""
    entries: dict[tuple[str, str], str] = {}
    if not LOCK_FILE.is_file():
        return entries
    for raw in LOCK_FILE.read_text(encoding="ascii").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) != 3 or not parts[2].startswith("sha256="):
            raise SystemExit(f"[fetch] malformed line in {LOCK_FILE}: {raw!r}")
        if parts[0].startswith(CRATE_PREFIX):
            continue
        entries[(parts[0], parts[1])] = parts[2][len("sha256="):].lower()
    return entries


def append_lock(name: str, version: str, digest: str) -> None:
    LOCK_FILE.parent.mkdir(parents=True, exist_ok=True)
    existing = LOCK_FILE.read_text(encoding="ascii") if LOCK_FILE.is_file() else ""
    if existing and not existing.endswith("\n"):
        existing += "\n"
    LOCK_FILE.write_text(existing + f"{name} {version} sha256={digest}\n", encoding="ascii")


def extract(rt: Runtime, archive: Path) -> int:
    dest = rt.upstream
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    dest_resolved = dest.resolve()
    count = 0
    with tarfile.open(archive, rt.tar_mode) as tar:
        for member in tar.getmembers():
            if not member.isfile():
                continue
            parts = PurePosixPath(member.name).parts
            if len(parts) < 2:
                continue
            rel = PurePosixPath(*parts[1:])   # strip "<name>-<version>/"
            if ".." in rel.parts or rel.is_absolute() or any("\\" in p or ":" in p for p in rel.parts):
                continue
            if not rt.wanted(rel):
                continue
            target = dest.joinpath(*rel.parts)
            if dest_resolved not in target.resolve().parents:
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            src = tar.extractfile(member)
            if src is None:
                continue
            with src, target.open("wb") as out:
                shutil.copyfileobj(src, out)
            count += 1
    return count


def process(rt: Runtime, downloads: Path) -> int:
    print(f"[fetch] === {rt.name} {rt.version} ===")
    archive = downloads / rt.archive
    if archive.is_file():
        print(f"[fetch] using cached {archive}")
    else:
        try:
            download(rt.url, archive)
        except Exception as exc:  # network errors, HTTP errors
            print(f"[fetch] download failed: {exc}", file=sys.stderr)
            return 1

    digest = sha256_file(archive)
    recorded = read_lock().get((rt.name, rt.version))
    if recorded is None:
        append_lock(rt.name, rt.version, digest)
        print(f"[fetch] TOFU: hash recorded ({rt.name} {rt.version} sha256={digest})")
    elif recorded != digest:
        print(f"[fetch] SHA-256 mismatch for {archive}:\n  expected {recorded}\n  got      {digest}",
              file=sys.stderr)
        return 1
    else:
        print(f"[fetch] SHA-256 ok ({digest})")

    try:
        n = extract(rt, archive)
    except (tarfile.TarError, OSError, EOFError) as exc:
        print(f"[fetch] extraction failed: {exc}", file=sys.stderr)
        return 1
    (rt.upstream / "VERSION").write_text(rt.version, encoding="ascii")
    print(f"[fetch] extracted {n} files to {rt.upstream}")
    return 0


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description="Vendor MicroPython and QuickJS for TTOS (spec §2.6, §2.7)")
    ap.add_argument("--only", choices=ORDER, help="process only this runtime")
    ap.add_argument("--downloads", default=str(ROOT_DIR / "build" / "downloads"),
                    help="download cache directory (default: build/downloads)")
    args = ap.parse_args(argv)

    names = (args.only,) if args.only else ORDER
    downloads = Path(args.downloads)
    for name in names:
        rc = process(RUNTIMES[name], downloads)
        if rc != 0:
            return rc
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
