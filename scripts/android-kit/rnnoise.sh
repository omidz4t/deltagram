#!/usr/bin/env bash
set -euo pipefail
out=$1
model=0a8755f8e2d834eff6a54714ecc7d75f9932e845df35f8b59bc52a7cfe6e8b37
curl -fsSL --retry 3 https://github.com/xiph/rnnoise/archive/70f1d256acd4b34a572f999a05c87bf00b67730d.tar.gz -o rnnoise.tar.gz
echo 'f61ee0b3f4c4cd337303e003d333357c5eaf25ef5d75a742109ee59e9a0a3932  rnnoise.tar.gz' | sha256sum -c -
tar xf rnnoise.tar.gz
cd rnnoise-70f1d256acd4b34a572f999a05c87bf00b67730d
curl -fsSL --retry 3 "https://media.xiph.org/rnnoise/models/rnnoise_data-$model.tar.gz" -o model.tar.gz
echo "$model  model.tar.gz" | sha256sum -c -
tar xf model.tar.gz src/rnnoise_data.c src/rnnoise_data.h
autoreconf -fi
CC=aarch64-linux-android28-clang AR=llvm-ar RANLIB=llvm-ranlib CFLAGS='-O2 -fPIC' \
  ./configure --host=aarch64-linux-android --disable-shared --disable-examples --prefix="$out"
make -j"$(nproc)" install
sed -i 's|^prefix=.*|prefix=${pcfiledir}/../..|' "$out/lib/pkgconfig/rnnoise.pc"
