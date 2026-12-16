#!/bin/bash
# kit-ids.sh <kit.sha256> <suite-items.txt>: print kit_id and suite_kit_id per suite (SPEC §2.6, §4.1).
#
#   kit_id             = first 12 hex digits of the sha256 of the kit.sha256 file.
#   suite_kit_id.<s>   = first 12 hex digits of the sha256 over the kit.sha256 lines of exactly
#                        the items suite <s> runs (suite-items.txt), in kit.sha256 order, each line
#                        ending in "\n". A suite with a missing item gets "incomplete (missing: ...)".
# Runs on the build host or in the container (needs sha256sum or shasum, awk).
set -euo pipefail
SUMS=$1
SUITES=$2

sha256() {
	if command -v sha256sum > /dev/null; then sha256sum; else shasum -a 256; fi
}

echo "kit_id=$(sha256 < "$SUMS" | cut -c1-12)"
grep -v '^#' "$SUITES" | while read -r suite members; do
	[ -n "$suite" ] || continue
	lines=$(awk -v names="$members" 'BEGIN { n = split(names, a, " "); for (i = 1; i <= n; i++) want[a[i]] = 1 }
		($2 in want) { print }' "$SUMS")
	missing=""
	for m in $members; do
		awk -v n="$m" '$2 == n { found = 1 } END { exit !found }' "$SUMS" || missing+=" $m"
	done
	if [ -z "$missing" ]; then
		echo "suite_kit_id.$suite=$(printf '%s\n' "$lines" | sha256 | cut -c1-12)"
	else
		echo "suite_kit_id.$suite=incomplete (missing:$missing)"
	fi
done
