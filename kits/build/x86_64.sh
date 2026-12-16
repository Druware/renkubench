#!/bin/bash
# x86_64.sh [<base tree>]: build the x86_64 kit, app and hpkg (SPEC §4.2). See build.sh for options.
#
# Toolchain: Haiku's gcc 13 cross tools in image renkuos-cross-compiler:x86_64-clang19
# (/tools/cross-tools-x86_64), with a tree configured by
#   ../configure --cross-tools-prefix /tools/cross-tools-x86_64/bin/x86_64-unknown-haiku- \
#     --distro-compatibility default
# and built (at least libroot, libbe, the glue objects and the host tools rc, xres and package)
# in /w/src/generated.x86_64 on volume renkubench-x86_64. Flags: toolchain-x86_64.sh.
set -euo pipefail
export RB_CONTAINER=${RB_CONTAINER:-renkubench-x86_64}
export RB_IMAGE=${RB_IMAGE:-renkuos-cross-compiler:x86_64-clang19}
export RB_VOLUME=${RB_VOLUME:-renkubench-x86_64}
exec "$(dirname "$0")/build.sh" x86_64 "$@"
