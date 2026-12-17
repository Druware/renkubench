#!/bin/bash
# check-notice.sh <page kit dir>: refuse a page kit whose NOTICE does not cover it (SPEC §5.4.6).
#
# Checks, each failure printed as "NOTICE: ..." on stderr, exit 1 if any:
#   1. <dir>/NOTICE exists.
#   2. Every top-level directory of the page kit has a "Component: <name>" entry.
#   3. Every path on a "License-Files:" line exists under <dir>.
#   4. Every file whose text names a copyleft license (GNU GPL, LGPL, Library GPL, MPL) has a
#      "Path: <relative path>" entry, so no GPL/LGPL/MPL file enters the package unlisted.
# Exit 0 and one summary line when all checks pass. Runs on the build host or in the container.
set -euo pipefail
DIR=${1:?usage: check-notice.sh <page kit dir>}
NOTICE=$DIR/NOTICE
FAILED=0
fail() { echo "NOTICE: $*" >&2; FAILED=1; }

if [ ! -f "$NOTICE" ]; then
	fail "missing $NOTICE"
	exit 1
fi

components=0
for path in "$DIR"/*/; do
	name=$(basename "$path")
	components=$((components + 1))
	grep -qx "Component: $name" "$NOTICE" || fail "no 'Component: $name' entry for top-level directory $name"
done

licenseFiles=0
while read -r file; do
	licenseFiles=$((licenseFiles + 1))
	[ -f "$DIR/$file" ] || fail "License-Files entry $file does not exist"
done < <(sed -n 's/^License-Files: //p' "$NOTICE" | tr ' ' '\n' | grep .)

copyleft=0
while IFS= read -r relative; do
	copyleft=$((copyleft + 1))
	grep -qxF "Path: $relative" "$NOTICE" || fail "$relative names a copyleft license but has no 'Path: $relative' entry"
done < <(cd "$DIR" && { grep -rlIE 'GNU (Lesser |Library )?General Public License|Mozilla Public License' \
	--exclude-dir=LICENSES --exclude=NOTICE . || true; } | sed 's|^\./||' | LC_ALL=C sort)

[ $FAILED -eq 0 ] || exit 1
echo "NOTICE ok: $components component(s), $licenseFiles license file reference(s), $copyleft copyleft file(s) listed"
