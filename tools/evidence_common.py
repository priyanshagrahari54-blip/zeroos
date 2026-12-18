#!/usr/bin/env python3
"""Small, shared integrity helpers for ZEROOS evidence gates.

These hashes bind evidence to the current repository/artifacts; they do not
cryptographically authenticate the person or machine that collected it.
"""

from __future__ import annotations

import hashlib
import os
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class EvidenceError(ValueError):
    """An evidence input is malformed, stale, or cannot be checked."""


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    try:
        with path.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                digest.update(chunk)
    except OSError as exc:
        raise EvidenceError(f"cannot read evidence file {path}") from exc
    return digest.hexdigest()


def current_commit() -> str:
    try:
        result = subprocess.run(
            ["git", "rev-parse", "HEAD"], cwd=ROOT, text=True,
            capture_output=True, check=True,
        )
    except (OSError, subprocess.CalledProcessError) as exc:
        raise EvidenceError("cannot determine the current repository commit") from exc
    commit = result.stdout.strip().lower()
    if len(commit) != 40 or any(char not in "0123456789abcdef" for char in commit):
        raise EvidenceError("git returned an invalid full commit SHA")
    return commit


def source_tree_sha256() -> str:
    """Hash tracked plus non-ignored untracked working-tree files deterministically.

    Build outputs and other ignored files are intentionally excluded. File
    names, executable bits, symlink targets, and contents are included so an
    evidence report cannot be reused after a source or documentation edit.
    """
    try:
        result = subprocess.run(
            ["git", "ls-files", "--cached", "--others", "--exclude-standard", "-z"],
            cwd=ROOT, capture_output=True, check=True,
        )
    except (OSError, subprocess.CalledProcessError) as exc:
        raise EvidenceError("cannot enumerate repository source files") from exc

    paths = sorted(set(item for item in result.stdout.split(b"\0") if item))
    digest = hashlib.sha256()
    for raw_path in paths:
        relative = os.fsdecode(raw_path)
        path = ROOT / relative
        digest.update(len(raw_path).to_bytes(8, "big"))
        digest.update(raw_path)
        try:
            if path.is_symlink():
                digest.update(b"L")
                target = os.fsencode(os.readlink(path))
                digest.update(len(target).to_bytes(8, "big"))
                digest.update(target)
            elif path.is_file():
                digest.update(b"F")
                mode = path.stat().st_mode
                digest.update((mode & 0o111).to_bytes(2, "big"))
                size = path.stat().st_size
                digest.update(size.to_bytes(8, "big"))
                with path.open("rb") as stream:
                    for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                        digest.update(chunk)
            else:
                # A tracked file deleted from the working tree still affects
                # the source snapshot and must not disappear from its digest.
                digest.update(b"D")
        except OSError as exc:
            raise EvidenceError(f"cannot hash repository path {relative!r}") from exc
    return digest.hexdigest()


def is_sha256(value: object) -> bool:
    return (
        isinstance(value, str)
        and len(value) == 64
        and all(char in "0123456789abcdef" for char in value)
    )


def is_commit_sha(value: object) -> bool:
    return (
        isinstance(value, str)
        and len(value) == 40
        and all(char in "0123456789abcdef" for char in value)
    )
