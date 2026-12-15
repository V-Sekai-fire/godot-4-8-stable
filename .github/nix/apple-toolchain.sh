#!/usr/bin/env bash
# Writes the toolchain directory platform/ios and platform/visionos read through APPLE_TOOLCHAIN_PATH:
# usr/bin/<prefix>{clang,clang++,ar,ranlib}. The templates are static libraries, so nothing links; clang
# only needs the Apple target, and detect.py adds the SDK sysroot and the minimum OS version.
# Run inside `nix develop .#apple`. Usage: apple-toolchain.sh OUT_DIR PREFIX TARGET
#   apple-toolchain.sh "$RUNNER_TEMP/ios-toolchain" arm64-apple-ios- arm64-apple-ios
set -euo pipefail
out=$1
prefix=$2
target=$3
mkdir -p "$out/usr/bin"
clang_bin=$(command -v clang)
for tool in clang clang++; do
	# SWIFT_CXX_INCLUDE (from the apple shell) holds swiftToCxx/, which the generated <module>-Swift.h includes.
	printf '#!/bin/sh\nexec %s --target=%s %s "$@"\n' "$(dirname "$clang_bin")/$tool" "$target" \
		"${SWIFT_CXX_INCLUDE:+-isystem $SWIFT_CXX_INCLUDE}" > "$out/usr/bin/$prefix$tool"
done
printf '#!/bin/sh\nexec %s "$@"\n' "$(command -v llvm-ar)" > "$out/usr/bin/${prefix}ar"
printf '#!/bin/sh\nexec %s "$@"\n' "$(command -v llvm-ranlib)" > "$out/usr/bin/${prefix}ranlib"
chmod +x "$out/usr/bin/$prefix"*
