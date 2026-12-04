"""Check that the CMake project version and user-facing release docs agree."""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: release_metadata.py <project-root> <expected-version>", file=sys.stderr)
        return 2

    root = Path(sys.argv[1]).resolve()
    expected = sys.argv[2]
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    match = re.search(r"project\(tf\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)", cmake)
    if not match or match.group(1) != expected:
        print(f"CMake project version mismatch: expected {expected}, got {match.group(1) if match else 'missing'}")
        return 1

    checks = {
        "README.md": rf"当前版本\s+\*\*{re.escape(expected)}（M3）\*\*",
        "使用手册.md": rf"适用版本：tf {re.escape(expected)}",
        "src/version.h.in": r"TF_VERSION_STRING",
    }
    failed = False
    for filename, pattern in checks.items():
        path = root / filename
        if not path.exists() or re.search(pattern, path.read_text(encoding="utf-8")) is None:
            print(f"release metadata check failed: {filename}")
            failed = True

    presets = root / "CMakePresets.json"
    try:
        data = json.loads(presets.read_text(encoding="utf-8"))
        names = {p["name"] for p in data.get("configurePresets", [])}
        if not {"windows-msvc-release", "windows-msvc-debug"}.issubset(names):
            raise ValueError("required Windows build presets are missing")
    except (OSError, ValueError, KeyError, json.JSONDecodeError) as exc:
        print(f"preset validation failed: {exc}")
        failed = True

    if failed:
        return 1
    print(f"release metadata OK: tf {expected}, docs and presets are synchronized")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
