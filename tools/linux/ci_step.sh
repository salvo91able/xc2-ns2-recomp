#!/bin/bash
# Run one CI step and post the end of its output as an annotation, which can be read without the job logs.
set -o pipefail
name=$1
shift
log=$(mktemp)
"$@" 2>&1 | tee "$log"
rc=${PIPESTATUS[0]}
kind=notice
[ "$rc" = 0 ] || kind=error
text=$(tail -n 60 "$log" | cut -c1-300 | sed 's/%/%25/g' | awk '{printf "%s%%0A", $0}')
echo "::$kind title=$name (exit $rc)::$text"
exit "$rc"
