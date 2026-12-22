#!/usr/bin/env python3
"""Puts the app's sample library into the .exe: writes resources.rc and samples_list.h.

  gen_resources.py CREATOR_REPO OUT_DIR
"""
import sys
from pathlib import Path

samples = Path(sys.argv[1], "android/app/src/main/assets/samples").resolve()
out = Path(sys.argv[2])
out.mkdir(parents=True, exist_ok=True)
files = sorted(p for p in samples.rglob("*") if p.is_file())
assert files, f"no samples under {samples}"
rc = [f'1 24 "{Path(__file__).with_name("app.manifest").resolve().as_posix()}"']
h = ["static const struct { const char* res; const char* path; } kSamples[] = {"]
for i, f in enumerate(files):
    rc.append(f'S{i} RCDATA "{f.as_posix()}"')
    h.append(f'    {{"S{i}", "{f.relative_to(samples).as_posix()}"}},')
h.append("};")
(out / "resources.rc").write_text("\n".join(rc) + "\n", encoding="utf-8")
(out / "samples_list.h").write_text("\n".join(h) + "\n", encoding="utf-8")
print(f"{len(files)} samples, {sum(f.stat().st_size for f in files)} B")
