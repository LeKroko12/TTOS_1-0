#!/usr/bin/env python3
"""TTOS 1.0 - vendor and verify pinned Rust crates (spec rev 6 §2.8).

Usage:
    python scripts/vendor_crates.py            # online: lock + vendor + update runtimes.lock + verify
    python scripts/vendor_crates.py --verify   # offline: verify Cargo.lock, vendor/ and runtimes.lock
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tomllib
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
RUST_DIR = ROOT_DIR / "rust_modules"
LOCK_FILE = ROOT_DIR / "userspace" / "runtimes" / "runtimes.lock"

MISSING_HINT = (
    "Rust-Crates fehlen: python scripts/vendor_crates.py ausfuehren (einmalig mit Internet)"
)


def _parse_cargo_lock(cargo_lock: Path) -> list[tuple[str, str, str]]:
    """Return sorted list of (name, version, checksum) for registry packages in Cargo.lock."""
    if not cargo_lock.is_file():
        raise RuntimeError(MISSING_HINT)
    try:
        data = tomllib.loads(cargo_lock.read_text(encoding="utf-8"))
    except Exception as exc:
        raise RuntimeError(f"Cargo.lock ungueltig: {exc}") from exc

    pkgs: list[tuple[str, str, str]] = []
    for pkg in data.get("package", []):
        source = pkg.get("source")
        if not source:
            continue
        if not isinstance(source, str) or not source.startswith("registry+"):
            raise RuntimeError(f"Nicht unterstuetzte Crate-Quelle: {pkg.get('name')} ({source})")
        name = pkg.get("name")
        version = pkg.get("version")
        checksum = pkg.get("checksum")
        if not name or not version or not checksum:
            raise RuntimeError(f"Unvollstaendiger Cargo.lock-Eintrag: {name} {version}")
        pkgs.append((str(name), str(version), str(checksum).lower()))

    if not pkgs:
        raise RuntimeError(MISSING_HINT)

    pkgs.sort(key=lambda item: (item[0], item[1]))
    return pkgs


def _read_crate_hashes(lock_file: Path) -> dict[tuple[str, str], str]:
    """Read only crate:<name> <version> sha256=<hex> lines from runtimes.lock."""
    entries: dict[tuple[str, str], str] = {}
    if not lock_file.is_file():
        return entries
    for raw in lock_file.read_text(encoding="ascii").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if not parts[0].startswith("crate:"):
            continue
        if len(parts) != 3 or not parts[2].startswith("sha256="):
            raise RuntimeError(f"Ungueltige crate:-Zeile in {lock_file}: {raw!r}")
        crate_name = parts[0][len("crate:"):]
        version = parts[1]
        digest = parts[2][len("sha256="):].lower()
        entries[(crate_name, version)] = digest
    return entries


def _append_crate_lock(lock_file: Path, name: str, version: str, digest: str) -> None:
    """Append a single crate: line to runtimes.lock without touching any other line."""
    lock_file.parent.mkdir(parents=True, exist_ok=True)
    if lock_file.is_file():
        raw = lock_file.read_bytes()
        needs_nl = len(raw) > 0 and not raw.endswith(b"\n")
    else:
        needs_nl = False
    line = f"crate:{name} {version} sha256={digest.lower()}\n".encode("ascii")
    with lock_file.open("ab") as f:
        if needs_nl:
            f.write(b"\n")
        f.write(line)


def verify_offline(rust_dir: Path, lock_file: Path) -> list[tuple[str, str]]:
    """Check that rust_dir/Cargo.lock, rust_dir/vendor/ and the crate: lines of lock_file agree.

    rust_dir  : <repo>/rust_modules
    lock_file : <repo>/userspace/runtimes/runtimes.lock
    returns   : sorted list of (name, version) of all vendored registry crates
    raises    : RuntimeError with a one-line hint, e.g.
                "Rust-Crates fehlen: python scripts/vendor_crates.py ausfuehren (einmalig mit Internet)"
                "Rust-Crate-Hash weicht ab: crate:<name> <version>"
    Checks per registry package of Cargo.lock: vendor/<name>-<version>/ exists, its
    .cargo-checksum.json "package" == Cargo.lock checksum == runtimes.lock sha256.
    Pure Python (json, tomllib or a minimal parser), no network, no cargo invocation.
    """
    rust_dir = Path(rust_dir)
    lock_file = Path(lock_file)
    cargo_lock = rust_dir / "Cargo.lock"
    vendor_dir = rust_dir / "vendor"

    if not cargo_lock.is_file() or not vendor_dir.is_dir() or not lock_file.is_file():
        raise RuntimeError(MISSING_HINT)

    pkgs = _parse_cargo_lock(cargo_lock)
    recorded = _read_crate_hashes(lock_file)

    verified: list[tuple[str, str]] = []
    for name, version, lock_checksum in pkgs:
        crate_dir = vendor_dir / f"{name}-{version}"
        checksum_file = crate_dir / ".cargo-checksum.json"
        if not crate_dir.is_dir() or not checksum_file.is_file():
            raise RuntimeError(MISSING_HINT)

        try:
            cs_data = json.loads(checksum_file.read_text(encoding="utf-8"))
        except Exception as exc:
            raise RuntimeError(
                f"Rust-Crate-Hash weicht ab: crate:{name} {version} (.cargo-checksum.json: {exc})"
            ) from exc

        vendor_pkg_hash = cs_data.get("package")
        if not isinstance(vendor_pkg_hash, str):
            raise RuntimeError(f"Rust-Crate-Hash weicht ab: crate:{name} {version}")
        vendor_pkg_hash = vendor_pkg_hash.lower()

        runtimes_hash = recorded.get((name, version))
        if runtimes_hash is None:
            raise RuntimeError(MISSING_HINT)

        if vendor_pkg_hash != lock_checksum or runtimes_hash != lock_checksum:
            raise RuntimeError(f"Rust-Crate-Hash weicht ab: crate:{name} {version}")

        verified.append((name, version))

    verified.sort()
    return verified


def _find_cargo() -> str:
    found = shutil.which("cargo")
    if found:
        return found
    home_cargo = Path.home() / ".cargo" / "bin" / ("cargo.exe" if os.name == "nt" else "cargo")
    if home_cargo.is_file():
        return str(home_cargo)
    raise RuntimeError("cargo nicht gefunden")


def vendor_online(rust_dir: Path, lock_file: Path) -> int:
    cargo = _find_cargo()
    manifest = rust_dir / "Cargo.toml"
    cargo_lock = rust_dir / "Cargo.lock"
    vendor_dir = rust_dir / "vendor"

    if not manifest.is_file():
        print(f"[vendor] missing {manifest}", file=sys.stderr)
        return 1

    # Run cargo from repository root (no .cargo/config.toml there) so online resolution works.
    repo_root = rust_dir.parent

    if not cargo_lock.is_file():
        print("[vendor] generating rust_modules/Cargo.lock ...")
        res = subprocess.run(
            [cargo, "generate-lockfile", "--manifest-path", str(manifest)],
            cwd=str(repo_root),
            check=False,
        )
        if res.returncode != 0:
            print("[vendor] cargo generate-lockfile failed", file=sys.stderr)
            return res.returncode

    if vendor_dir.exists():
        shutil.rmtree(vendor_dir)

    print("[vendor] vendoring crates into rust_modules/vendor ...")
    res = subprocess.run(
        [
            cargo,
            "vendor",
            "--locked",
            "--versioned-dirs",
            "--manifest-path",
            str(manifest),
            str(vendor_dir),
        ],
        cwd=str(repo_root),
        stdout=subprocess.DEVNULL,
        check=False,
    )
    if res.returncode != 0:
        print("[vendor] cargo vendor failed", file=sys.stderr)
        return res.returncode

    try:
        pkgs = _parse_cargo_lock(cargo_lock)
        recorded = _read_crate_hashes(lock_file)
    except RuntimeError as exc:
        print(f"[vendor] {exc}", file=sys.stderr)
        return 1

    for name, version, checksum in pkgs:
        existing = recorded.get((name, version))
        if existing is None:
            _append_crate_lock(lock_file, name, version, checksum)
            print(f"[vendor] TOFU: hash recorded crate:{name} {version} sha256={checksum}")
        elif existing != checksum:
            print(
                f"[vendor] Rust-Crate-Hash weicht ab: crate:{name} {version}\n"
                f"  expected {existing}\n"
                f"  got      {checksum}",
                file=sys.stderr,
            )
            return 1

    try:
        verified = verify_offline(rust_dir, lock_file)
    except RuntimeError as exc:
        print(f"[vendor] {exc}", file=sys.stderr)
        return 1

    print(f"[vendor] OK: {len(verified)} crates verified")
    return 0


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description="Vendor and verify TTOS Rust crates (spec rev 6 §2.8)")
    ap.add_argument("--verify", action="store_true", help="offline verification only")
    args = ap.parse_args(argv)

    if args.verify:
        try:
            verified = verify_offline(RUST_DIR, LOCK_FILE)
        except RuntimeError as exc:
            print(f"[vendor] {exc}", file=sys.stderr)
            return 1
        print(f"[vendor] OK: {len(verified)} crates verified")
        return 0

    return vendor_online(RUST_DIR, LOCK_FILE)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
