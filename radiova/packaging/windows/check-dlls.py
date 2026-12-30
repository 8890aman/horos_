#!/usr/bin/env python3
"""Fill the staging folder with the DLLs Radiova needs and check every import.

usage: check-dlls.py STAGING OBJDUMP DIR...

Missing DLLs are copied from the DIRs, first match first, so the toolchain's
bin folder must come first: Qt ships an older libc++.dll that lacks functions
the other libraries need. Then every function a DLL imports from another
staged DLL must exist there; otherwise Windows shows an "entry point not
found" box at start.
"""
import pathlib
import re
import shutil
import subprocess
import sys

staging, objdump = pathlib.Path(sys.argv[1]), sys.argv[2]
sources = [pathlib.Path(d) for d in sys.argv[3:]]
RUNTIME = ("libc++.dll", "libunwind.dll", "libwinpthread-1.dll", "libomp.dll")

for name in RUNTIME:
    if (sources[0] / name).exists():
        shutil.copy2(sources[0] / name, staging / name)


def read(path):
    text = subprocess.run([objdump, "-p", str(path)], capture_output=True, text=True, check=True).stdout
    imports, exports, current = {}, set(), None
    in_exports = False
    for line in text.splitlines():
        if match := re.match(r"\s*DLL Name:\s*(\S+)", line):
            current, in_exports = match[1].lower(), False
            imports.setdefault(current, set())
        elif "Export Table:" in line:
            current, in_exports = None, True
        elif in_exports:
            if match := re.match(r"\s*\d+\s+0x[0-9a-f]+\s+(\S+)", line):
                exports.add(match[1])
        elif current and (match := re.match(r"\s+(?:[0-9a-f]+\s+)?\d+\s+(\S+)\s*$", line)):
            imports[current].add(match[1])
    return imports, exports


tables, missing = {}, set()
queue = [p for p in staging.rglob("*") if p.suffix.lower() in (".exe", ".dll")]
while queue:
    path = queue.pop()
    tables[path] = read(path)
    for name in tables[path][0]:
        if any(p.name.lower() == name for p in [*tables, *queue]):
            continue
        for folder in sources:
            found = next((p for p in folder.glob("*.dll") if p.name.lower() == name), None)
            if found:
                shutil.copy2(found, staging / found.name)
                queue.append(staging / found.name)
                print("added", found.name)
                break
        else:
            missing.add(name)

exports = {p.name.lower(): t[1] for p, t in tables.items()}
checked, broken = 0, []
for path, (imports, _) in tables.items():
    for name, functions in imports.items():
        if name in exports:
            checked += len(functions)
            broken += [f"{path.name} needs {f} from {name}" for f in functions - exports[name]]
print(f"{len(tables)} files, {checked} imports checked, {len(broken)} broken")
print("from Windows itself:", " ".join(sorted(missing)))
print("\n".join(broken[:40]))
sys.exit(1 if broken or not checked else 0)
