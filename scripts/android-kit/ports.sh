#!/usr/bin/env bash
set -euo pipefail
triplet=vcpkg/triplets/arm64-android.cmake
grep -q VCPKG_BUILD_TYPE "$triplet" || echo 'set(VCPKG_BUILD_TYPE release)' >> "$triplet"
vcpkg/vcpkg install --triplet arm64-android zlib libjpeg-turbo opus lz4 xxhash \
  minizip libvpx openh264 'ffmpeg[core,avcodec,avfilter,avformat,swresample,swscale]' \
  ms-gsl range-v3 tl-expected boost-regex nu-book-zxing-cpp hunspell libiconv
