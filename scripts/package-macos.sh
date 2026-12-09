#!/usr/bin/env bash
# Package Deltagram.app + pinned prebuilt chatmail/core v2.69.0 into a macOS arm64 DMG.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/nix/context-sources.sh"

VERSION="$(tr -d '[:space:]' < "$ROOT/.version")"
BUILD_DIR="${1:-$ROOT/data/tdesktop-macos}"
DIST_DIR="$ROOT/dist"
mkdir -p "$DIST_DIR" "$ROOT/data/prebuilt-core"

APP_SRC="$BUILD_DIR/Telegram.app"
if [[ ! -d "$APP_SRC" ]]; then
  APP_SRC="$BUILD_DIR/bin/Telegram.app"
fi
if [[ ! -d "$APP_SRC" ]]; then
  APP_SRC="$(find "$BUILD_DIR" -maxdepth 3 -name 'Telegram.app' -type d | head -n 1 || true)"
fi
if [[ ! -d "$APP_SRC" ]]; then
  echo "Missing built Telegram.app in $BUILD_DIR" >&2
  exit 1
fi

# 1. Fetch & verify pinned prebuilt chatmail/core macOS arm64 RPC server
CORE_BIN="$ROOT/data/prebuilt-core/deltachat-rpc-server-${CORE_VERSION}-macos-arm64"
if [[ ! -x "$CORE_BIN" ]] || ! echo "$CORE_RPC_MACOS_ARM64_SHA256  $CORE_BIN" | shasum -a 256 -c - >/dev/null 2>&1; then
  echo "Downloading prebuilt chatmail/core $CORE_VERSION (macos-arm64)..."
  curl -fsSL "$CORE_RPC_MACOS_ARM64_URL" -o "$CORE_BIN.tmp"
  echo "$CORE_RPC_MACOS_ARM64_SHA256  $CORE_BIN.tmp" | shasum -a 256 -c -
  chmod 0755 "$CORE_BIN.tmp"
  mv -f "$CORE_BIN.tmp" "$CORE_BIN"
else
  echo "Using cached prebuilt chatmail/core $CORE_VERSION (macos-arm64)"
fi

# Smoke-test bundled Core RPC binary on macOS
python3 - "$CORE_BIN" <<'PY'
import json, os, subprocess, sys, tempfile
with tempfile.TemporaryDirectory() as d:
    env = os.environ.copy()
    env["DC_ACCOUNTS_PATH"] = d
    p = subprocess.Popen([sys.argv[1]], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 1, "method": "get_system_info", "params": []}) + "\n")
    p.stdin.flush()
    res = json.loads(p.stdout.readline())
    p.terminate()
    p.wait(timeout=5)
    ver = res["result"]["deltachat_core_version"]
    print(f"Verified macOS Core RPC: {ver}")
PY

# 2. Assemble Deltagram.app
APP_DST="$DIST_DIR/Deltagram.app"
rm -rf "$APP_DST"
cp -R "$APP_SRC" "$APP_DST"

# Bundle Qt frameworks with macdeployqt
MACDEPLOYQT="$(command -v macdeployqt || echo /opt/homebrew/opt/qtbase/bin/macdeployqt)"
if [[ -x "$MACDEPLOYQT" ]]; then
  "$MACDEPLOYQT" "$APP_DST" -no-strip || true
fi

# Bundle Core RPC binary next to the main executable
cp -f "$CORE_BIN" "$APP_DST/Contents/MacOS/deltachat-rpc-server"
chmod 0755 "$APP_DST/Contents/MacOS/deltachat-rpc-server"

# Bundle built-in stickers
if [[ -d "$ROOT/assets/built-in-stickers" ]]; then
  rm -rf "$APP_DST/Contents/Resources/built-in-stickers"
  cp -R "$ROOT/assets/built-in-stickers" "$APP_DST/Contents/Resources/built-in-stickers"
fi

# Generate macOS AppIcon.icns from assets/logo.png
if [[ -f "$ROOT/assets/logo.png" ]] && command -v sips >/dev/null 2>&1 && command -v iconutil >/dev/null 2>&1; then
  ICONSET="$(mktemp -d)/AppIcon.iconset"
  mkdir -p "$ICONSET"
  for sz in 16 32 128 256 512; do
    sips -z "$sz" "$sz" "$ROOT/assets/logo.png" --out "$ICONSET/icon_${sz}x${sz}.png" >/dev/null
    sz2=$((sz * 2))
    sips -z "$sz2" "$sz2" "$ROOT/assets/logo.png" --out "$ICONSET/icon_${sz}x${sz}@2x.png" >/dev/null
  done
  iconutil -c icns "$ICONSET" -o "$APP_DST/Contents/Resources/AppIcon.icns"
  rm -rf "$(dirname "$ICONSET")"
fi

# Update Info.plist branding & version
PLIST="$APP_DST/Contents/Info.plist"
if [[ -f "$PLIST" ]]; then
  /usr/libexec/PlistBuddy -c "Set :CFBundleDisplayName Deltagram" "$PLIST" 2>/dev/null \
    || /usr/libexec/PlistBuddy -c "Add :CFBundleDisplayName string Deltagram" "$PLIST"
  /usr/libexec/PlistBuddy -c "Set :CFBundleName Deltagram" "$PLIST" 2>/dev/null || true
  /usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $VERSION" "$PLIST" 2>/dev/null || true
  /usr/libexec/PlistBuddy -c "Set :CFBundleVersion $VERSION" "$PLIST" 2>/dev/null || true
  /usr/libexec/PlistBuddy -c "Set :CFBundleIconFile AppIcon" "$PLIST" 2>/dev/null \
    || /usr/libexec/PlistBuddy -c "Add :CFBundleIconFile string AppIcon" "$PLIST"
fi

# Ad-hoc sign so Apple Silicon macOS executes the bundle cleanly
codesign --force --deep --sign - "$APP_DST"

# 3. Create compressed DMG + SHA-256
DMG_STAGE="$(mktemp -d)"
trap 'rm -rf "$DMG_STAGE"' EXIT
cp -R "$APP_DST" "$DMG_STAGE/Deltagram.app"
ln -s /Applications "$DMG_STAGE/Applications"

DMG_NAME="Deltagram-${VERSION}-macos-arm64.dmg"
DMG_PATH="$DIST_DIR/$DMG_NAME"
rm -f "$DMG_PATH"
hdiutil create -volname "Deltagram $VERSION" -srcfolder "$DMG_STAGE" -ov -format UDZO "$DMG_PATH"
(cd "$DIST_DIR" && shasum -a 256 "$DMG_NAME" > "${DMG_NAME}.sha256")
ls -lh "$DMG_PATH" "${DMG_PATH}.sha256"
