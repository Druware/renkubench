#!/bin/bash
# kit-compare.sh <expected-differences> <new kit.sha256> <reference kit.sha256>
# Acceptance check (SPEC §4.2): every kit item of the reference must be byte-identical in the new kit,
# except the items listed in <expected-differences> ("<item> <reason>" per line, # comments), which
# must differ (a listed item that is identical is a stale entry and fails). Build records (BUILD.md,
# build.log, build-identity.txt) are not kit items. Items only in the new kit are reported as new.
# Prints one line per item; exit 0 if the check passes, 1 otherwise.
set -euo pipefail
EXPECTED=$1
NEW=$2
REFERENCE=$3
STATUS=0
awk 'FILENAME == ARGV[1] { if ($1 !~ /^#/ && NF > 0) { line = $0; sub(/^[^ \t]+[ \t]+/, "", line); allow[$1] = line }; next }
	FILENAME == ARGV[2] { new[$2] = $1; next }
	$2 == "BUILD.md" || $2 == "build.log" || $2 == "build-identity.txt" { print "record    " $2; next }
	!($2 in new) { print "MISSING   " $2; bad = 1; next }
	new[$2] == $1 && ($2 in allow) { print "STALE     " $2 " (listed as expected to differ, but identical)"; bad = 1; next }
	new[$2] == $1 { print "identical " $2; next }
	($2 in allow) { print "expected  " $2 " (differs: " allow[$2] ")"; next }
	{ print "DIFFERENT " $2; bad = 1 }
	END { exit bad }' "$EXPECTED" "$NEW" "$REFERENCE" || STATUS=1
awk 'NR == FNR { old[$2] = 1; next } !($2 in old) { print "new       " $2 }' "$REFERENCE" "$NEW"
exit $STATUS
