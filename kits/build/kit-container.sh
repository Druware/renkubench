#!/bin/bash
# kit-container.sh <arch>: build the kit, the app and the hpkg inside the arch's cross-compiler
# container. Called by build.sh (host side), which first copies into $RB_WORK:
#   src/      out-of-tree benchmark sources (kits/src) and, if given, alpha_composite/
#   app/      the renkubench sources (Makefile, VERSION, engine, cli, tests, kits)
#   build/    this script and toolchain-<arch>.sh
#   inputs/   sqlite3.c, sqlite3.h (sha256-checked by build.sh); pagekit/ (the browser page kit,
#             NOTICE-checked by build.sh); webkit/ (haikuwebkit and haikuwebkit_devel packages,
#             sha256-checked by build.sh against kits/build/webkit.lock)
# In-tree benchmarks are built with jam in the configured base tree ($RB_TREE/generated.<arch>);
# out-of-tree sources are compiled with jam's flags (toolchain-<arch>.sh). Nothing in the tree's
# sources is modified; jam only adds outputs under generated.<arch>/objects/.../tests.
# Every command is echoed (set -x) into $RB_WORK/build.log, which is the build record.
# Results in $RB_WORK: kit/, app-out/, renkubench-<version>-<revision>-<arch>.hpkg.
set -euo pipefail
ARCH=$1
TREE=${RB_TREE:-/w/src}
W=${RB_WORK:-/w/renkubench-build}
REVISION=${RB_PKG_REVISION:-1}
G=$TREE/generated.$ARCH
SRC=$W/src
OUT=$W/out
KIT=$W/kit
exec > "$W/build.log" 2>&1

[ -d "$G" ] || { echo "no configured $ARCH tree at $G"; exit 1; }

# only_dir <glob>: the single path matching <glob>, or fail.
only_dir() {
	local matches=( $1 )
	if [ ${#matches[@]} -ne 1 ] || [ ! -e "${matches[0]}" ]; then
		echo "expected exactly one match for $1, got: ${matches[*]}" >&2
		return 1
	fi
	echo "${matches[0]}"
}

# The jam environment comes from the tree's own UserBuildConfig, so jam sees the configuration
# the tree was built with and does not rebuild anything that is already up to date.
ubc() { sed -n "s/^$1 *= *\"\(.*\)\" *;.*/\1/p" "$TREE/build/jam/UserBuildConfig"; }
export HOME=/tmp HAIKU_REVISION=$(ubc HAIKU_REVISION) HAIKU_IMAGE_LABEL=$(ubc HAIKU_IMAGE_LABEL) RENKUOS_BUILD=$(ubc RENKUOS_BUILD)

rm -rf "$OUT" "$KIT" "$W/app-out" "$W/pkg" "$W"/*.hpkg "$W/STATUS.tsv"
mkdir -p "$OUT" "$KIT"
cd "$G"
. "$W/build/toolchain-$ARCH.sh"
HOSTTOOLS=$(only_dir 'objects/linux/*/release/tools')
if [ ! -d "$SRC/alpha_composite" ]; then
	cp -r ../src/tests/servers/app/alpha_composite "$SRC/alpha_composite"
	ALPHA_ORIGIN="base tree src/tests/servers/app/alpha_composite"
else
	ALPHA_ORIGIN="RB_ALPHA_SRC (copied in by build.sh)"
fi

# status <item> <status> <reason>: one line of STATUS.tsv (SPEC §4.3).
status() { printf '%s\t%s\t%s\n' "$1" "$2" "$3" >> "$W/STATUS.tsv"; }
# record <item> <command...>: run a build step and record built/build-failed for <item>.
record() {
	local item=$1
	shift
	if "$@" && [ -f "$OUT/$item" ]; then
		status "$item" built "-"
	else
		status "$item" build-failed "see build.log"
		rm -f "$OUT/$item"
	fi
}

set -x
# 1. In-tree jam targets, rebuilt every time: their previous outputs and objects (test outputs
#    only) are removed first, so jam cannot just report them up to date. -j1: with -j8 the first
#    arm64 attempt raced (links ran before the objects existed).
rm -rf $T/servers/app/benchmark $T/system/kernel/syscall_time $T/system/kernel/syscall_time.o
rm -f $T/system/benchmarks/{syscallbench,ctxbench}{Test,.o}
jam -q -j1 syscallbenchTest ctxbenchTest syscall_time Benchmark || true
set +x
for f in system/benchmarks/syscallbenchTest system/benchmarks/ctxbenchTest \
		system/kernel/syscall_time servers/app/benchmark/Benchmark; do
	record "$(basename "$f")" cp "$T/$f" "$OUT/"
done

# 2. forkbench.c (in tree) uses a K&R main(); clang 19 rejects implicit int, so build it here
#    with -Wno-implicit-int instead of patching the tree.
build_forkbench() {
	$CC $COMMON -Wmissing-prototypes -Wno-implicit-int $SYSINC -c ../src/tests/system/benchmarks/forkbench.c -o $OUT/forkbench.o \
		&& $CC $LINK_PRE $OUT/forkbench.o $LIBS_C -o $OUT/forkbenchTest
}
# 2b. memspeed.c (in tree) times itself with times()/tms_utime, which is broken on arm64 kernels
#     that book user time as system time. walltimes.h, force-included, swaps times() for a
#     CLOCK_MONOTONIC reader; the source is unchanged. Kit name: memspeed_wall.
build_memspeed() {
	$CC $COMMON -Wmissing-prototypes -include $SRC/walltimes.h $SYSINC -c ../src/tests/system/benchmarks/memspeed.c -o $OUT/memspeed.o \
		&& $CC $LINK_PRE $OUT/memspeed.o $LIBS_C -o $OUT/memspeed_wall
}
# 2c. execbench.c: the in-tree file overflows a 12-byte buffer with the 16-digit start time, which
#     corrupts the result on x86_64 (gcc). The kit builds the fixed copy in kits/src (buffers sized,
#     snprintf; same loop and output). Same flags as forkbench. Kit name: execbenchTest.
build_execbench() {
	$CC $COMMON -Wmissing-prototypes $SYSINC -c $SRC/execbench.c -o $OUT/execbench.o \
		&& $CC $LINK_PRE $OUT/execbench.o $LIBS_C -o $OUT/execbenchTest
}
# 3. libroot_bench.c (kits/src, out of tree).
build_libroot_bench() {
	$CC $COMMON -std=gnu11 $SYSINC -c $SRC/libroot_bench.c -o $OUT/libroot_bench.o \
		&& $CC $LINK_PRE $OUT/libroot_bench.o $LIBS_C -o $OUT/libroot_bench
}
# 4. AlphaCompositeBenchmark / AlphaCompositeExactTest against this tree's headers and libbe.
build_alpha() {
	$CC -c $SRC/alpha_composite/$1.cpp $COMMON $CXXFLAGS $CXXINC $SYSINC -iquote $SRC/alpha_composite -o $OUT/$1.o \
		&& $CC $LINK_PRE $OUT/$1.o $LIBS_BE -o $OUT/$1
}
# 4b. rb_sentinel.c (kits/src): the throttle sentinel helper (SPEC §6.3), plain C like libroot_bench.
build_sentinel() {
	$CC $COMMON -std=gnu11 $SYSINC -c $SRC/rb_sentinel.c -o $OUT/rb_sentinel.o \
		&& $CC $LINK_PRE $OUT/rb_sentinel.o $LIBS_C -o $OUT/rb_sentinel
}
# 4c. rb_libprobe.c (kits/src): overlay proof helper (SPEC §7.2), plain C.
build_libprobe() {
	$CC $COMMON -std=gnu11 $SYSINC -c $SRC/rb_libprobe.c -o $OUT/rb_libprobe.o \
		&& $CC $LINK_PRE $OUT/rb_libprobe.o $LIBS_C -o $OUT/rb_libprobe
}
# 4d. rb_stamp.c (kits/src): boot stamp helper run from UserBootscript (SPEC §5.4.5), plain C.
build_stamp() {
	$CC $COMMON -std=gnu11 $SYSINC -c $SRC/rb_stamp.c -o $OUT/rb_stamp.o \
		&& $CC $LINK_PRE $OUT/rb_stamp.o $LIBS_C -o $OUT/rb_stamp
}
# 4e. rb_httpd.c (kits/src): loopback HTTP server of the browser suite (SPEC §5.4.6), plain C;
#     sockets are in libnetwork.
build_httpd() {
	$CC $COMMON -std=gnu11 $SYSINC -I ../headers/os/net -c $SRC/rb_httpd.c -o $OUT/rb_httpd.o \
		&& $CC $LINK_PRE $OUT/rb_httpd.o objects/haiku/$ARCH/release/system/libnetwork/libnetwork.so $LIBS_C -o $OUT/rb_httpd
}
# 4f. wklrun.cpp (kits/src): browser runner (SPEC §5.4.6) against haikuwebkit_devel. The packages
#     are extracted into one directory so the devel package's library symlinks resolve.
#     --allow-shlib-undefined: libWebKitLegacy's own dependencies (icu, curl, ...) are not in
#     the build tree; they are resolved on the target.
WEBKIT=$W/webkit
build_wklrun() {
	ls "$W"/inputs/webkit/haikuwebkit_devel-*.hpkg > /dev/null 2>&1 || return 1
	rm -rf "$WEBKIT" && mkdir -p "$WEBKIT" || return 1
	for package in "$W"/inputs/webkit/*.hpkg; do
		LD_LIBRARY_PATH=$G/objects/linux/lib $HOSTTOOLS/package/package extract -C "$WEBKIT" "$package" || return 1
	done
	$CC -c $SRC/wklrun.cpp $COMMON $CXXFLAGS $CXXINC $SYSINC -I ../headers/os/net \
			-I ../headers/private/netservices -I "$WEBKIT/develop/headers" -o $OUT/wklrun.o \
		&& $CC $LINK_PRE -Xlinker --allow-shlib-undefined $OUT/wklrun.o \
			"$WEBKIT/develop/lib/libWebKitLegacy.so" $LIBS_BE -o $OUT/wklrun
}
# 5. ipcbench.cpp (kits/src, out of tree).
build_ipcbench() {
	$CC -c $SRC/ipcbench.cpp $COMMON $CXXFLAGS $CXXINC $SYSINC -o $OUT/ipcbench.o \
		&& $CC $LINK_PRE $OUT/ipcbench.o $LIBS_BE -o $OUT/ipcbench
}
set -x
record forkbenchTest build_forkbench
record execbenchTest build_execbench
record memspeed_wall build_memspeed
record libroot_bench build_libroot_bench
record AlphaCompositeBenchmark build_alpha AlphaCompositeBenchmark
record AlphaCompositeExactTest build_alpha AlphaCompositeExactTest
record ipcbench build_ipcbench
record rb_sentinel build_sentinel
record rb_libprobe build_libprobe
record rb_stamp build_stamp
record rb_httpd build_httpd
record wklrun build_wklrun
set +x
rm -f $OUT/*.o

# 6. Inputs (arch-independent).
record compile_bench.sh cp ../src/tests/system/benchmarks/compile_bench.sh "$OUT/"
record sqlite3.c cp "$W/inputs/sqlite3.c" "$OUT/"
record sqlite3.h cp "$W/inputs/sqlite3.h" "$OUT/"
# The browser page kit (SPEC §5.4.6): the directory pages/ and its sha256 list pages.sha256,
# which is the kit item (in kit.sha256, so in kit_id and the browser suite_kit_id).
build_pages() {
	rm -rf "$OUT/pages" && cp -r "$W/inputs/pagekit" "$OUT/pages" \
		&& (cd "$OUT/pages" && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum) > "$OUT/pages.sha256"
}
record pages.sha256 build_pages

# 7. The app (engine + CLI) and the engine test binary, same compiler and link as the kit's
#    BeAPI programs, without libbe, plus libnetwork (SNTP clock check, SPEC §6.2; getifaddrs
#    is in libnetwork, its header in headers/compatibility/bsd). driver_settings.h lives in
#    headers/os/drivers.
set -x
make -f "$W/app/Makefile" SRCDIR="$W/app" OUT="$W/app-out" CXX="$CC" AR="$AR" \
	CXXFLAGS="$COMMON $CXXFLAGS $CXXINC $SYSINC -I ../headers/os/drivers -I ../headers/compatibility/bsd" \
	LDFLAGS="$LINK_PRE" LIBS="$GCCSYS/lib/libstdc++.so objects/haiku/$ARCH/release/system/libnetwork/libnetwork.so $LIBS_C"
# Application signature and flags as resources (read by the registrar through BAppFileInfo).
LD_LIBRARY_PATH=$G/objects/linux/lib $HOSTTOOLS/rc/rc -o "$W/app-out/RenkuBench.rsrc" "$W/app/kits/package/RenkuBench.rdef"
LD_LIBRARY_PATH=$G/objects/linux/lib $HOSTTOOLS/xres -o "$W/app-out/RenkuBench" "$W/app-out/RenkuBench.rsrc"
set +x

# 8. Kit directory: items, kit.sha256 (benchmark binaries and inputs only, SPEC §2.6), kit_id
#    and suite_kit_id (SPEC §4.1), STATUS.tsv, build-identity.txt.
ITEMS=$(awk -F'\t' '$2 == "built" { print $1 }' "$W/STATUS.tsv" | LC_ALL=C sort)
for item in $ITEMS; do cp "$OUT/$item" "$KIT/$item"; done
[ ! -f "$KIT/pages.sha256" ] || cp -r "$OUT/pages" "$KIT/pages"
(cd "$KIT" && sha256sum $ITEMS) > "$KIT/kit.sha256"
"$W/build/kit-ids.sh" "$KIT/kit.sha256" "$W/app/kits/suite-items.txt" > "$KIT/kit-ids.txt"
# The suite manifests' kit_items (used at run time) must match suite-items.txt (used here).
for manifest in "$W"/app/kits/suites/*; do
	suite=$(basename "$manifest")
	inManifest=$(awk '$1 == "kit_items" { $1 = ""; print }' "$manifest" | tr -s ' \t' '\n' | grep . | sort)
	inList=$(awk -v s="$suite" '$1 == s { $1 = ""; print }' "$W/app/kits/suite-items.txt" | tr -s ' \t' '\n' | grep . | sort)
	[ "$inManifest" = "$inList" ] || { echo "kit_items of suites/$suite differ from suite-items.txt"; exit 1; }
done
LC_ALL=C sort "$W/STATUS.tsv" > "$KIT/STATUS.tsv"
{
	echo "arch: $ARCH"
	echo "tree: $TREE"
	grep -E "HAIKU_CC_$ARCH|HAIKU_LD_$ARCH|HAIKU_CC_IS_CLANG_$ARCH|HAIKU_KDEBUG" build/BuildConfig || true
	$CC --version | head -1
	echo "UserBuildConfig:"
	cat ../build/jam/UserBuildConfig
	echo "alpha_composite: $ALPHA_ORIGIN"
	echo "haikuwebkit packages (wklrun build, kits/build/webkit.lock):"
	(cd "$W/inputs/webkit" 2>/dev/null && sha256sum *.hpkg) || echo "  none"
	echo "page kit (kits/pages/pages.lock):"
	grep -v '^#' "$W/app/kits/pages/pages.lock" || true
	echo "page kit files: $(grep -c . "$KIT/pages.sha256" 2>/dev/null || echo 0)"
	echo "sources (sha256):"
	(cd "$SRC" && find . -type f | LC_ALL=C sort | xargs sha256sum)
} > "$KIT/build-identity.txt"
cat "$KIT/kit-ids.txt" "$KIT/STATUS.tsv"

# 9. Package (SPEC §2.6): apps/RenkuBench/{RenkuBench,kit/}, bin/renkubench -> the app.
#    The package build refuses a page kit whose NOTICE does not cover it (SPEC §5.4.6).
if [ -d "$KIT/pages" ]; then
	"$W/build/pages/check-notice.sh" "$KIT/pages" || { echo "refusing to package: page kit NOTICE incomplete"; exit 1; }
fi
VERSION=$(cat "$W/app/VERSION")
P=$W/pkg
mkdir -p "$P/apps/RenkuBench" "$P/bin"
cp "$W/app-out/RenkuBench" "$P/apps/RenkuBench/RenkuBench"
cp -r "$KIT" "$P/apps/RenkuBench/kit"
cp -r "$W/app/kits/suites" "$P/apps/RenkuBench/suites"
cp "$W/build.log" "$P/apps/RenkuBench/kit/build.log"
cp "$W/app/LICENSE" "$W/app/NOTICE" "$P/apps/RenkuBench/"
ln -s ../apps/RenkuBench/RenkuBench "$P/bin/renkubench"
# Licenses in PackageInfo.in: "MIT" (renkubench, the Haiku-authored test sources), "Public
# Domain" (SQLite amalgamation) and the page kit's licenses (BSD 2/3-clause, Apache v2, GNU GPL
# v2, GNU LGPL v2/v2.1, MPL v1.1; kit/pages/NOTICE) are system licenses, so package create needs
# no bundled texts; the page kit carries its own copies in kit/pages/LICENSES.
sed -e "s/@VERSION@/$VERSION/g" -e "s/@REVISION@/$REVISION/g" -e "s/@ARCH@/$ARCH/g" \
	"$W/app/kits/package/PackageInfo.in" > "$W/PackageInfo"
HPKG=$W/renkubench-$VERSION-$REVISION-$ARCH.hpkg
set -x
LD_LIBRARY_PATH=$G/objects/linux/lib $HOSTTOOLS/package/package create -q -i "$W/PackageInfo" -C "$P" "$HPKG"
LD_LIBRARY_PATH=$G/objects/linux/lib $HOSTTOOLS/package/package list "$HPKG"
set +x
echo "HPKG $HPKG"
