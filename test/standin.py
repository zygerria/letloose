#!/usr/bin/env python3
"""standin.py OLD NEW UPPER: writes the difference into UPPER the way OverlayFS stores it."""
import os, shutil, stat, sys, zlib

old, new, upper = map(os.fsencode, sys.argv[1:])


def kind(p):
    try:
        return stat.S_IFMT(os.lstat(p).st_mode)
    except FileNotFoundError:
        return None


def data(p):
    return os.readlink(p) if os.path.islink(p) else open(p, "rb").read() if os.path.isfile(p) else None


def same(a, b):
    """Folders with all that is in them, too"""
    if kind(a) != kind(b) or os.lstat(a).st_mode != os.lstat(b).st_mode:
        return False
    if kind(a) == stat.S_IFDIR:
        names = os.listdir(a)
        return sorted(names) == sorted(os.listdir(b)) and all(same(os.path.join(a, n), os.path.join(b, n)) for n in names)
    return data(a) == data(b)


def put(src, dst):
    if kind(src) == stat.S_IFDIR:
        shutil.copytree(src, dst, symlinks=True)
    elif kind(src) == stat.S_IFIFO:
        os.mkfifo(dst)
    else:
        shutil.copy2(src, dst, follow_symlinks=False)


def walk(o, n, u):
    for name in sorted(set(os.listdir(o)) | set(os.listdir(n))):
        a, b, c = (os.path.join(d, name) for d in (o, n, u))
        if kind(b) is None:
            os.mknod(c, stat.S_IFCHR, 0)  # a whiteout, which anyone may make
        elif kind(a) is None:
            put(b, c)
        elif same(a, b):
            pass
        elif kind(a) == kind(b) == stat.S_IFDIR and zlib.crc32(b) % 2:
            os.mkdir(c)
            walk(a, b, c)
            os.chmod(c, stat.S_IMODE(os.lstat(b).st_mode))
        else:  # as if it had been removed and made anew
            put(b, c)
            if kind(b) == stat.S_IFDIR:
                os.setxattr(c, "user.overlay.opaque", b"y")


walk(old, new, upper)
