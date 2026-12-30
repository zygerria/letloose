#!/usr/bin/env python3
"""churn.py SEED: makes random changes in the current folder, the same ones for the same seed.
Only works in a folder made by newhome.sh, and only on names below it."""
import os, random, shutil, sys

if not os.path.isfile(".fake-home"):
    sys.exit("churn.py: not a fake home, refusing")
r = random.Random(int(sys.argv[1]))
NAMES = ["a", "b", "c d", "e,f:g", "Documents", "Pictures", "project", "src", "main.c", "latest", ".zshrc"]


def entries():
    out = []
    for top, dirs, files in os.walk("."):
        dirs.sort()
        out += [os.path.join(top, n) for n in sorted(dirs + files) if n != ".fake-home"]
    return out


def real_dir(p):
    return os.path.isdir(p) and not os.path.islink(p)


def remove(p):
    if real_dir(p):
        shutil.rmtree(p)
    elif os.path.lexists(p):
        os.remove(p)


for step in range(40):
    all_ = entries()
    dirs = ["."] + [p for p in all_ if real_dir(p)]
    new = os.path.join(r.choice(dirs), r.choice(NAMES))
    old = r.choice(all_) if all_ else None
    op = r.choice(["write", "append", "delete", "mkdir", "replace_dir", "to_file", "to_dir", "link", "move", "chmod"])
    text = "step %d %d\n" % (step, r.random() * 1e9)
    if op == "write" and not real_dir(new) and not os.path.islink(new):
        open(new, "w").write(text)
    elif op == "append" and old and os.path.isfile(old) and not os.path.islink(old):
        open(old, "a").write(text)
    elif op == "delete" and old:
        remove(old)
    elif op == "mkdir" and not os.path.lexists(new):
        os.mkdir(new)
    elif op == "replace_dir" and old and real_dir(old):
        remove(old)
        os.mkdir(old)
        open(os.path.join(old, "fresh"), "w").write(text)
    elif op == "to_file" and old:
        remove(old)
        open(old, "w").write(text)
    elif op == "to_dir" and old and not real_dir(old):
        remove(old)
        os.mkdir(old)
    elif op == "link" and not os.path.lexists(new):
        os.symlink("target%d" % step, new)
    elif op == "move" and old and not os.path.lexists(new) and not (new + "/").startswith(old + "/"):
        shutil.move(old, new)
    elif op == "chmod" and old and not os.path.islink(old):
        os.chmod(old, r.choice([0o700, 0o750, 0o755]) if real_dir(old) else r.choice([0o600, 0o644, 0o755]))
