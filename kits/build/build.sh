#!/bin/bash
# build.sh <arch> [<base tree>]: cross-build the renkubench kit, app and hpkg for <arch> (SPEC §4.2).
# Normally called through kits/build/<arch>.sh, which sets the arch's defaults.
#
# Runs on the build host (macOS or Linux with docker). The build itself runs in the arch's
# cross-compiler container (kit-container.sh) against a configured base tree:
#   <base tree>             path of the base tree inside the container (default /w/src); its
#                           generated.<arch> directory must be configured and built.
# Environment (defaults come from the <arch>.sh wrapper):
#   RB_CONTAINER            container name; started if stopped, created if missing
#   RB_IMAGE, RB_VOLUME     image and volume (mounted at /w) used when creating the container
#   RB_WORK                 work directory inside the container (default /w/renkubench-build)
#   RB_ALPHA_SRC            host directory with AlphaCompositeBenchmark.cpp/AlphaCompositeExactTest.cpp
#                           to use instead of the base tree's src/tests/servers/app/alpha_composite
#   RB_REFERENCE_KIT_SHA256 host path of a previous kit.sha256: every kit item in both lists must
#                           be byte-identical (acceptance test); differences are listed, exit 1
#   RB_EXPECTED_DIFFERENCES file of kit items that are expected to differ from the reference, one
#                           "<item> <reason>" per line (default kits/build/expected-differences-<arch>.txt
#                           if it exists). Each listed item must differ; an identical one fails the
#                           check as a stale entry. All other items must be byte-identical.
#   RB_OUT                  output directory (default <repo>/out/<arch>)
#   RB_CACHE                download cache for the sqlite amalgamation, the page kit archives
#                           and the haikuwebkit packages (default <repo>/out/cache)
#   RB_PKG_REVISION         package revision (default 1)
# Results in RB_OUT: renkubench-<version>-<revision>-<arch>.hpkg, kit/, RenkuBench,
# renkubench_tests, build.log, kit-compare.txt (if RB_REFERENCE_KIT_SHA256 is set).
set -euo pipefail
ARCH=$1
TREE=${2:-/w/src}
REPO=$(cd "$(dirname "$0")/../.." && pwd)
: "${RB_CONTAINER:?set by kits/build/<arch>.sh}" "${RB_IMAGE:?}" "${RB_VOLUME:?}"
W=${RB_WORK:-/w/renkubench-build}
OUTDIR=${RB_OUT:-$REPO/out/$ARCH}
CACHE=${RB_CACHE:-$REPO/out/cache}
C=$RB_CONTAINER

# Pinned sqlite amalgamation (input of the compile suite). The zip's SHA3-256 is the one published
# on https://sqlite.org/download.html; the extracted files are checked against their sha256.
SQLITE_URL=https://sqlite.org/2026/sqlite-amalgamation-3550000.zip
SQLITE_C_SHA256=d16663a4682aed21b2e595c68d94758b94c1efba655636093cf18f12b4c1df5a
SQLITE_H_SHA256=40f64c4288bb9ec835d5f8926bfcbb610e715af625d4041a4d82beaaa3945ed6

sha256_of() { shasum -a 256 "$1" 2>/dev/null | cut -d' ' -f1 || sha256sum "$1" | cut -d' ' -f1; }

mkdir -p "$OUTDIR" "$CACHE"
if [ "$(sha256_of "$CACHE/sqlite3.c" 2>/dev/null)" != "$SQLITE_C_SHA256" ] \
		|| [ "$(sha256_of "$CACHE/sqlite3.h" 2>/dev/null)" != "$SQLITE_H_SHA256" ]; then
	DL=$(mktemp -d)
	curl -fsSL -o "$DL/sqlite.zip" "$SQLITE_URL"
	unzip -q -o -j "$DL/sqlite.zip" '*/sqlite3.c' '*/sqlite3.h' -d "$CACHE"
	rm -rf "$DL"
	[ "$(sha256_of "$CACHE/sqlite3.c")" = "$SQLITE_C_SHA256" ] || { echo "sqlite3.c sha256 mismatch"; exit 1; }
	[ "$(sha256_of "$CACHE/sqlite3.h")" = "$SQLITE_H_SHA256" ] || { echo "sqlite3.h sha256 mismatch"; exit 1; }
fi

# Browser page kit (SPEC §5.4.6): upstream archives at the commits pinned in kits/pages/pages.lock,
# checked against their sha256, plus renkubench's pages, NOTICE and LICENSES. fetch-pages.sh runs
# check-notice.sh, so a page kit whose NOTICE does not cover it stops the build here.
"$REPO/kits/pages/fetch-pages.sh" "$CACHE/pages" "$CACHE/pagekit"

# haikuwebkit and haikuwebkit_devel for wklrun, pinned in kits/build/webkit.lock.
mkdir -p "$CACHE/webkit"
WEBKIT_PACKAGES=()
while read -r arch file url sha256; do
	case "$arch" in ''|'#'*) continue ;; esac
	[ "$arch" = "$ARCH" ] || continue
	if [ "$(sha256_of "$CACHE/webkit/$file" 2>/dev/null)" != "$sha256" ]; then
		curl -fsSL -o "$CACHE/webkit/$file.part" "$url"
		mv "$CACHE/webkit/$file.part" "$CACHE/webkit/$file"
	fi
	[ "$(sha256_of "$CACHE/webkit/$file")" = "$sha256" ] || { echo "$file sha256 mismatch (webkit.lock)"; exit 1; }
	WEBKIT_PACKAGES+=("$file")
done < "$REPO/kits/build/webkit.lock"

if docker container inspect "$C" > /dev/null 2>&1; then
	docker start "$C" > /dev/null
else
	docker run -d --name "$C" -v "$RB_VOLUME:/w" "$RB_IMAGE" sleep infinity > /dev/null
fi

# Fresh inputs in the work directory. COPYFILE_DISABLE and the --no-* options keep macOS tar
# from adding ._ files and extended attribute headers.
docker exec "$C" bash -c "rm -rf '$W/src' '$W/app' '$W/build' '$W/inputs' && mkdir -p '$W/src' '$W/app' '$W/build' '$W/inputs'"
COPYFILE_DISABLE=1 tar --no-xattrs --no-mac-metadata -C "$REPO/kits/src" -cf - . | docker exec -i "$C" tar -C "$W/src" -xf -
COPYFILE_DISABLE=1 tar --no-xattrs --no-mac-metadata -C "$REPO" -cf - Makefile VERSION LICENSE NOTICE engine cli tests kits/package kits/suites kits/suite-items.txt kits/pages/pages.lock \
	| docker exec -i "$C" tar -C "$W/app" -xf -
COPYFILE_DISABLE=1 tar --no-xattrs --no-mac-metadata -C "$REPO/kits/build" -cf - kit-container.sh kit-ids.sh "toolchain-$ARCH.sh" \
	| docker exec -i "$C" tar -C "$W/build" -xf -
COPYFILE_DISABLE=1 tar --no-xattrs --no-mac-metadata -C "$CACHE" -cf - sqlite3.c sqlite3.h | docker exec -i "$C" tar -C "$W/inputs" -xf -
COPYFILE_DISABLE=1 tar --no-xattrs --no-mac-metadata -C "$CACHE" -cf - pagekit | docker exec -i "$C" tar -C "$W/inputs" -xf -
COPYFILE_DISABLE=1 tar --no-xattrs --no-mac-metadata -C "$REPO/kits" -cf - pages/check-notice.sh | docker exec -i "$C" tar -C "$W/build" -xf -
if [ ${#WEBKIT_PACKAGES[@]} -gt 0 ]; then
	docker exec "$C" mkdir -p "$W/inputs/webkit"
	COPYFILE_DISABLE=1 tar --no-xattrs --no-mac-metadata -C "$CACHE/webkit" -cf - "${WEBKIT_PACKAGES[@]}" \
		| docker exec -i "$C" tar -C "$W/inputs/webkit" -xf -
fi
if [ -n "${RB_ALPHA_SRC:-}" ]; then
	docker exec "$C" mkdir -p "$W/src/alpha_composite"
	COPYFILE_DISABLE=1 tar --no-xattrs --no-mac-metadata -C "$RB_ALPHA_SRC" -cf - AlphaCompositeBenchmark.cpp AlphaCompositeExactTest.cpp \
		| docker exec -i "$C" tar -C "$W/src/alpha_composite" -xf -
fi

echo "building $ARCH in container $C (tree $TREE, work $W)"
set +e
docker exec -e RB_TREE="$TREE" -e RB_WORK="$W" -e RB_PKG_REVISION="${RB_PKG_REVISION:-1}" \
	"$C" bash "$W/build/kit-container.sh" "$ARCH"
RESULT=$?
set -e
docker cp "$C:$W/build.log" "$OUTDIR/build.log"
if [ $RESULT -ne 0 ]; then
	tail -30 "$OUTDIR/build.log"
	echo "build failed (exit $RESULT); full log: $OUTDIR/build.log"
	exit 1
fi

VERSION=$(cat "$REPO/VERSION")
HPKG=renkubench-$VERSION-${RB_PKG_REVISION:-1}-$ARCH.hpkg
rm -rf "$OUTDIR/kit" "$OUTDIR/$HPKG" "$OUTDIR/RenkuBench" "$OUTDIR/renkubench_tests" "$OUTDIR/kit-compare.txt"
docker cp "$C:$W/kit" "$OUTDIR/kit"
docker cp "$C:$W/$HPKG" "$OUTDIR/$HPKG"
docker cp "$C:$W/app-out/RenkuBench" "$OUTDIR/RenkuBench"
docker cp "$C:$W/app-out/renkubench_tests" "$OUTDIR/renkubench_tests"

echo "--- STATUS.tsv"
cat "$OUTDIR/kit/STATUS.tsv"
echo "--- kit-ids.txt"
cat "$OUTDIR/kit/kit-ids.txt"
echo "--- package"
echo "$OUTDIR/$HPKG"
shasum -a 256 "$OUTDIR/$HPKG"

FAILED=0
if grep -q 'build-failed' "$OUTDIR/kit/STATUS.tsv"; then
	echo "some kit items failed to build (see STATUS.tsv)"
	FAILED=1
fi

# Acceptance test (SPEC §4.2): every item of the reference kit that is a kit item must be
# byte-identical, except the explicitly listed expected differences (kit-compare.sh).
if [ -n "${RB_REFERENCE_KIT_SHA256:-}" ]; then
	EXPECTED=${RB_EXPECTED_DIFFERENCES:-$REPO/kits/build/expected-differences-$ARCH.txt}
	[ -f "$EXPECTED" ] || EXPECTED=/dev/null
	"$REPO/kits/build/kit-compare.sh" "$EXPECTED" "$OUTDIR/kit/kit.sha256" "$RB_REFERENCE_KIT_SHA256" \
		> "$OUTDIR/kit-compare.txt" && COMPARE=0 || COMPARE=1
	echo "--- byte-identical check against $RB_REFERENCE_KIT_SHA256"
	cat "$OUTDIR/kit-compare.txt"
	if [ $COMPARE -ne 0 ]; then
		echo "ACCEPTANCE FAILED: kit items differ from the reference"
		FAILED=1
	else
		echo "ACCEPTANCE OK: every reference kit item is byte-identical, except the listed expected differences"
	fi
fi
exit $FAILED
