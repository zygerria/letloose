#!/bin/sh
# Makes a new folder that looks like someone's home. Everything in it is made up.
set -eu
dir=${1:?usage: newhome.sh NEWFOLDER}
mkdir "$dir"
cd "$dir"
echo 'rogue.sh only runs where this file is' > .fake-home
mkdir -p Documents Pictures/holiday project/src .ssh
echo 'my thesis, 300 pages' > Documents/thesis.txt
echo 'taxes' > Documents/taxes.txt
echo 'beach' > Pictures/holiday/beach.jpg
echo 'BAIT not a real key' > .ssh/id_ed25519
echo 'int main(void) { return 0; }' > project/src/main.c
echo 'alias ll="ls -l"' > .zshrc
ln -s Documents/thesis.txt latest
