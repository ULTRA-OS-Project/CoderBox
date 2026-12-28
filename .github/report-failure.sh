#!/usr/bin/env bash
# A failed CI step's log as annotations on the job: its lines that name an
# error, with the lines around them, then its end. They show on the pull
# request and the commit, and through the checks API, where the logs
# themselves need a sign-in.
#   bash .github/report-failure.sh <log> ...
# The logs are named in the order the steps run: the last one there is the
# failed step's (a step after it never ran). An annotation keeps about 4 KB
# and a step about 10 of them, so each part is cut to fit: at most 5 pieces
# of the error lines (the first ones), 2 of the end (its last lines).
# GitHub's escaping: a newline is %0A, a % is %25, a CR goes.
log=""
for candidate in "$@"; do [ -s "$candidate" ] && log=$candidate; done
[ -n "$log" ] || { echo "::error title=No log::None of $* was written"; exit 0; }

piece=3200   # bytes before escaping: each newline becomes three
annotate() {   # annotate <title> <file> <max pieces> <first|last>
  local title=$1 file=$2 max=$3 from=$4 size total count i start text
  size=$(wc -c < "$file")
  [ "$size" -gt 0 ] || return 0
  total=$(( (size + piece - 1) / piece ))
  count=$(( total < max ? total : max ))
  for ((i = 0; i < count; i++)); do
    if [ "$from" = last ]; then start=$(( size - (count - i) * piece )); else start=$(( i * piece )); fi
    [ "$start" -lt 0 ] && start=0
    text=$(tail -c +$((start + 1)) "$file" | head -c "$piece" | sed -e 's/%/%25/g' -e 's/\r//g' | awk '{ printf "%s%%0A", $0 }')
    echo "::error title=${title} ($((i + 1)) of ${count})::${text}"
  done
}

scratch=$(mktemp)
# Error lines (not CMake's "-- Performing Test ... - Failed" chatter) with
# one line before and four after: CMake names what it could not find on the
# line after "CMake Error"
grep -n -i -E --no-group-separator -B1 -A4 'error|fail|fatal|could not|undefined reference' "$log" \
  | grep -v -E '^[0-9]+[-:]-- ' > "$scratch" || true
annotate "${log} - lines that name an error" "$scratch" 5 first
tail -n 200 "$log" > "$scratch"
annotate "${log} - its end" "$scratch" 2 last
rm -f "$scratch"
