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

# Bundle Qt frameworks with macdeployqt (with cached Frameworks/PlugIns fast path)
MACDEPLOYQT="$(command -v macdeployqt || echo /opt/homebrew/opt/qtbase/bin/macdeployqt)"
DEPLOY_CACHE_DIR="${MACOS_DEPLOY_CACHE_DIR:-$ROOT/data/macos-deploy-cache}"
MAIN_BIN="$APP_DST/Contents/MacOS/Telegram"
USED_DEPLOY_CACHE=0

if [[ -f "$DEPLOY_CACHE_DIR/.ready" && -d "$DEPLOY_CACHE_DIR/Frameworks" && -d "$DEPLOY_CACHE_DIR/PlugIns" ]]; then
  echo "Trying cached macdeployqt Frameworks/PlugIns from $DEPLOY_CACHE_DIR..."
  rm -rf "$APP_DST/Contents/Frameworks" "$APP_DST/Contents/PlugIns"
  cp -R "$DEPLOY_CACHE_DIR/Frameworks" "$APP_DST/Contents/Frameworks"
  cp -R "$DEPLOY_CACHE_DIR/PlugIns" "$APP_DST/Contents/PlugIns"
  if [[ -f "$DEPLOY_CACHE_DIR/qt.conf" ]]; then
    mkdir -p "$APP_DST/Contents/Resources"
    cp -f "$DEPLOY_CACHE_DIR/qt.conf" "$APP_DST/Contents/Resources/qt.conf"
  fi
  if python3 "$ROOT/scripts/macos_bundle.py" relink "$APP_DST" \
    && python3 "$ROOT/scripts/macos_bundle.py" verify "$APP_DST"; then
    USED_DEPLOY_CACHE=1
  else
    echo "Cached macdeployqt bundle incomplete; falling back to full macdeployqt."
    rm -rf "$APP_DST"
    cp -R "$APP_SRC" "$APP_DST"
  fi
fi

if [[ "$USED_DEPLOY_CACHE" -eq 0 && -x "$MACDEPLOYQT" ]]; then
  echo "Running full macdeployqt..."
  "$MACDEPLOYQT" "$APP_DST" -no-strip || true
  if [[ -d "$APP_DST/Contents/Frameworks" && -d "$APP_DST/Contents/PlugIns" ]]; then
    # Pre-sign frameworks/plugins so cached bundles pass strict verification quickly
    find "$APP_DST/Contents/Frameworks" "$APP_DST/Contents/PlugIns" \
      \( -name '*.dylib' -o -name '*.framework' \) -maxdepth 4 -print0 \
      | xargs -0 -P 4 -n 1 codesign --force --sign - 2>/dev/null || true
    rm -rf "$DEPLOY_CACHE_DIR"
    mkdir -p "$DEPLOY_CACHE_DIR"
    cp -R "$APP_DST/Contents/Frameworks" "$DEPLOY_CACHE_DIR/Frameworks"
    cp -R "$APP_DST/Contents/PlugIns" "$DEPLOY_CACHE_DIR/PlugIns"
    if [[ -f "$APP_DST/Contents/Resources/qt.conf" ]]; then
      cp -f "$APP_DST/Contents/Resources/qt.conf" "$DEPLOY_CACHE_DIR/qt.conf"
    fi
    touch "$DEPLOY_CACHE_DIR/.ready"
  fi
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

# Drop local symbols, about 600 MB that only a debugger reads. This breaks the
# signature, so it must come before signing
strip -x "$MAIN_BIN"

# Ad-hoc sign so Apple Silicon macOS executes the bundle cleanly
codesign --force --sign - "$APP_DST/Contents/MacOS/deltachat-rpc-server"
codesign --force --sign - "$MAIN_BIN"
codesign --force --sign - "$APP_DST"
if ! codesign --verify --deep --strict "$APP_DST" >/dev/null 2>&1; then
  echo "Fast signature verification needed full deep sign; running codesign --deep..."
  codesign --force --deep --sign - "$APP_DST"
fi

# A link to a build-machine path works here and nowhere else, so never ship one
python3 "$ROOT/scripts/macos_bundle.py" verify "$APP_DST"

# 3. Create compressed DMG + SHA-256
DMG_STAGE="$(mktemp -d)"
trap 'rm -rf "$DMG_STAGE"' EXIT
cp -R "$APP_DST" "$DMG_STAGE/Deltagram.app"
ln -s /Applications "$DMG_STAGE/Applications"

DMG_NAME="Deltagram-${VERSION}-macos-arm64.dmg"
DMG_PATH="$DIST_DIR/$DMG_NAME"
rm -f "$DMG_PATH"
# hdiutil sometimes answers "Resource busy" on CI machines, so try again
for attempt in 1 2 3 4 5; do
  if hdiutil create -volname "Deltagram $VERSION" -srcfolder "$DMG_STAGE" -ov -format UDZO "$DMG_PATH"; then
    break
  fi
  if (( attempt == 5 )); then
    echo "hdiutil create failed $attempt times" >&2
    exit 1
  fi
  echo "hdiutil create failed, trying again in $((attempt * 5)) seconds..." >&2
  sleep $((attempt * 5))
done
(cd "$DIST_DIR" && shasum -a 256 "$DMG_NAME" > "${DMG_NAME}.sha256")
ls -lh "$DMG_PATH" "${DMG_PATH}.sha256"
