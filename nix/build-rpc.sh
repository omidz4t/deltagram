#!/usr/bin/env bash
# Fetch and SHA-256 verify the pinned official prebuilt chatmail/core RPC server.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/nix/paths.sh"
source "$ROOT/nix/context-sources.sh"

CACHE_DIR="$DELTA_TEL_DATA/prebuilt-core"
CACHE_BIN="$CACHE_DIR/deltachat-rpc-server-$CORE_VERSION"
TARGET_BIN="$CARGO_TARGET_DIR/debug/deltachat-rpc-server"

mkdir -p "$CACHE_DIR" "$(dirname "$TARGET_BIN")"

if [[ ! -f "$CACHE_BIN" ]] || ! echo "$CORE_RPC_SHA256  $CACHE_BIN" | sha256sum -c - >/dev/null 2>&1; then
  echo "Downloading prebuilt chatmail/core $CORE_VERSION ($CORE_RPC_URL)..."
  curl -fsSL "$CORE_RPC_URL" -o "$CACHE_BIN.tmp"
  echo "$CORE_RPC_SHA256  $CACHE_BIN.tmp" | sha256sum -c -
  chmod 0755 "$CACHE_BIN.tmp"
  mv -f "$CACHE_BIN.tmp" "$CACHE_BIN"
else
  echo "Using cached prebuilt chatmail/core $CORE_VERSION"
fi

cp -f "$CACHE_BIN" "$TARGET_BIN"
chmod 0755 "$TARGET_BIN"
