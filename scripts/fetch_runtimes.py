#!/usr/bin/env python3
"""TTOS 1.0 - vendor the pinned script runtimes, llama2.c and the models
(spec rev 6 §2.6, §2.7, §2.8; spec rev 8 §2.10).

This is the only step of the TTOS build that touches the network. It is run
manually (never by build_iso.py); its result is checked into the repository:

    userspace/runtimes/runtimes.lock
    userspace/runtimes/micropython/upstream/{py/**, shared/runtime/gchelper*,
        extmod/modjson.c, extmod/modre.c, lib/re1.5/**, LICENSE, README.md, VERSION}
    userspace/runtimes/quickjs/upstream/{*.c, *.h (library only), LICENSE,
        VERSION, Changelog, Makefile}

    userspace/runtimes/llama2c/upstream/{run.c, LICENSE, VERSION}
    userspace/models/stories260K/{stories260K.bin, tok512.bin, readme.md}
    userspace/models/NOTICE.txt

Usage:
    python scripts/fetch_runtimes.py [--only micropython|quickjs|llama2c|models|model:<name>]

Without --only the targets micropython, quickjs, llama2c and models are processed
in this order (never the optional "model-opt:" models).
Steps per runtime (micropython, quickjs):
 1. Download the pinned archive to build/downloads/ (skipped if it exists).
 2. Verify SHA-256 against userspace/runtimes/runtimes.lock
    ("<name> <version> sha256=<hex>"). Missing line -> record it (TOFU).
    Mismatch -> exit code 1. "crate:" lines (Rust crates, spec rev 6 §2.8) are
    read and ignored.
 3. Empty the upstream/ directory and extract only the whitelist
    (with path traversal protection).
 4. Write upstream/VERSION.
Steps for llama2c, models and model:<name> (spec rev 8 §2.10, no TOFU):
 1. Download every pinned file of the target to build/downloads/llama2c/<file>
    resp. build/downloads/models/<name>/<file> (skipped if it exists).
 2. Verify SHA-256 against the "file:", "model:" resp. "model-opt:" lines of
    runtimes.lock. A missing line or a mismatch -> exit code 1, nothing is copied.
 3. Copy "file:llama2c/*" to userspace/runtimes/llama2c/upstream/ and
    "model:<m>/*" to userspace/models/<m>/; "model-opt:" files stay in
    build/downloads/models/<name>/. Write upstream/VERSION resp. NOTICE.txt.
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
MODELS_DIR = ROOT_DIR / "userspace" / "models"
LLAMA2C_UPSTREAM = RUNTIMES_DIR / "llama2c" / "upstream"
USER_AGENT = "ttos-build/1.0"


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
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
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


# --------------------------------------------------------------------------- llama2.c & models

LLAMA2C_COMMIT = "350e04fe35433e6d2941dce5a1f53308f87058eb"
LLAMA2C_DATE = "2024-05-29"
TINYLLAMAS_REV = "0bd21da7698eaf29a0d7de3992de8a46ef624add"
LLAMA2C_RAW = "https://raw.githubusercontent.com/karpathy/llama2.c/{version}/{path}"
TINYLLAMAS_RAW = "https://huggingface.co/karpathy/tinyllamas/resolve/{version}/{path}"

# Source of every pinned file (spec rev 8 §0.1): lock name -> (URL template,
# path inside the repository). The version column of the lock line fills
# the <commit>/<rev> placeholder.
PINNED_SOURCES: dict[str, tuple[str, str]] = {
    "file:llama2c/run.c": (LLAMA2C_RAW, "run.c"),
    "file:llama2c/LICENSE": (LLAMA2C_RAW, "LICENSE"),
    "model:stories260K/stories260K.bin": (TINYLLAMAS_RAW, "stories260K/stories260K.bin"),
    "model:stories260K/tok512.bin": (TINYLLAMAS_RAW, "stories260K/tok512.bin"),
    "model:stories260K/readme.md": (TINYLLAMAS_RAW, "stories260K/readme.md"),
    "model-opt:stories15M/stories15M.bin": (TINYLLAMAS_RAW, "stories15M.bin"),
    "model-opt:stories15M/tokenizer.bin": (LLAMA2C_RAW, "tokenizer.bin"),
}
PINNED_PREFIXES = ("file:", "model:", "model-opt:")
TARGETS = ("micropython", "quickjs", "llama2c", "models")

NOTICE_TEXT = (
    "TTOS 1.0 - vendored language models (userspace/models/)\n"
    "=========================================================\n"
    "\n"
    "stories260K (stories260K.bin, tok512.bin, readme.md)\n"
    "  Origin   : https://huggingface.co/karpathy/tinyllamas (directory stories260K/)\n"
    f"  Revision : {TINYLLAMAS_REV}\n"
    "  License  : MIT (according to the model card of karpathy/tinyllamas;\n"
    "             the repository has no separate LICENSE file)\n"
    "  Training : TinyStories (roneneldan/TinyStories), CDLA-Sharing-1.0,\n"
    "             arXiv:2305.07759\n"
    "  Hashes   : SHA-256 pinned in userspace/runtimes/runtimes.lock (\"model:\" lines)\n"
    "\n"
    "stories15M (optional, never part of the repository)\n"
    "  stories15M wird nur bei Bedarf nach build/downloads/models/ geladen:\n"
    "      python scripts/fetch_runtimes.py --only model:stories15M\n"
    f"  Origin   : https://huggingface.co/karpathy/tinyllamas (stories15M.bin, revision\n"
    f"             {TINYLLAMAS_REV}) and tokenizer.bin of llama2.c\n"
    f"             commit {LLAMA2C_COMMIT}\n"
    "  License  : MIT (model card), training data TinyStories (CDLA-Sharing-1.0)\n"
    "\n"
    "Engine: llama2.c (https://github.com/karpathy/llama2.c), commit\n"
    f"{LLAMA2C_COMMIT}, MIT, see userspace/runtimes/llama2c/upstream/LICENSE.\n"
)


def read_pinned() -> dict[str, tuple[str, str]]:
    """"file:", "model:" and "model-opt:" lines of runtimes.lock:
    lock name -> (version, sha256)."""
    pinned: dict[str, tuple[str, str]] = {}
    if not LOCK_FILE.is_file():
        return pinned
    for raw in LOCK_FILE.read_text(encoding="ascii").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) != 3 or not parts[2].startswith("sha256="):
            raise SystemExit(f"[fetch] malformed line in {LOCK_FILE}: {raw!r}")
        if parts[0].startswith(PINNED_PREFIXES):
            pinned[parts[0]] = (parts[1], parts[2][len("sha256="):].lower())
    return pinned


def split_lock_name(lock_name: str) -> tuple[str, str, str]:
    """"model:stories260K/tok512.bin" -> ("model", "stories260K", "tok512.bin")."""
    prefix, _, rest = lock_name.partition(":")
    group, _, file_name = rest.partition("/")
    if not group or not file_name or "/" in file_name or file_name in (".", ".."):
        raise SystemExit(f"[fetch] invalid pinned name {lock_name!r}")
    return prefix, group, file_name


def target_names(target: str) -> list[str]:
    """Lock names a target needs (spec rev 8 §2.10). Every one of them must be
    present in runtimes.lock; there is no trust on first use."""
    if target == "llama2c":
        return [n for n in PINNED_SOURCES if n.startswith("file:llama2c/")]
    if target == "models":
        return [n for n in PINNED_SOURCES if n.startswith("model:")]
    if target.startswith("model:"):
        model = target[len("model:"):]
        return [n for n in PINNED_SOURCES if n.startswith(f"model-opt:{model}/")]
    return []


def process_pinned(target: str, downloads: Path) -> int:
    print(f"[fetch] === {target} ===")
    names = target_names(target)
    if not names:
        print(f"[fetch] no pinned files known for {target!r}", file=sys.stderr)
        return 1
    pinned = read_pinned()

    verified: list[tuple[str, Path]] = []
    for name in names:
        entry = pinned.get(name)
        if entry is None:
            print(f"[fetch] {name}: line missing in {LOCK_FILE} (no TOFU)", file=sys.stderr)
            return 1
        version, expected = entry
        prefix, group, file_name = split_lock_name(name)
        dest_dir = downloads / group if prefix == "file" else downloads / "models" / group
        dest = dest_dir / file_name
        if dest.is_file():
            print(f"[fetch] using cached {dest}")
        else:
            template, path = PINNED_SOURCES[name]
            try:
                download(template.format(version=version, path=path), dest)
            except Exception as exc:  # network errors, HTTP errors
                print(f"[fetch] download failed: {exc}", file=sys.stderr)
                return 1
        digest = sha256_file(dest)
        if digest != expected:
            print(f"[fetch] SHA-256 mismatch for {dest}:\n  expected {expected}\n  got      {digest}",
                  file=sys.stderr)
            return 1
        print(f"[fetch] SHA-256 ok {name} ({digest})")
        verified.append((name, dest))

    # Every file of the target is verified; only now anything is copied.
    for name, src in verified:
        prefix, group, file_name = split_lock_name(name)
        if prefix == "file":
            target_dir = LLAMA2C_UPSTREAM
        elif prefix == "model":
            target_dir = MODELS_DIR / group
        else:
            continue   # model-opt: stays in build/downloads/models/<name>/
        target_dir.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, target_dir / file_name)
        print(f"[fetch] copied {file_name} -> {target_dir}")

    if target == "llama2c":
        (LLAMA2C_UPSTREAM / "VERSION").write_bytes(
            f"llama2.c {LLAMA2C_COMMIT} {LLAMA2C_DATE}\n".encode("ascii"))
    elif target == "models":
        (MODELS_DIR / "NOTICE.txt").write_bytes(NOTICE_TEXT.encode("ascii"))
    else:
        print(f"[fetch] {target}: files stay in {downloads / 'models'}")
    return 0


def only_target(value: str) -> str:
    if value in TARGETS or target_names(value):
        return value
    raise argparse.ArgumentTypeError(
        f"invalid target {value!r} (micropython, quickjs, llama2c, models, model:<name>)")


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(
        description="Vendor MicroPython, QuickJS, llama2.c and the models for TTOS "
                    "(spec §2.6, §2.7, rev 8 §2.10)")
    ap.add_argument("--only", type=only_target,
                    help="process only this target: micropython, quickjs, llama2c, models, model:<name>")
    ap.add_argument("--downloads", default=str(ROOT_DIR / "build" / "downloads"),
                    help="download cache directory (default: build/downloads)")
    args = ap.parse_args(argv)

    names = (args.only,) if args.only else TARGETS
    downloads = Path(args.downloads)
    for name in names:
        if name in RUNTIMES:
            rc = process(RUNTIMES[name], downloads)
        else:
            rc = process_pinned(name, downloads)
        if rc != 0:
            return rc
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
