#!/usr/bin/env python3

# update-copyright-year.py
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2026 Caden Finley
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.

"""Update Caden Finley copyright years across tracked repository files."""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
from pathlib import Path, PureWindowsPath
import re
import subprocess
import sys

COPYRIGHT_PATTERN = re.compile(r"([Cc]opyright \(c\) |© )(\d{4})( Caden Finley)")
# The startup title puts the year after the name.
TITLE_PATTERN = re.compile(r"(Caden J Finley \(c\) )\d{4}")


def validate_year(value: str) -> str:
    if not re.fullmatch(r"\d{4}", value) or int(value) < 2020:
        raise argparse.ArgumentTypeError("year must be a 4-digit year >= 2020")
    return value


def validate_exclude(value: str) -> str:
    normalized = value.replace("\\", "/")
    if normalized.startswith("/") or PureWindowsPath(value).drive:
        raise argparse.ArgumentTypeError(
            "exclude path must be a non-empty relative path inside the repository"
        )
    while normalized.startswith("./"):
        normalized = normalized[2:]
    normalized = normalized.rstrip("/")
    parts = [part for part in normalized.split("/") if part and part != "."]
    if not parts or ".." in parts:
        raise argparse.ArgumentTypeError(
            "exclude path must be a non-empty relative path inside the repository"
        )
    return "/".join(parts)


def is_excluded(rel_path: str, excludes: tuple[str, ...]) -> bool:
    for prefix in excludes:
        if rel_path == prefix or rel_path.startswith(f"{prefix}/"):
            return True
    return False


def tracked_files(repo: Path, excludes: tuple[str, ...] = ()) -> list[Path]:
    raw = subprocess.check_output(["git", "ls-files", "-z"], cwd=repo)
    normalized_excludes = tuple(validate_exclude(item) for item in excludes)
    paths = []
    for entry in raw.split(b"\x00"):
        if not entry:
            continue
        rel_path = entry.decode("utf-8")
        if normalized_excludes and is_excluded(rel_path, normalized_excludes):
            continue
        path = repo / rel_path
        if path.is_symlink() or not path.is_file():
            continue
        paths.append(path)
    return paths


def update_text(text: str, year: str) -> tuple[str, int]:
    text, notices = COPYRIGHT_PATTERN.subn(rf"\g<1>{year}\g<3>", text)
    text, titles = TITLE_PATTERN.subn(rf"\g<1>{year}", text)
    return text, notices + titles


def update_repository(
    repo: Path,
    year: str,
    *,
    write: bool,
    excludes: tuple[str, ...] = (),
) -> list[Path]:
    changed: list[Path] = []
    for path in tracked_files(repo, excludes=excludes):
        data = path.read_bytes()
        if b"\x00" in data:
            continue
        try:
            text = data.decode("utf-8")
        except UnicodeDecodeError:
            continue
        updated, count = update_text(text, year)
        if count == 0 or updated == text:
            continue
        changed.append(path)
        if write:
            path.write_bytes(updated.encode("utf-8"))
    return changed


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    default_year = str(datetime.now(timezone.utc).year)
    default_repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(
        description="Update Caden Finley copyright years across tracked files."
    )
    parser.add_argument(
        "--year",
        type=validate_year,
        default=default_year,
        help=f"Target 4-digit copyright year (default: {default_year}).",
    )
    parser.add_argument(
        "--repo",
        type=Path,
        default=default_repo,
        help="Path to the git repository root.",
    )
    parser.add_argument(
        "--exclude",
        type=validate_exclude,
        action="append",
        default=[],
        metavar="PATH",
        help="Exclude a relative file or directory prefix (repeatable).",
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--check",
        action="store_true",
        help="Exit non-zero if any tracked file needs a copyright year update.",
    )
    mode.add_argument(
        "--dry-run",
        action="store_true",
        help="Report files that would change without modifying them.",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    repo = args.repo.resolve()
    write = not (args.check or args.dry_run)
    changed = update_repository(repo, args.year, write=write, excludes=tuple(args.exclude))

    if args.check:
        if changed:
            print(f"{len(changed)} file(s) need copyright year update to {args.year}:")
            for path in changed:
                print(path.relative_to(repo).as_posix())
            return 1
        print(f"All copyright notices already use {args.year}.")
        return 0

    if args.dry_run:
        print(f"Would update {len(changed)} file(s) to {args.year}.")
        return 0

    print(f"Updated {len(changed)} file(s) to {args.year}.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
