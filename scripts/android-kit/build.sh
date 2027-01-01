#!/usr/bin/env bash
# Build the binary tools on Linux x86_64 in a dedicated, reusable directory.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
source "$root/nix/context-sources.sh"
mkdir -p "${ANDROID_KIT_WORK:-$root/data/android-ci}"
cd "${ANDROID_KIT_WORK:-$root/data/android-ci}"
: "${ANDROID_NDK_ROOT:?Set ANDROID_NDK_ROOT to NDK r27c}"
grep -q '27.2.12479018' "$ANDROID_NDK_ROOT/source.properties"
export ANDROID_NDK_HOME=$ANDROID_NDK_ROOT
export JOBS=${JOBS:-$(nproc)} VCPKG_MAX_CONCURRENCY=${JOBS:-$(nproc)}
export CARGO_BUILD_JOBS=$JOBS
out=$PWD/kit
prefix=$out/arm64
qt=6.12.1
target=aarch64-linux-android
fetch() {
  local dir=$1 url=$2 rev=$3
  if [[ ! -d "$dir/.git" ]]; then
    git init -q "$dir"
  fi
  if [[ $(git -C "$dir" rev-parse --verify HEAD 2>/dev/null || true) != "$rev" ]]; then
    git -C "$dir" fetch --depth 1 "$url" "$rev"
    git -C "$dir" checkout -q --detach "$rev"
  fi
}
rustup target add "$target"
if [[ ! -f "Qt/$qt/.installed" ]]; then
  aqt install-qt linux desktop "$qt" linux_gcc_64 -O Qt -m qtimageformats qtmultimedia qt5compat qtshadertools
  aqt install-qt all_os android "$qt" android_arm64_v8a -O Qt -m qtimageformats qtmultimedia qt5compat qtpositioning qtconnectivity
  touch "Qt/$qt/.installed"
fi
cmake -G Ninja -S "$here" -B gen -DCMAKE_PREFIX_PATH="$PWD/Qt/$qt/gcc_64" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$out"
cmake --build gen --parallel "$JOBS" --target install

fetch core "$CORE_URL" "$CORE_REV"
fetch tls https://github.com/KDAB/android_openssl.git b71f1470962019bd89534a2919f5925f93bc5779
fetch openal https://github.com/kcat/openal-soft.git dc7d7054a5b4f3bec1dc23a42fd616a0847af948
fetch td https://github.com/tdlib/td.git 51743dfd01dff6179e2d8f7095729caa4e2222e9
fetch owt https://github.com/desktop-app/tg_owt.git e2d0e88d1bde6cc600da5dc92581dc97e4c1e685
git -C owt submodule update --init --depth 1
fetch vcpkg https://github.com/microsoft/vcpkg.git 35e201ed5d0b7e1e088eba1185a2a41480d87e20
cmake -S td -B td-gen -G Ninja -DTD_GENERATE_SOURCE_FILES=ON \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.10 -DCMAKE_BUILD_TYPE=Release
cmake --build td-gen --target tl_generate_common --parallel "$JOBS"

export PATH="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/bin:$PATH"
export CC_aarch64_linux_android=aarch64-linux-android28-clang
export CXX_aarch64_linux_android=aarch64-linux-android28-clang++
export AR_aarch64_linux_android=llvm-ar
export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER=$CC_aarch64_linux_android
(cd core && cargo build --locked --release --target "$target" -p deltachat_ffi)
DELTA_TEL_DATA=$PWD/rust-work CARGO_HOME=${CARGO_HOME:-$HOME/.cargo} \
  TDESKTOP_RUST_TARGET=$target bash "$root/nix/build-tdesktop-rust.sh"
bash "$here/rnnoise.sh" "$prefix"
bash "$here/native.sh" td -DTD_E2E_ONLY=ON -DTD_INSTALL_STATIC_LIBRARIES=ON -DTDUTILS_MIME_TYPE=OFF
bash "$here/native.sh" openal -DLIBTYPE=STATIC -DALSOFT_EXAMPLES=OFF -DALSOFT_UTILS=OFF -DALSOFT_TESTS=OFF -DALSOFT_INSTALL_CONFIG=OFF -DALSOFT_INSTALL_HRTF_DATA=OFF
vcpkg/bootstrap-vcpkg.sh -disableMetrics
bash "$here/ports.sh"
bash "$here/assemble.sh"
