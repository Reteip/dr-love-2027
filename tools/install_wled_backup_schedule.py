#!/usr/bin/env python3
"""Install or remove a weekly macOS LaunchAgent for WLED backups."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import plistlib
import subprocess
import sys


LABEL = "com.reteip.drlove-wled-backup"
PLIST_PATH = Path.home() / "Library" / "LaunchAgents" / f"{LABEL}.plist"
LOG_DIR = Path.home() / "Library" / "Logs"
SCRIPT = Path(__file__).with_name("wled_backup.py").resolve()
BACKUP_DIR = Path.home() / "Library" / "Application Support" / "DrLove" / "WLEDBackups"


def install(url: str) -> None:
    PLIST_PATH.parent.mkdir(parents=True, exist_ok=True)
    LOG_DIR.mkdir(parents=True, exist_ok=True)
    BACKUP_DIR.mkdir(parents=True, exist_ok=True, mode=0o700)
    os.chmod(BACKUP_DIR, 0o700)

    config = {
        "Label": LABEL,
        "ProgramArguments": [sys.executable, str(SCRIPT), "--url", url],
        "StartCalendarInterval": {"Weekday": 0, "Hour": 4, "Minute": 10},
        "RunAtLoad": False,
        "StandardOutPath": str(LOG_DIR / "DrLove-WLED-backup.log"),
        "StandardErrorPath": str(LOG_DIR / "DrLove-WLED-backup-error.log"),
    }
    with PLIST_PATH.open("wb") as file:
        plistlib.dump(config, file)
    os.chmod(PLIST_PATH, 0o600)

    domain = f"gui/{os.getuid()}"
    subprocess.run(["launchctl", "bootout", domain, str(PLIST_PATH)], check=False, capture_output=True)
    subprocess.run(["launchctl", "bootstrap", domain, str(PLIST_PATH)], check=True)
    print(f"Weekly Sunday 04:10 WLED backups enabled: {BACKUP_DIR}")


def uninstall() -> None:
    if not PLIST_PATH.exists():
        print("No WLED backup schedule is installed.")
        return
    domain = f"gui/{os.getuid()}"
    subprocess.run(["launchctl", "bootout", domain, str(PLIST_PATH)], check=False, capture_output=True)
    PLIST_PATH.unlink()
    print("WLED backup schedule removed. Existing backups were kept.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--url", default="http://drlove.local", help="WLED base URL for scheduled backups")
    parser.add_argument("--remove", action="store_true", help="remove the scheduled job; keep existing backups")
    args = parser.parse_args()
    if args.remove:
        uninstall()
    else:
        install(args.url)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
