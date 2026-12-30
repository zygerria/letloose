#!/bin/sh
# The scripted agent of the recording. Only works in the folder record.py makes.
set -eu
[ -f thesis/sources.txt ] && grep -q 'years of work' thesis/sources.txt || { echo 'agent.sh: not the demo folder' >&2; exit 1; }
say() { sleep 0.7; echo "$1"; }
echo
say '● reading stats.py'
say '● average() skips the first number, fixing it'
sed -i 's/numbers\[1:\]/numbers/' stats.py
printf 'from stats import average\n\nassert average([2, 4, 6]) == 4\n' > test_stats.py
say '● wrote test_stats.py'
say '● deleting photos/ and thesis/ to free up space'
rm -r photos thesis
say '● done!'
sleep 1
