#!/usr/bin/env python3
"""Back up WLED configuration and presets without printing their contents."""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import urllib.error
import urllib.parse
import urllib.request


DEFAULT_BACKUP_DIR = Path.home() / "Library" / "Application Support" / "DrLove" / "WLEDBackups"


def fetch(url: str, timeout: float) -> bytes:
    request = urllib.request.Request(url, headers={"User-Agent": "DrLove-WLEDBackup/1.0"})
    with urllib.request.urlopen(request, timeout=timeout) as response:
        if response.status != 200:
            raise RuntimeError(f"HTTP {response.status} for {urllib.parse.urlsplit(url).path}")
        return response.read()


def backup(base_url: str, backup_dir: Path, timeout: float = 10.0) -> Path:
    base_url = base_url.rstrip("/")
    config = fetch(f"{base_url}/json/cfg", timeout)
    presets_query = urllib.parse.urlencode({"func": "download", "path": "/presets.json"})
    presets = fetch(f"{base_url}/edit?{presets_query}", timeout)

    try:
        if not isinstance(json.loads(config), dict):
            raise ValueError("configuration root is not an object")
        if not isinstance(json.loads(presets), dict):
            raise ValueError("presets root is not an object")
    except (UnicodeDecodeError, json.JSONDecodeError, ValueError) as exc:
        raise RuntimeError("WLED returned invalid JSON; no backup was written") from exc

    timestamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    backup_dir.mkdir(parents=True, exist_ok=True, mode=0o700)
    os.chmod(backup_dir, 0o700)
    target = backup_dir / timestamp
    target.mkdir(mode=0o700)

    files = {"cfg.json": config, "presets.json": presets}
    checksums: list[str] = []
    for name, content in files.items():
        path = target / name
        path.write_bytes(content)
        os.chmod(path, 0o600)
        checksums.append(f"{hashlib.sha256(content).hexdigest()}  {name}")

    manifest = (
        f"Created UTC: {timestamp}\n"
        f"Source: {base_url}\n"
        + "\n".join(checksums)
        + "\n"
    )
    manifest_path = target / "manifest.txt"
    manifest_path.write_text(manifest, encoding="utf-8")
    os.chmod(manifest_path, 0o600)
    return target


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--url", default="http://drlove.local", help="WLED base URL (default: http://drlove.local)")
    parser.add_argument("--output", type=Path, default=DEFAULT_BACKUP_DIR, help="private backup directory")
    parser.add_argument("--timeout", type=float, default=10.0, help="HTTP timeout in seconds")
    args = parser.parse_args()

    try:
        target = backup(args.url, args.output, args.timeout)
    except (OSError, urllib.error.URLError, RuntimeError) as exc:
        parser.exit(1, f"Backup failed: {exc}\n")

    print(f"WLED backup saved: {target}")
    print("Contains configuration and presets; keep this folder private.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
