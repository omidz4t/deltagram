#!/usr/bin/env bash
# Build upstream Telegram Desktop's umbrella Rust static library (tdesktop_rust)
# containing tlottie, tmarkdown, tmath, wallet-engine, tinyasr, and tinylid.
# Cached under $DELTA_TEL_DATA/tdesktop-rust/out keyed by the pinned revisions.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/nix/paths.sh"

TLOTTIE_REV="92df98dc209bc39b1e567ec74a8c86a0af5239de"
WALLET_ENGINE_REV="e59e0d89d7ee90c388bf36e3334c5b276f396697"
TMATH_REV="07d318749f99f6fb876d94191fb816595eb32eb3"
TMARKDOWN_REV="dd7cf4866be733acc1e22becc257143f4720c198"

STAMP_KEY="v2-${TLOTTIE_REV}-${WALLET_ENGINE_REV}-${TMATH_REV}-${TMARKDOWN_REV}"
rust_args=()
if [[ -n ${TDESKTOP_RUST_TARGET:-} ]]; then
  rust_args=(--target "$TDESKTOP_RUST_TARGET")
  STAMP_KEY+="-$TDESKTOP_RUST_TARGET"
fi
WORK_DIR="${TDESKTOP_RUST_DIR:-$DELTA_TEL_DATA/tdesktop-rust}"
OUT_DIR="$WORK_DIR/out"
STAMP_FILE="$OUT_DIR/.stamp"

case "$(uname -s)" in
  Darwin)
    STATIC_LIB="libtdesktop_rust.a"
    CDYLIB="libtdesktop_rust.dylib"
    ;;
  MINGW*|MSYS*|CYGWIN*)
    STATIC_LIB="tdesktop_rust.lib"
    CDYLIB="tdesktop_rust.dll"
    # The app links the static C runtime (/MT), and Rust defaults to the DLL one.
    export RUSTFLAGS="${RUSTFLAGS:-} -C target-feature=+crt-static"
    # Git Bash has its own link.exe first on PATH, so name the one beside cl.exe.
    MSVC_BIN="$(dirname "$(command -v cl.exe)")"
    CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_LINKER="$(cygpath -w "$MSVC_BIN/link.exe")"
    export CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_LINKER
    ;;
  *)
    STATIC_LIB="libtdesktop_rust.a"
    CDYLIB="libtdesktop_rust.so"
    ;;
esac

if [[ -f "$STAMP_FILE" ]] && [[ "$(cat "$STAMP_FILE")" == "$STAMP_KEY" ]] \
   && [[ -f "$OUT_DIR/lib/$STATIC_LIB" ]] \
   && [[ -f "$OUT_DIR/include/wallet_engine/wallet_engine.cpp" ]]; then
  echo "Using cached tdesktop_rust ($OUT_DIR)"
  exit 0
fi

PATCHES_DIR="$ROOT/tdesktop/Telegram/ThirdParty/patches"
mkdir -p "$WORK_DIR/src"
cd "$WORK_DIR/src"

clone_pinned() {
  local dir="$1" url="$2" rev="$3"
  if [[ -d "$dir/.git" ]] && [[ "$(git -C "$dir" rev-parse HEAD 2>/dev/null || true)" == "$rev" ]]; then
    return 0
  fi
  rm -rf "$dir"
  git init -q "$dir"
  git -C "$dir" remote add origin "$url"
  GIT_LFS_SKIP_SMUDGE=1 git -C "$dir" fetch --depth=1 origin "$rev"
  GIT_LFS_SKIP_SMUDGE=1 git -C "$dir" checkout -q FETCH_HEAD
}

clone_pinned tlottie https://github.com/dkaraush/tlottie.git "$TLOTTIE_REV"
clone_pinned wallet-engine https://github.com/i582/wallet-engine.git "$WALLET_ENGINE_REV"
if ! git -C wallet-engine apply --reverse --check "$PATCHES_DIR/wallet-engine.patch" 2>/dev/null; then
  git -C wallet-engine apply "$PATCHES_DIR/wallet-engine.patch"
fi
clone_pinned tmath https://github.com/desktop-app/tmath.git "$TMATH_REV"
clone_pinned tmarkdown https://github.com/desktop-app/tmarkdown.git "$TMARKDOWN_REV"

rm -rf tdesktop_rust
mkdir -p tdesktop_rust/src
cat > tdesktop_rust/src/lib.rs <<'EOF'
pub use ::tlottie;
pub use ::wallet_engine;
pub use ::tmath_c;
pub use ::tmarkdown_c;
EOF
grep -v -E '^(tinyasr|tinylid)\s*=' "$PATCHES_DIR/tdesktop_rust/Cargo.toml" > tdesktop_rust/Cargo.toml
cp "$PATCHES_DIR/tdesktop_rust/Cargo.lock" tdesktop_rust/Cargo.lock

cd tdesktop_rust
cargo rustc --lib --release "${rust_args[@]}" \
  --crate-type staticlib --crate-type cdylib \
  --config "profile.release.opt-level='z'" \
  --config "profile.release.lto='thin'" \
  --config "profile.release.codegen-units=1" \
  --config "profile.release.panic='unwind'" \
  --config "profile.release.package.tlottie.opt-level=3" \
  --config "profile.release.package.tmath.opt-level=3" \
  --config "profile.release.package.tmarkdown.opt-level=3"

rm -rf "$OUT_DIR"
mkdir -p \
  "$OUT_DIR/lib" \
  "$OUT_DIR/include/tlottie" \
  "$OUT_DIR/include/tmath" \
  "$OUT_DIR/include/tmarkdown" \
  "$OUT_DIR/include/wallet_engine"

RUST_TARGET_DIR="${CARGO_TARGET_DIR:-$PWD/target}${TDESKTOP_RUST_TARGET:+/$TDESKTOP_RUST_TARGET}"

cp "$RUST_TARGET_DIR/release/$STATIC_LIB" "$OUT_DIR/lib/$STATIC_LIB"
cp ../tlottie/include/tlottie.h "$OUT_DIR/include/tlottie/tlottie.h"
cp ../tmath/include/tmath.h "$OUT_DIR/include/tmath/tmath.h"
cp -a ../tmath/replay/* "$OUT_DIR/include/tmath/"
cp ../tmarkdown/include/tmarkdown.h "$OUT_DIR/include/tmarkdown/tmarkdown.h"

cargo run --manifest-path ../wallet-engine/bindgen/cpp/bindgen/Cargo.toml --locked -- \
  --library --out-dir "$OUT_DIR/include/wallet_engine" \
  "$RUST_TARGET_DIR/release/$CDYLIB"

mkdir -p "$OUT_DIR/src/wallet_engine"
cp "$OUT_DIR/include/wallet_engine/wallet_engine.cpp" "$OUT_DIR/src/wallet_engine/wallet_engine.cpp"

printf '%s\n' "$STAMP_KEY" > "$STAMP_FILE"
echo "Built tdesktop_rust into $OUT_DIR"
