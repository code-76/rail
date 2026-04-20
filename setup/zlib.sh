# Rail Programming Language
# Copyright (c) Code-76
#
# Licensed under the Apache License, Version 2.0.
# Repository: https://github.com/code-76/rail
# Website: https://rail-lang.xyz
#
# Overview:
#   Bootstrap helper for building and installing a static zlib (zlib-ng) dependency
#   required by the Rail LLVM toolchain.
#
# Notes:
#   - Installs zlib-ng in compatibility mode (zlib API).
#   - Builds static libraries only (no shared libs).
#   - Requires sudo privileges for system-wide installation.
#   - This script is intended for development environments.
#!/usr/bin/env bash
set -e

TMP_DIR=$(mktemp -d)
trap "rm -rf $TMP_DIR" EXIT

echo "[zlib] cloning..."
git clone https://github.com/zlib-ng/zlib-ng "$TMP_DIR/zlib-ng"

cd "$TMP_DIR/zlib-ng"

mkdir build
cd build

echo "[zlib] configuring..."
cmake -DZLIB_COMPAT=ON -DBUILD_SHARED_LIBS=OFF ..

echo "[zlib] building..."
make -j$(nproc)

echo "[zlib] installing..."
sudo make install

echo "[zlib] done"