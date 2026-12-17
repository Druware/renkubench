#!/bin/bash
# fetch-pages.sh <cache dir> <output dir>: build the browser page kit (SPEC §5.4.6).
#
# For each line of pages.lock, takes <cache>/<repository name>-<commit>.tar.gz (downloads the
# GitHub archive of that commit if it is missing), checks its sha256 against the lock, and
# unpacks it unmodified into <output>/<directory>. Then adds this directory's renkubench pages,
# NOTICE and LICENSES/, and runs check-notice.sh, so an incomplete NOTICE stops the build here.
# <output> is replaced. Never runs on the machine under test; nothing is fetched during a run.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
CACHE=${1:?usage: fetch-pages.sh <cache dir> <output dir>}
OUT=${2:?usage: fetch-pages.sh <cache dir> <output dir>}

sha256_of() { if command -v sha256sum > /dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1; }

mkdir -p "$CACHE"
rm -rf "$OUT"
mkdir -p "$OUT"
while read -r directory repository commit sha256; do
	case "$directory" in ''|'#'*) continue ;; esac
	name=$(basename "$repository")
	archive=$CACHE/$name-$commit.tar.gz
	if [ ! -f "$archive" ] || [ "$(sha256_of "$archive")" != "$sha256" ]; then
		curl -fsSL -o "$archive.part" "$repository/archive/$commit.tar.gz"
		mv "$archive.part" "$archive"
	fi
	actual=$(sha256_of "$archive")
	if [ "$actual" != "$sha256" ]; then
		echo "fetch-pages: $archive has sha256 $actual, pages.lock expects $sha256" >&2
		exit 1
	fi
	unpack=$(mktemp -d)
	tar -C "$unpack" -xzf "$archive"
	mv "$unpack/$name-$commit" "$OUT/$directory"
	rmdir "$unpack"
	echo "$directory: $repository @ $commit (archive sha256 $sha256)"
done < "$HERE/pages.lock"

cp -R "$HERE/renkubench" "$OUT/renkubench"
cp -R "$HERE/LICENSES" "$OUT/LICENSES"
cp "$HERE/NOTICE" "$OUT/NOTICE"
"$HERE/check-notice.sh" "$OUT"
