#!/usr/bin/env python3
"""truth.py OLD NEW: the differences between two folders, found the slow and simple way."""
import os, sys


def read(root):
    out = {}
    for top, dirs, files in os.walk(root):
        for n in dirs + files:
            p = os.path.join(top, n)
            mode = os.lstat(p).st_mode
            data = os.readlink(p) if os.path.islink(p) else open(p, "rb").read() if os.path.isfile(p) else None
            out[os.path.relpath(p, root)] = (mode, data)
    return out


old, new = read(sys.argv[1]), read(sys.argv[2])
lines = ["deleted " + p for p in old.keys() - new.keys()] + ["new " + p for p in new.keys() - old.keys()]
lines += ["changed " + p for p in old.keys() & new.keys() if old[p] != new[p]]
sys.stdout.write("".join(l + "\n" for l in sorted(lines)))
