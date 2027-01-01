#!/usr/bin/env bash
set -euo pipefail
out="$PWD/kit/arm64"
mkdir -p "$out"/{lib,include}
cp -a tls/ssl_3/arm64-v8a/include/. "$out/include/"
cp tls/ssl_3/arm64-v8a/{libcrypto.a,libssl.a,libcrypto_3.so,libssl_3.so} "$out/lib/"
export PKG_CONFIG_LIBDIR="$out/lib/pkgconfig"
export PKG_CONFIG_PATH=
cmake -G Ninja -S "$1" -B "$1-build" \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 -DANDROID_STL=c++_shared \
  -DCMAKE_INSTALL_PREFIX="$out" -DCMAKE_FIND_ROOT_PATH="$out" -DCMAKE_PREFIX_PATH="$out" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.10 "${@:2}"
cmake --build "$1-build" --parallel "${JOBS:-$(nproc)}" --target install
