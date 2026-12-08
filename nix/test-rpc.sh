#!/usr/bin/env bash
# Exercise the real Core server through the Qt JSON-RPC transport, without mail IO.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/nix/paths.sh"
export CMAKE_BUILD_PARALLEL_LEVEL="$(nproc)"
CCACHE_ARGS=()
if command -v ccache >/dev/null 2>&1; then
  CCACHE_ARGS=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi
cmake -S "$ROOT/tdesktop/Telegram/SourceFiles/delta" \
  -B "$DELTA_TEL_DATA/delta-shell" -G Ninja -DCMAKE_BUILD_TYPE=Debug "${CCACHE_ARGS[@]}"
cmake --build "$DELTA_TEL_DATA/delta-shell" -j "$(nproc)"
DELTA_TEST_CORE_RPC="$CARGO_TARGET_DIR/debug/deltachat-rpc-server" \
  ctest --test-dir "$DELTA_TEL_DATA/delta-shell" --output-on-failure
TEST_DIR=$(mktemp -d "$TMPDIR/rpc-smoke.XXXXXX")
trap 'rm -rf -- "$TEST_DIR"' EXIT
mkdir -m 700 "$TEST_DIR/runtime"
QT_QPA_PLATFORM=offscreen XDG_RUNTIME_DIR="$TEST_DIR/runtime" \
  timeout 30 "$DELTA_TEL_DATA/delta-shell/delta_shell" \
  --rpc "$CARGO_TARGET_DIR/debug/deltachat-rpc-server" \
  --accounts "$TEST_DIR/accounts" --self-test
