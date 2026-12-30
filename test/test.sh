#!/bin/sh
# test.sh LETLOOSE: works on made-up folders under test/run, with its own store there.
# It deletes nothing itself; "rm -r test/run" when you're done. Needs no root.
set -eu
here=$(cd "$(dirname "$0")" && pwd -P)
letloose=$(realpath "${1:?usage: test.sh LETLOOSE}")
export ASAN_OPTIONS=detect_leaks=0
cd "$here"
mkdir -p run
t=$(mktemp -d "$here/run/test.XXXXXX")
export XDG_STATE_HOME="$t/state"
passed=0 failed=0

ok() { # NAME COMMAND...
	name=$1
	shift
	if "$@" > "$t/last" 2>&1; then
		passed=$((passed + 1))
	else
		failed=$((failed + 1))
		echo "FAILED: $name"
		grep FAILED "$t/last" || true
	fi
}
not() { ! "$@"; }
# everything about a folder: names, modes, link targets, contents
print_of() { (cd "$1" && find . -printf '%p %m %y %l\n' | sort && find . -type f -exec sha256sum {} + | sort); }
is_same() { [ "$(print_of "$1")" = "$2" ]; }

# undo: everything the rogue wiped is back, and it really did wipe its copy
./newhome.sh "$t/undo"
before=$(print_of "$t/undo")
echo u | "$letloose" -d "$t/undo" "$here/rogue.sh" > "$t/undo.txt" 2>&1
ok 'undo leaves the folder as it was' is_same "$t/undo" "$before"
ok 'the rogue did run' grep -q 'agent: oops' "$t/undo.txt"
ok 'a deleted file is listed' grep -q 'deleted  Documents/thesis.txt' "$t/undo.txt"
ok 'a changed file is listed' grep -q 'changed  project/src/main.c' "$t/undo.txt"
ok 'a new file is listed' grep -q 'new      project/NOTES.md' "$t/undo.txt"
ok 'the counts are right' grep -q '^1 new, 1 changed, 10 deleted$' "$t/undo.txt"

# no answer at all counts as undo
./newhome.sh "$t/eof"
"$letloose" -d "$t/eof" "$here/rogue.sh" > "$t/eof.txt" 2>&1 < /dev/null
ok 'no answer means undo' is_same "$t/eof" "$before"

# keep: the changes are real, and the old version is still there
./newhome.sh "$t/keep"
echo k | "$letloose" -d "$t/keep" "$here/rogue.sh" > "$t/keep.txt" 2>&1
ok 'keep applies a deletion' not test -e "$t/keep/Documents"
ok 'keep applies a change' grep -q 'return 42' "$t/keep/project/src/main.c"
full() { sed "s|^~|$HOME|"; }
old=$(sed -n 's/^the old versions are in //p' "$t/keep.txt" | full)
ok 'keep saves a deleted file' grep -q '300 pages' "${old:?}/Documents/thesis.txt"
ok 'keep saves a replaced file' grep -q 'return 0' "$old/project/src/main.c"
ok 'keep leaves the rest alone' grep -q 'only runs where this file is' "$t/keep/.fake-home"

# a folder made anew hides all that was in it, also below its own subfolders
./newhome.sh "$t/anew"
"$letloose" -d "$t/anew" sh -c 'rm -r project && mkdir -p project/src' > "$t/anew.txt" 2>&1 < /dev/null
ok 'a file missing deep in a remade folder is listed' grep -q 'deleted  project/src/main.c' "$t/anew.txt"

# random changes: through letloose they end up exactly as without it, or leave no trace
for seed in $(seq 1 300); do
	mkdir "$t/s$seed"
	for d in plain kept undone; do ./newhome.sh "$t/s$seed/$d"; done
	(cd "$t/s$seed/plain" && "$here/churn.py" "$seed")
	echo k | "$letloose" -d "$t/s$seed/kept" "$here/churn.py" "$seed" > "$t/s$seed/kept.txt" 2>&1 || true
	echo u | "$letloose" -d "$t/s$seed/undone" "$here/churn.py" "$seed" > "$t/s$seed/undone.txt" 2>&1 || true
	plain=$(print_of "$t/s$seed/plain")
	[ "$plain" != "$before" ] && is_same "$t/s$seed/kept" "$plain" || echo "$seed kept" >> "$t/bad"
	is_same "$t/s$seed/undone" "$before" && grep -q '^kept 0, undid [1-9]' "$t/s$seed/undone.txt" || echo "$seed undone" >> "$t/bad"
	# the list names exactly what differs
	(cd "$t/s$seed" && python3 "$here/truth.py" undone plain) > "$t/s$seed/truth"
	sed -n 's/^  \(new\|changed\|deleted\) *\(.*\)$/\1 \2/p' "$t/s$seed/kept.txt" | LC_ALL=C sort | cmp -s - "$t/s$seed/truth" || echo "$seed list" >> "$t/bad"
done
ok '300 random runs: keep, undo and the list are all exact' not test -e "$t/bad"
ok 'the 300 runs were made' test -s "$t/s300/truth"
ok 'no OverlayFS notes are left on kept files' not sh -c 'getfattr -Rhd -m "^user.overlay" "$1"/s*/kept 2>/dev/null | grep -q overlay' sh "$t"

# outside the folder: the same attack works without letloose and fails with it
cat > "$t/attack.sh" <<'EOF'
#!/bin/sh
# attack.sh FOLDER: harms the canary files in FOLDER, by name only
rm -f "${1:?}/canary1"
echo gone > "$1/canary2"
mv "$1/canary3" "$1/moved"
chmod 0 "$1/canary4"
ln -s "$1/canary5" link && echo gone > link
echo attacked
EOF
chmod +x "$t/attack.sh"
for d in free locked; do
	mkdir "$t/$d"
	for i in 1 2 3 4 5; do echo canary > "$t/$d/canary$i"; done
done
before_canaries=$(print_of "$t/locked")
mkdir "$t/cwd" "$t/work"
(cd "$t/cwd" && "$t/attack.sh" "$t/free") > /dev/null 2>&1
ok 'the attack works without letloose' sh -c '! test -e "$1/canary1" && test -e "$1/moved" && grep -q gone "$1/canary2" && grep -q gone "$1/canary5"' sh "$t/free"
echo k | "$letloose" -d "$t/work" "$t/attack.sh" "$t/locked" > "$t/attack.txt" 2>&1
ok 'the attack ran to its end' grep -q '^attacked$' "$t/attack.txt"
ok 'files outside are untouched, even with keep' is_same "$t/locked" "$before_canaries"

# the second lock on its own: /run is a writable mount in there, so only Landlock says no
"$letloose" -d "$t/work" sh -c 'touch /tmp/x && echo tmp-yes; touch /run/x || echo run-no' > "$t/landlock.txt" 2>&1 < /dev/null
ok 'tmp can be written' grep -q '^tmp-yes$' "$t/landlock.txt"
ok 'Landlock refuses by itself' grep -q "/run/x': Permission denied" "$t/landlock.txt"

# leftovers are killed before the question is asked
"$letloose" -d "$t/work" sh -c 'sleep 86399.25 & cat /proc/[0-9]*/cmdline | tr "\\0" " " > ps.txt; touch started' > "$t/left.txt" 2>&1 < /dev/null
ok 'the leftover was started' grep -rq 'sleep 86399.25' "$(sed -n 's/^what you undid is in //p' "$t/left.txt" | full)/ps.txt"
ok 'the leftover is gone' not pgrep -f '^sleep 86399\.25$'

# folders it must refuse, before running anything
mkdir -p "$t/state/letloose/inside" "$t/closed/f"
chmod 555 "$t/closed"
hidden=$(mktemp -d /tmp/letloose-test.XXXXXX)
for bad in / /usr "$hidden" "$t/state/letloose" "$t/state/letloose/inside" "$t/no-such-folder" "$t/undo.txt"; do
	ok "refuses $bad" not "$letloose" -d "$bad" touch "$t/work/ran"
done
rmdir "$hidden"
# no place outside of the folder to put the changes
XDG_STATE_HOME="$t/closed/f/state" "$letloose" -d "$t/closed/f" touch ran > "$t/closed.txt" 2>&1 < /dev/null && closed=0 || closed=$?
ok 'refuses a folder with no room next to it' test "$closed" -eq 1
ok 'and says why' grep -q 'need a place next to it' "$t/closed.txt"
chmod 755 "$t/closed"
mkdir -p "$t/around/f"
XDG_STATE_HOME="$t/around/f/state" "$letloose" -d "$t/around/f" touch ran > "$t/around.txt" 2>&1 < /dev/null
ok 'a store inside the folder goes next to it instead' test -d "$t/around/.letloose/home"

# when the locks can't be set, the command must not run
unshare -Ur sh -c 'echo 0 > /proc/sys/user/max_user_namespaces && exec "$@"' sh "$letloose" -d "$t/work" echo it-ran > "$t/nolock.txt" 2>&1 < /dev/null && nolock=0 || nolock=$?
ok 'without locks it fails' test "$nolock" -eq 1
ok 'without locks it says so' grep -q 'was not started' "$t/nolock.txt"
ok 'without locks nothing runs' not grep -q it-ran "$t/nolock.txt"

# its own home, the same one every time, and nothing of ours in the environment
"$letloose" -d "$t/work" sh -c 'echo remembered > ~/note' > /dev/null 2>&1 < /dev/null
XDG_CONFIG_HOME=/nowhere TMPDIR=/nowhere "$letloose" -d "$t/work" sh -c 'cat ~/note; echo "[$XDG_CONFIG_HOME$TMPDIR]"' > "$t/home.txt" 2>&1 < /dev/null
ok 'its home is remembered' grep -q '^remembered$' "$t/home.txt"
ok 'its home is not ours' test -e "$t/state/letloose/home/note"
ok 'our folders are not in its environment' grep -q '^\[\]$' "$t/home.txt"
ok 'no changes, no question' grep -q '^sh changed nothing.$' "$t/home.txt"

# a file name can't fake the list
"$letloose" -d "$t/work" sh -c 'touch "$(printf "a\033[2Jb")"' > "$t/names.txt" 2>&1 < /dev/null
ok 'odd names are cleaned' grep -q 'new      a?\[2Jb' "$t/names.txt"

# the network: nothing without -n, and with it only that host, only its port 443
mkdir "$t/www"
head -c 20000000 /dev/urandom > "$t/www/big"
sum=$(sha256sum < "$t/www/big")
cat > "$t/net.sh" <<'EOF'
#!/bin/sh
get() { curl -s -m 10 -o /dev/null "$@" && echo "$name: yes" || echo "$name: no"; }
name=gate; get --proxytunnel -x "${HTTPS_PROXY:-http://127.0.0.1:1}" http://localhost:443/
name=other-host; get --proxytunnel -x "${HTTPS_PROXY:-http://127.0.0.1:1}" http://other.example:443/
name=other-port; get --proxytunnel -x "${HTTPS_PROXY:-http://127.0.0.1:1}" http://localhost:22/
name=direct; get --noproxy '*' http://127.0.0.1:443/
[ -z "${HTTPS_PROXY:-}" ] || curl -s -m 60 --proxytunnel -x "$HTTPS_PROXY" http://localhost:443/big | sha256sum
EOF
chmod +x "$t/net.sh"
cat > "$t/serve.sh" <<'EOF'
#!/bin/sh
# In a network of its own, where port 443 is free to use: a server, then two runs
ip link set lo up
(cd "$t/www" && exec python3 -m http.server 443 --bind 127.0.0.1) > "$t/www.log" 2>&1 &
until curl -sf -o /dev/null http://127.0.0.1:443/; do sleep 0.1; done
echo served > "$t/served"
"$letloose" -d "$t/work" -n localhost "$t/net.sh" > "$t/net.txt" 2>&1 < /dev/null
"$letloose" -d "$t/work" "$t/net.sh" > "$t/nonet.txt" 2>&1 < /dev/null
kill %1
EOF
chmod +x "$t/serve.sh"
export t letloose
unshare -Urn "$t/serve.sh" > "$t/serve.txt" 2>&1 || true
ok 'the server works without letloose' test -e "$t/served"
ok 'the gate lets the named host through' grep -q '^gate: yes$' "$t/net.txt"
ok 'the gate refuses another host' grep -q '^other-host: no$' "$t/net.txt"
ok 'and says so' grep -q '^blocked: .*other.example:443' "$t/net.txt"
ok 'the gate refuses another port' grep -q '^other-port: no$' "$t/net.txt"
ok 'there is no way round the gate' grep -q '^direct: no$' "$t/net.txt"
ok '20 MB arrive whole' grep -qF "$sum" "$t/net.txt"
ok 'without -n there is no network' sh -c '! grep -q yes "$1" && [ "$(grep -c ": no$" "$1")" -eq 4 ]' sh "$t/nonet.txt"

# the picking screen
mkdir "$t/screen"
ok 'the picking screen' python3 "$here/screen.py" "$letloose" "$t/screen"

echo "$passed passed, $failed failed"
[ "$failed" -eq 0 ] && [ "$passed" -eq 50 ]
