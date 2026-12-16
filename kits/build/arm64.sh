#!/bin/bash
# arm64.sh [<base tree>]: build the arm64 kit, app and hpkg (SPEC §4.2). See build.sh for options.
#
# Toolchain: the cross-clang arm64 setup (clang 19 + GNU cross binutils) in container
# renkuos-rpi4-clang, image renkuos-cross-compiler:arm64-clang19, volume renkuos-rpi4-clang, with
# a configured clang tree in /w/src/generated.arm64. Flags: toolchain-arm64.sh.
#
# Acceptance test: RB_REFERENCE_KIT_SHA256=<previous kit.sha256> RB_ALPHA_SRC=<alpha_composite
# source dir the previous kit was built from> kits/build/arm64.sh
set -euo pipefail
export RB_CONTAINER=${RB_CONTAINER:-renkuos-rpi4-clang}
export RB_IMAGE=${RB_IMAGE:-renkuos-cross-compiler:arm64-clang19}
export RB_VOLUME=${RB_VOLUME:-renkuos-rpi4-clang}
exec "$(dirname "$0")/build.sh" arm64 "$@"
