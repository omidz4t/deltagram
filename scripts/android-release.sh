#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
sdk=${1:?Pass the absolute path to the extracted Android build kit}
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
for file in qt/bin/qt-cmake host/libexec/moc host/bin/qsb arm64/lib/{libtg_owt.a,libtde2e.a,libopenal.a,libdeltachat.so,libssl_3.so,libcrypto_3.so,libtdesktop_rust.a} generators/Telegram/{zxcvbn_dictgen,zxcvbn_translit} generators/Telegram/codegen/codegen/{emoji/codegen_emoji,lang/codegen_lang,style/codegen_style}; do
  [[ -s "$sdk/$file" ]] || { echo "Missing $sdk/$file" >&2; exit 1; }
done
export PATH="$sdk/host/bin:$PATH"
export PKG_CONFIG_LIBDIR="$sdk/arm64/lib/pkgconfig"
export PKG_CONFIG_PATH=
export ANDROID_NDK_ROOT="${ANDROID_NDK_ROOT:?Set ANDROID_NDK_ROOT}"
bin="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/bin"
export CC_aarch64_linux_android="$bin/aarch64-linux-android28-clang"
export CXX_aarch64_linux_android="$bin/aarch64-linux-android28-clang++"
export AR_aarch64_linux_android="$bin/llvm-ar"
export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="$CC_aarch64_linux_android"
api=(-DTDESKTOP_API_TEST=ON)
if [[ -n ${TDESKTOP_API_ID:-} && -n ${TDESKTOP_API_HASH:-} ]]; then
  api=(-DTDESKTOP_API_ID="$TDESKTOP_API_ID" -DTDESKTOP_API_HASH="$TDESKTOP_API_HASH")
fi
"$sdk/qt/bin/qt-cmake" -S tdesktop -B "$build" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG -g0" -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG -g0" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 \
  -DQT_HOST_PATH="$sdk/host" -DCMAKE_PREFIX_PATH="$sdk/arm64" \
  -DCMAKE_FIND_ROOT_PATH="$sdk/arm64;$sdk/qt" -DDESKTOP_APP_USE_PACKAGED=ON -DDESKTOP_APP_DISABLE_CRASH_REPORTS=ON -DDESKTOP_APP_DISABLE_AUTOUPDATE=ON \
  -DTDESKTOP_HOST_BUILD_DIR="$sdk/generators" \
  -DTDESKTOP_ANDROID_CORE_LIBRARY="$sdk/arm64/lib/libdeltachat.so" \
  -DTDESKTOP_ANDROID_OPENSSL_LIBRARY_DIR="$sdk/arm64/lib" "${api[@]}"
if [[ ${ANDROID_CONFIGURE_ONLY:-0} == 1 ]]; then
  cmake --build "$build" --target lib_base --parallel "${JOBS:-$(nproc)}"
  exit 0
fi
cmake --build "$build" --target apk --parallel "$(nproc)"
mapfile -t apks < <(find "$build" -path '*/outputs/apk/release/*-unsigned.apk')
[[ ${#apks[@]} == 1 ]] || { echo "Expected one unsigned release APK" >&2; exit 1; }
tools="$ANDROID_SDK_ROOT/build-tools/36.0.0"
out="Deltagram-$(cat .version)-arm64-v8a.apk"
"$tools/zipalign" -P 16 -f 4 "${apks[0]}" "$build/aligned.apk"
: "${ANDROID_KEYSTORE_B64:?Missing release keystore}"
umask 077
printf '%s' "$ANDROID_KEYSTORE_B64" | base64 -d > "$build/release.jks"
"$tools/apksigner" sign --ks "$build/release.jks" --ks-key-alias "$ANDROID_KEY_ALIAS" \
  --ks-pass env:ANDROID_STORE_PASSWORD --key-pass env:ANDROID_KEY_PASSWORD \
  --out "$out" "$build/aligned.apk"
"$tools/apksigner" verify --verbose "$out"
for lib in libdeltachat.so libssl_3.so libcrypto_3.so libTelegram_arm64-v8a.so; do
  unzip -tq "$out" "lib/arm64-v8a/$lib"
done
sha256sum "$out" > "$out.sha256"
