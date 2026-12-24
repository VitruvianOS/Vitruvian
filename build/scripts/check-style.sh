#!/bin/sh
# Style gate over the lines a range adds. Usage: check-style.sh [range]
# Default range is origin/master..HEAD. Exits 1 when anything is flagged.
set -u

range="${1:-origin/master..HEAD}"
status=0

added=$(git diff -U0 "$range" -- '*.c' '*.cpp' '*.h' '*.cc' '*.hpp' \
	':!src/tests*' ':!headers/build' ':!src/build' \
	| awk '
		/^\+\+\+ b\//	{ file = substr($0, 7); next }
		/^@@/		{ split($3, a, ","); line = substr(a[1], 2) + 0; next }
		/^\+/		{ print file ":" line ":" substr($0, 2); line++ }
	')

check()
{
	desc="$1"
	pattern="$2"
	hits=$(printf '%s\n' "$added" | grep -E "$pattern")
	if [ -n "$hits" ]; then
		echo "== $desc"
		printf '%s\n' "$hits" | head -20
		status=1
	fi
}

check "nullptr (use NULL)" ':[0-9]+:.*\bnullptr\b'
check "control flow on one line" \
	':[0-9]+:[[:space:]]*(if|while|for) \(.*\) [^{[:space:]][^{]*;[[:space:]]*$'
check "space indentation" ':[0-9]+:  +[^ */]'
check "trailing whitespace" ':[0-9]+:.*[[:space:]]+$'
check "job code" ':[0-9]+:.*\bc[0-9]{3}\b'
check "legacy name" ':[0-9]+:.*[Hh]aiku'
check "future-work comment" \
	':[0-9]+:.*(//|/\*).*\b(for now|will be added|not yet|planned|later job|TODO)\b'
check "virtual on a definition" ':src/.*\.cpp:[0-9]+:virtual '

exit $status
