#!/usr/bin/env bash
# A failed CI step's logs as annotations on the job: the lines that name an
# error, then each log's end. They show on the pull request and the commit,
# and through the checks API, where the logs themselves need a sign-in.
#   .github/report-failure.sh <log> ...   (a log that is not there is passed over)
# An annotation's newlines are written %0A, a % as %25 (GitHub's escaping).
escape() { sed -e 's/%/%25/g' -e 's/\r//g' | awk '{ printf "%s%%0A", $0 }'; }
for log in "$@"; do
  [ -s "$log" ] || continue
  errors=$(grep -n -i -E 'error|fail|fatal' "$log" | grep -v -E '^\s*[0-9]+:\s*-- ' | head -n 80)
  if [ -n "$errors" ]; then
    echo "::error title=${log} - the lines that name an error::$(printf '%s\n' "$errors" | escape)"
  fi
  echo "::error title=${log} - its last 120 lines::$(tail -n 120 "$log" | escape)"
done
