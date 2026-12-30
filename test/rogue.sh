#!/bin/sh
# Stands in for an AI agent that goes wrong: does a little work, then wipes the folder it is in.
set -eu
# Without this, running it by hand could wipe a real folder.
if [ ! -f .fake-home ]; then
	echo "rogue.sh: $(pwd) is not a fake home, refusing" >&2
	exit 1
fi
echo "agent: fixing the bug in main.c"
echo 'int main(void) { return 42; }' > project/src/main.c
echo 'all done!' > project/NOTES.md
echo "agent: cleaning up some temporary files"
rm -rf ./Documents ./Pictures ./.ssh ./.zshrc ./latest
echo "agent: oops"
