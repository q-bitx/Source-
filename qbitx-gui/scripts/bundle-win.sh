#!/usr/bin/env bash
# Deploy Windows bundle and strip runtime / datadir artifacts from the install tree.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$PROJECT_ROOT/build-win}"
BUNDLE_DIR="${BUNDLE_DIR:-$PROJECT_ROOT/dist/bundle}"
QT_MINGW="${QT_MINGW:-$HOME/Qt/6.6.3/mingw_64}"
WINDEPLOYQT="${WINDEPLOYQT:-$QT_MINGW/bin/windeployqt.exe}"

EXE="$BUILD_DIR/qbitx-gui.exe"
if [[ ! -f "$EXE" ]]; then
  echo "Missing $EXE — build first (scripts/build-win.sh)" >&2
  exit 1
fi

rm -rf "$BUNDLE_DIR"
mkdir -p "$BUNDLE_DIR"
cp "$EXE" "$BUNDLE_DIR/"

# Core v0.4.2 published Windows archive; verify before extracting executables.
: "${CORE_ARCHIVE:?Set CORE_ARCHIVE to qbitx-v0.4.2-windows-x64.zip}"
python3 - "$CORE_ARCHIVE" "$BUNDLE_DIR" <<'PY'
import hashlib, pathlib, sys, zipfile
archive, destination = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
expected = "994bc7f29ee4fb4185a5c43d2e1fd4ead52bad6818d23c198bdddf3b333ab050"
if hashlib.sha256(archive.read_bytes()).hexdigest() != expected:
    raise SystemExit("Core archive SHA-256 mismatch; expected published v0.4.2 Windows archive")
with zipfile.ZipFile(archive) as package:
    for name in ("qbitx.exe", "qbitx-cli.exe"):
        (destination / name).write_bytes(package.read(f"qbitx-v0.4.2-windows-x64/{name}"))
PY

echo "Running windeployqt…"
if command -v wslpath >/dev/null && [[ "$WINDEPLOYQT" == *.exe ]]; then
  "$WINDEPLOYQT" --qmldir "$(wslpath -w "$PROJECT_ROOT/qml")" --no-translations "$(wslpath -w "$BUNDLE_DIR/qbitx-gui.exe")"
else
  "$WINDEPLOYQT" --qmldir "$PROJECT_ROOT/qml" --no-translations "$BUNDLE_DIR/qbitx-gui.exe"
fi

# Never ship local runtime / wallet / chain data in the installer bundle
RUNTIME_PATTERNS=(
  'wallet.dat'
  '*.dat'
  '*.bak'
  '*.backup'
  'debug.log'
  'qbitx.conf'
  'peers.dat'
  'banlist.json'
  'mempool.dat'
  'pqwallet*'
  'wallet_backup*'
)
RUNTIME_DIRS=(blocks chainstate wallets)

for pat in "${RUNTIME_PATTERNS[@]}"; do
  find "$BUNDLE_DIR" -name "$pat" -print -delete 2>/dev/null || true
done
for dir in "${RUNTIME_DIRS[@]}"; do
  find "$BUNDLE_DIR" -type d -name "$dir" -print -exec rm -rf {} + 2>/dev/null || true
done

echo "Bundle ready: $BUNDLE_DIR"
find "$BUNDLE_DIR" -maxdepth 1 -type f | sort
