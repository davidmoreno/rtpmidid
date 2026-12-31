#!/usr/bin/env python3
"""Check for and update the vendored cpp-httplib single header.

Usage:
    scripts/update-httplib.py check [--json]
    scripts/update-httplib.py update [--tag v0.73.0]

`check` exits 0 when the vendored header is up to date, 1 when a newer release
is available, and 2 on error.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import sys
import urllib.error
import urllib.request
from pathlib import Path

REPO = "yhirose/cpp-httplib"
VENDOR_DIR = Path(__file__).resolve().parent.parent / "third_party" / "cpp-httplib"
HEADER = VENDOR_DIR / "httplib.h"
LICENSE = VENDOR_DIR / "LICENSE"
VERSION_RE = re.compile(r'#define CPPHTTPLIB_VERSION "([^"]+)"')
TAG_RE = re.compile(r"^[A-Za-z0-9._-]+$")


def read_vendored_version() -> str:
    match = VERSION_RE.search(HEADER.read_text(encoding="utf-8"))
    if not match:
        raise RuntimeError(f"CPPHTTPLIB_VERSION not found in {HEADER}")
    return match.group(1)


def version_tuple(version: str) -> tuple[int, ...]:
    cleaned = version.strip().lstrip("v")
    parts = []
    for part in cleaned.split("."):
        digits = re.match(r"\d+", part)
        if not digits:
            raise ValueError(f"invalid version: {version}")
        parts.append(int(digits.group(0)))
    return tuple(parts)


def request_bytes(url: str) -> bytes:
    headers = {
        "User-Agent": "rtpmidid-httplib-update-check",
        "Accept": "application/vnd.github+json",
    }
    token = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN")
    if token:
        headers["Authorization"] = f"Bearer {token}"
    request = urllib.request.Request(url, headers=headers)
    try:
        with urllib.request.urlopen(request, timeout=30) as response:
            return response.read()
    except urllib.error.HTTPError as error:
        detail = error.read().decode("utf-8", errors="replace")[:300]
        raise RuntimeError(f"HTTP {error.code} fetching {url}: {detail}") from error
    except urllib.error.URLError as error:
        raise RuntimeError(f"Error fetching {url}: {error.reason}") from error


def fetch_latest_tag() -> str:
    payload = json.loads(
        request_bytes(f"https://api.github.com/repos/{REPO}/releases/latest")
    )
    tag = payload.get("tag_name")
    if not isinstance(tag, str) or not tag:
        raise RuntimeError(f"no tag_name in latest release response: {payload}")
    return tag


def latest_version() -> tuple[str, str]:
    tag = fetch_latest_tag()
    return tag, tag.lstrip("v")


def cmd_check(args: argparse.Namespace) -> int:
    vendored = read_vendored_version()
    tag, latest = latest_version()
    update_available = version_tuple(latest) > version_tuple(vendored)
    if args.json:
        print(
            json.dumps(
                {
                    "vendored": vendored,
                    "latest": latest,
                    "latest_tag": tag,
                    "update_available": update_available,
                }
            )
        )
    else:
        print(f"vendored: {vendored}")
        print(f"latest:   {latest} ({tag})")
        if update_available:
            print(
                "status:   update available: "
                f"run scripts/update-httplib.py update"
            )
        else:
            print("status:   up to date")
    return 1 if update_available else 0


def cmd_update(args: argparse.Namespace) -> int:
    vendored = read_vendored_version()
    tag = args.tag
    if tag is None:
        tag, expected_version = latest_version()
    else:
        if not TAG_RE.match(tag):
            raise RuntimeError(f"invalid tag name: {tag}")
        expected_version = tag.lstrip("v")

    base = f"https://raw.githubusercontent.com/{REPO}/{tag}"
    header_bytes = request_bytes(f"{base}/httplib.h")
    license_bytes = request_bytes(f"{base}/LICENSE")

    header_text = header_bytes.decode("utf-8")
    match = VERSION_RE.search(header_text)
    if not match:
        raise RuntimeError("downloaded httplib.h has no CPPHTTPLIB_VERSION")
    if match.group(1) != expected_version:
        raise RuntimeError(
            f"tag {tag} header reports version {match.group(1)}, "
            f"expected {expected_version}"
        )
    if b"MIT License" not in license_bytes and b"The MIT License" not in license_bytes:
        raise RuntimeError("downloaded LICENSE does not look like the MIT license")

    for path, content in ((HEADER, header_bytes), (LICENSE, license_bytes)):
        tmp = path.with_suffix(path.suffix + ".tmp")
        tmp.write_bytes(content)
        tmp.replace(path)

    checksum = hashlib.sha256(header_bytes).hexdigest()
    print(f"updated cpp-httplib {vendored} -> {match.group(1)} (tag {tag})")
    print(f"sha256(httplib.h) = {checksum}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="command", required=True)

    check = subparsers.add_parser("check", help="check for a newer release")
    check.add_argument("--json", action="store_true", help="print JSON")
    check.set_defaults(func=cmd_check)

    update = subparsers.add_parser("update", help="download and vendor a release")
    update.add_argument("--tag", help="release tag (default: latest)")
    update.set_defaults(func=cmd_update)

    args = parser.parse_args()
    try:
        return args.func(args)
    except Exception as error:  # noqa: BLE001 - CLI boundary
        print(f"error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
