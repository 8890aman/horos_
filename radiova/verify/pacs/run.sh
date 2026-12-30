#!/usr/bin/env bash
# Send, search and retrieve against an Orthanc PACS on this computer, first
# plain and then encrypted. Everything stays on this computer.
#   ORTHANC=/path/to/Orthanc verify/pacs/run.sh <folder with one DICOM study>
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SCAN="${1:?folder with one DICOM study}"
ORTHANC="${ORTHANC:-$(command -v Orthanc || true)}"
[[ -x "$ORTHANC" ]] || { echo "Orthanc is required: set ORTHANC" >&2; exit 2; }
BUILD="${BUILD:-$ROOT/build}"
cmake --build "$BUILD" --target pacs-check -j"$(nproc)" >/dev/null

WORK="$(mktemp -d)"
PID=
trap '[[ -n "$PID" ]] && kill "$PID" 2>/dev/null; rm -rf "$WORK"' EXIT
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=localhost \
  -keyout "$WORK/key.pem" -out "$WORK/cert.pem" 2>/dev/null
cat "$WORK/cert.pem" "$WORK/key.pem" >"$WORK/both.pem"

STATUS=0
for MODE in plain tls; do
  if [[ $MODE == plain ]]; then PORT=14242 LISTEN=14250 TLS=false; else PORT=14243 LISTEN=14252 TLS=true; fi
  mkdir -p "$WORK/$MODE/pacs"
  cat >"$WORK/$MODE.json" <<JSON
{
  "Name": "check", "StorageDirectory": "$WORK/$MODE/pacs", "IndexDirectory": "$WORK/$MODE/pacs",
  "HttpServerEnabled": false, "DicomAet": "ORTHANC", "DicomPort": $PORT, "DicomAlwaysAllowFind": true,
  "DicomAlwaysAllowGet": true, "DicomAlwaysAllowMove": true,
  "DicomTlsEnabled": $TLS, "DicomTlsCertificate": "$WORK/cert.pem", "DicomTlsPrivateKey": "$WORK/key.pem",
  "DicomTlsTrustedCertificates": "$WORK/cert.pem",
  "DicomModalities": { "radiova": { "AET": "RADIOVA", "Host": "127.0.0.1", "Port": $LISTEN, "UseDicomTls": $TLS } }
}
JSON
  "$ORTHANC" "$WORK/$MODE.json" >"$WORK/$MODE.log" 2>&1 &
  PID=$!
  for _ in $(seq 60); do (exec 3<>"/dev/tcp/127.0.0.1/$PORT") 2>/dev/null && break; sleep 0.5; done
  echo "== $MODE"
  EXTRA=()
  [[ $MODE == tls ]] && EXTRA=("$WORK/both.pem" "$WORK/cert.pem")
  "$BUILD/pacs-check" "$PORT" "$LISTEN" "$SCAN" "$WORK/$MODE" "${EXTRA[@]}" || { STATUS=1; grep -E '^[EW]' "$WORK/$MODE.log" | tail -8; }
  kill "$PID"; wait "$PID" 2>/dev/null || true; PID=
done
exit $STATUS
