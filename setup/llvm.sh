# Rail Programming Language
# Copyright (c) Code-76
#
# Licensed under the Apache License, Version 2.0.
# Repository: https://github.com/code-76/rail
# Website: https://rail-lang.xyz

# Overview:
#   Bootstrap helper for acquiring the LLVM toolchain used by Rail development builds.
#
# Notes:
#   - This header is documentation-only and does not change build behavior.
#   - Paths, commands, and targets remain semantically identical.
#!/usr/bin/env bash
set -euo pipefail

URL="https://github.com/code-76/rail/releases/download/LLVM-Pre-build-1.0/rail-linux-pre-compiled-llvm-x86_64.tar.gz"
DEST="vendor/LLVM-22.1.1"
TMP="$(mktemp -d)"

cleanup() {
    rm -rf "$TMP"
}
trap cleanup EXIT

if [ -d "$DEST" ]; then
    echo "[info] $DEST already exists"
    exit 0
fi

echo "[info] downloading LLVM toolchain"
curl -L "$URL" -o "$TMP/llvm.tar.gz"

echo "[info] extracting"
mkdir -p "$DEST"
tar -xzf "$TMP/llvm.tar.gz" -C "$DEST" --strip-components=1

if [ ! -x "$DEST/bin/llvm-config" ]; then
    echo "[error] invalid LLVM package"
    exit 1
fi

echo "[ok] LLVM installed at $DEST"