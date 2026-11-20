#!/usr/bin/env python3
"""TTOS 1.0 - vendor the pinned MicroPython runtime (spec rev 4 §2.6).

This is the only step of the TTOS build that touches the network. It is run
manually (never by build_iso.py); its result is checked into the repository:

    userspace/runtimes/runtimes.lock
    userspace/runtimes/micropython/upstream/{py/**, shared/runtime/gchelper*, LICENSE, README.md, VERSION}

Steps:
 1. Download https://github.com/micropython/micropython/archive/refs/tags/v1.24.1.tar.gz
    to build/downloads/ (skipped if the file already exists).
 2. Verify SHA-256 against userspace/runtimes/runtimes.lock
    ("micropython 1.24.1 sha256=<hex>"). Missing line -> record it (TOFU).
    Mismatch -> exit code 1.
 3. Empty userspace/runtimes/micropython/upstream/ and extract only
    py/**, shared/runtime/gchelper*, LICENSE and README.md.
 4. Write upstream/VERSION with the content "1.24.1".
"""

from __future__ import annotations

import argparse
import hashlib
import shutil
import sys
import tarfile
import urllib.request
from pathlib import Path, PurePosixPath

ROOT_DIR = Path(__file__).resolve().parent.parent

MP_NAME = "micropython"
MP_VERSION = "1.24.1"
MP_URL = f"https://github.com/micropython/micropython/archive/refs/tags/v{MP_VERSION}.tar.gz"
MP_ARCHIVE = f"micropython-{MP_VERSION}.tar.gz"

LOCK_FILE = ROOT_DIR / "userspace" / "runtimes" / "runtimes.lock"
UPSTREAM_DIR = ROOT_DIR / "userspace" / "runtimes" / "micropython" / "upstream"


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
    with urllib.request.urlopen(req, timeout=120) as resp, tmp.open("wb") as out:
        shutil.copyfileobj(resp, out)
    tmp.replace(dest)
    print(f"[fetch] saved {dest} ({dest.stat().st_size} bytes)")


def read_lock() -> dict[tuple[str, str], str]:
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
        entries[(parts[0], parts[1])] = parts[2][len("sha256="):].lower()
    return entries


def append_lock(name: str, version: str, digest: str) -> None:
    LOCK_FILE.parent.mkdir(parents=True, exist_ok=True)
    existing = LOCK_FILE.read_text(encoding="ascii") if LOCK_FILE.is_file() else ""
    if existing and not existing.endswith("\n"):
        existing += "\n"
    LOCK_FILE.write_text(existing + f"{name} {version} sha256={digest}\n", encoding="ascii")


def wanted(rel: PurePosixPath) -> bool:
    """Spec §2.6 step 3: py/**, shared/runtime/gchelper*, LICENSE, README.md."""
    parts = rel.parts
    if not parts:
        return False
    if parts[0] == "py" and len(parts) >= 2:
        return True
    if len(parts) == 3 and parts[0] == "shared" and parts[1] == "runtime" and parts[2].startswith("gchelper"):
        return True
    return len(parts) == 1 and parts[0] in ("LICENSE", "README.md")


def extract(archive: Path, dest: Path) -> int:
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    count = 0
    with tarfile.open(archive, "r:gz") as tar:
        for member in tar.getmembers():
            if not member.isfile():
                continue
            parts = PurePosixPath(member.name).parts
            if len(parts) < 2:
                continue
            rel = PurePosixPath(*parts[1:])   # strip "micropython-1.24.1/"
            if ".." in rel.parts or rel.is_absolute() or not wanted(rel):
                continue
            target = dest.joinpath(*rel.parts)
            target.parent.mkdir(parents=True, exist_ok=True)
            src = tar.extractfile(member)
            if src is None:
                continue
            with src, target.open("wb") as out:
                shutil.copyfileobj(src, out)
            count += 1
    return count


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description="Vendor MicroPython for TTOS (spec §2.6)")
    ap.add_argument("--downloads", default=str(ROOT_DIR / "build" / "downloads"),
                    help="download cache directory (default: build/downloads)")
    args = ap.parse_args(argv)

    archive = Path(args.downloads) / MP_ARCHIVE
    if archive.is_file():
        print(f"[fetch] using cached {archive}")
    else:
        try:
            download(MP_URL, archive)
        except Exception as exc:  # network errors, HTTP errors
            print(f"[fetch] download failed: {exc}", file=sys.stderr)
            return 1

    digest = sha256_file(archive)
    lock = read_lock()
    recorded = lock.get((MP_NAME, MP_VERSION))
    if recorded is None:
        append_lock(MP_NAME, MP_VERSION, digest)
        print(f"[fetch] TOFU: hash recorded ({MP_NAME} {MP_VERSION} sha256={digest})")
    elif recorded != digest:
        print(f"[fetch] SHA-256 mismatch for {archive}:\n  expected {recorded}\n  got      {digest}",
              file=sys.stderr)
        return 1
    else:
        print(f"[fetch] SHA-256 ok ({digest})")

    n = extract(archive, UPSTREAM_DIR)
    (UPSTREAM_DIR / "VERSION").write_text(MP_VERSION, encoding="ascii")
    print(f"[fetch] extracted {n} files to {UPSTREAM_DIR}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
