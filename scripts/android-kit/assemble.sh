#!/usr/bin/env bash
# Called in the build directory once the host and cross builds are ready.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
prefix="$PWD/kit/arm64"
rsync -a --exclude='/lib/*.a' Qt/6.12.1/gcc_64/ kit/host/
rsync -a Qt/6.12.1/android_arm64_v8a/ kit/qt/
# aqt patches these launchers for the build machine. Keep the kit movable.
sed -i 's|^.*gcc_64/bin/|"$script_dir_path/../../host/bin/"|' kit/qt/bin/{qmake,qmake6,qtpaths,qtpaths6}
sed -i 's|../../gcc_64|../../host|;s|../android_arm64_v8a|../qt|;s|HostSpec=macx-clang|HostSpec=linux-g++|' kit/qt/bin/target_qt.conf
rsync -a --exclude='/lib/libcrypto.a' --exclude='/lib/libssl.a' --exclude='/include/openssl' \
  vcpkg/installed/arm64-android/ "$prefix/"
# The NDK injects its target C++ runtime. A bare -lc++ in the pkg-config
# file otherwise resolves to the Linux host's shared library.
sed -i 's/ -lc++//g' "$prefix/lib/pkgconfig/openh264.pc"
rsync -a rust-work/tdesktop-rust/out/ "$prefix/"
cp core/target/aarch64-linux-android/release/libdeltachat.so "$prefix/lib/"
# The WebRTC port needs both its POSIX and Android platform declarations.
if ! grep -q WEBRTC_ANDROID owt/cmake/libwebrtcbuild.cmake; then
  printf '\nif(ANDROID)\n  target_compile_definitions(libwebrtcbuild INTERFACE WEBRTC_ANDROID WEBRTC_LINUX)\nendif()\n' >> owt/cmake/libwebrtcbuild.cmake
fi
bash "$here/native.sh" owt -DTG_OWT_USE_X11=OFF -DTG_OWT_USE_PIPEWIRE=OFF
# Replace absolute install prefixes in exported CMake targets.
sed -i "s|;$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/lib/libc++.so||g" \
  "$prefix/lib/cmake/tg_owt/tg_owtTargets.cmake"
find "$prefix/lib/cmake" -name '*Targets*.cmake' -exec sed -i "s|$prefix/|\${_IMPORT_PREFIX}/|g;s|$ANDROID_NDK_ROOT/|\${ANDROID_NDK_ROOT}/|g" {} +
llvm-strip --strip-debug "$prefix/lib/libdeltachat.so"
find "$prefix/lib" -name '*.a' -exec llvm-strip --strip-debug {} +

# Include license texts alongside the package metadata installed by vcpkg.
mkdir -p "$prefix/share/kit-licenses"
for project in core tls td owt openal rnnoise-70f1d256acd4b34a572f999a05c87bf00b67730d; do
  for license in "$project"/{LICENSE*,COPYING*}; do
    if [[ -f $license ]]; then
      cp "$license" "$prefix/share/kit-licenses/$project-$(basename "$license")"
    fi
  done
done
