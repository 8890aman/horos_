#!/usr/bin/env bash
# Rebuild and run the DICOM node check against the current PacsNodes sources.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${TMPDIR:-/tmp}/radiova-dicom-nodes-check"
CASES="${1:-4000}"
MOC="$(command -v moc || true)"
if [[ -z "$MOC" && -x /usr/lib/qt6/libexec/moc ]]; then
  MOC=/usr/lib/qt6/libexec/moc
fi
if [[ -z "$MOC" ]]; then
  echo "moc for Qt 6 is required" >&2
  exit 2
fi

mkdir -p "$OUT"
"$MOC" "$ROOT/src/net/PacsNodes.h" -o "$OUT/moc_PacsNodes.cpp"

c++ -O2 -std=c++17 -fPIC \
  $(pkg-config --cflags Qt6Core) \
  -I"$ROOT/src" -I"$OUT" \
  "$ROOT/verify/dicom-nodes/check.cpp" \
  "$ROOT/src/net/PacsNodes.cpp" \
  "$OUT/moc_PacsNodes.cpp" \
  -o "$OUT/check" \
  $(pkg-config --libs Qt6Core)

CHECK_HOME="$OUT/settings"
rm -rf "$CHECK_HOME"
mkdir -p "$CHECK_HOME"
XDG_CONFIG_HOME="$CHECK_HOME" "$OUT/check" "$CASES"
