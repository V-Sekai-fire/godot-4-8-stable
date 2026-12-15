#!/usr/bin/env bash
# Builds osxcross's llvm flavor (the shell's clang and ld64.lld, no cctools build) for arm64 and x86_64.
# Run inside `nix develop .#apple`. Usage: osxcross.sh SDK_DIR OUT_DIR
# SDK_DIR holds MacOSX*.sdk.tar.xz. Prints the osxcross_sdk value scons needs (darwinNN.N).
set -euo pipefail
sdk_dir=$1
out=$2
OSXCROSS_COMMIT=b33c43447090a204d16faa54b0cbeccd063b8c5c

if [ ! -x "$out/target/bin/arm64-apple-osxcross-done" ]; then
	rm -rf "$out"
	git clone --quiet https://github.com/tpoechtrager/osxcross.git "$out"
	git -C "$out" checkout --quiet "$OSXCROSS_COMMIT"
	cp "$sdk_dir"/MacOSX*.sdk.tar.xz "$out/tarballs/"
	# cctools' lipo is old C that GCC 15's C23 default rejects (bool became a keyword).
	(cd "$out" && UNATTENDED=1 BUILD_FLAVOR=llvm ENABLE_ARCHS="arm64 x86_64" CC="gcc -std=gnu17" CXX=g++ ./build.sh) >&2
	touch "$out/target/bin/arm64-apple-osxcross-done"
	chmod +x "$out/target/bin/arm64-apple-osxcross-done"
fi
ls "$out/target/bin" | sed -n 's/^arm64-apple-\(darwin[0-9.]*\)-cc$/\1/p' | head -n 1
