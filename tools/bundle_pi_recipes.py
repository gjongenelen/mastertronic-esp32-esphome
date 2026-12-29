#!/usr/bin/env python3
"""Build a read-only recipe library for the ESP32 and the native simulator."""
import argparse
import json
from pathlib import Path
import re


def generate(root):
    rows = []
    # Keep the original selection on dashboards with no recipe selected yet.
    for path in sorted((root / "recipes").glob("*.mt"), key=lambda p: (p.stem != "salifert-kh", p.name)):
        if not re.fullmatch(r"[a-z][a-z0-9_-]{0,47}", path.stem):
            raise ValueError(f"Invalid recipe filename {path.name}")
        source = path.read_text(encoding="utf-8-sig")
        if not 0 < len(source.encode()) <= 6144 or "\x00" in source:
            raise ValueError(f"Invalid recipe size or NUL in {path.name}")
        lines = "\n   ".join(json.dumps(s, ensure_ascii=False) for s in source.splitlines(True))
        rows.append('  {"' + path.stem + '",\n   ' + lines + '},')
    if not rows:
        raise ValueError("No recipe files found")
    return """// Generated from recipes/*.mt by tools/bundle_pi_recipes.py.
#pragma once
namespace mastertronic::recipe {
struct BuiltinFile { const char *id; const char *source; };
inline constexpr BuiltinFile builtin_files[] = {
""" + "\n".join(rows) + "\n};\n}  // namespace mastertronic::recipe\n"


def write_header(root, dest):
    text = generate(root)
    dest.parent.mkdir(parents=True, exist_ok=True)
    if not dest.exists() or dest.read_text(encoding="utf-8") != text:
        dest.write_text(text, encoding="utf-8")


if "Import" in globals():  # PlatformIO pre-build hook, runs before dependency scanning.
    Import("env")
    project = Path(env.subst("$PROJECT_DIR"))
    write_header(project.parents[3], project / "src/mastertronic_pi_builtin.h")
elif __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="check the native test header")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    output = root / "build/mastertronic-pi/mastertronic_pi_builtin.h"
    if args.check:
        if not output.exists() or generate(root) != output.read_text(encoding="utf-8"):
            raise SystemExit("Run python3 tools/bundle_pi_recipes.py first")
    else:
        write_header(root, output)
