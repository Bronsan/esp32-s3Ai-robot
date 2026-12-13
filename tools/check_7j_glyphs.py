#!/usr/bin/env python3
"""Verify every non-ASCII character in the 7J sketch is in the generated font."""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gen_lumi_assets as base

ROOT = Path(__file__).resolve().parent.parent
SRC = (Path(sys.argv[1]) if len(sys.argv) > 1 else
       ROOT / "firmware" / "stage7j_home_settings" / "stage7j_home_settings.ino")
GEN = Path(__file__).resolve().parent / "gen_settings_font.py"

src = SRC.read_text(encoding="utf-8")
src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
src = re.sub(r"//[^\n]*", "", src)
lits = re.findall(r'"((?:[^"\\]|\\.)*)"', src)
want = set()
for s in lits:
    want.update(ch for ch in s if ord(ch) > 127)

allowed = set(base.CHARS)
gen = GEN.read_text(encoding="utf-8")
m = re.search(r"STRINGS = \[(.*?)\]", gen, flags=re.S)
for s in re.findall(r'"([^"]*)"', m.group(1)):
    allowed.update(ch for ch in s if ord(ch) > 127)

missing = sorted(want - allowed, key=ord)
print("runtime CJK chars:", len(want))
print("missing:", "".join(missing) if missing else "none")
