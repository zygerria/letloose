#!/usr/bin/env python3
"""screen.py LETLOOSE WORKDIR: uses the picking screen like a person would, and
checks the outcome against an expectation worked out separately."""
import fcntl, os, pty, random, re, select, struct, subprocess, sys, termios, time

here = os.path.dirname(os.path.realpath(__file__))
letloose, work = os.path.realpath(sys.argv[1]), sys.argv[2]
ROUNDS = 100
ESC = re.compile(r"\x1b\[[<>?0-9;]*[a-zA-Z]")
ROW = re.compile(r"^ . [› ] ([●○]) (new|changed|deleted) +(.*?)/?(?: {1,}(\d+ files?|permissions|empty))? *│$")
results = []


def ok(name, good, why=""):
    results.append(bool(good))
    if not good:
        print("FAILED: " + name, why)


class Term:
    def __init__(self, args, rows=400, cols=100):
        self.out = ""
        self.pid, self.fd = pty.fork()
        if not self.pid:
            time.sleep(0.05)
            os.execv(letloose, [letloose] + args)
        self.size(rows, cols)

    def size(self, rows, cols):
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))

    def until(self, what, limit=60):
        """Waits for text to come up, and returns all that came up to it"""
        stop = time.time() + limit
        while not re.search(what, self.out):
            if time.time() > stop:
                raise SystemExit("screen.py: waited too long for %r, got %r" % (what, self.out[-600:]))
            if not self.read():
                raise SystemExit("screen.py: ended before %r, got %r" % (what, self.out[-600:]))
        end = re.search(what, self.out).end()
        got, self.out = self.out[:end], self.out[end:]
        return got

    def read(self):
        if select.select([self.fd], [], [], 1)[0]:
            try:
                data = os.read(self.fd, 65536)
            except OSError:
                return False
            self.out += data.decode(errors="replace")
            return bool(data)
        return True

    def send(self, keys):
        os.write(self.fd, keys.encode())

    def key(self, k):
        """Presses a key and returns the screen drawn after it"""
        self.send(k)
        return self.until("undo all\x1b.*?\x1b\\[J")

    def end(self):
        while self.read():
            pass
        return self.out, os.waitstatus_to_exitcode(os.waitpid(self.pid, 0)[1])


def rows(screen):
    lines = ESC.sub("", screen[screen.rindex("letloose"):]).split("\r\n")
    return [m.groups() for m in map(ROW.match, lines) if m]


def read(root):
    out = {}
    for top, dirs, files in os.walk(root):
        for n in dirs + files:
            p = os.path.join(top, n)
            data = os.readlink(p) if os.path.islink(p) else open(p, "rb").read() if os.path.isfile(p) else None
            out[os.path.relpath(p, root)] = (os.lstat(p).st_mode, data)
    return out


def run(*args, cwd=None):
    subprocess.run(args, cwd=cwd, check=True, stdout=subprocess.DEVNULL)


def home(name):
    run(here + "/newhome.sh", work + "/" + name)
    return work + "/" + name


FIRST = "undo all\x1b.*?\x1b\\[J"

# random picks out of random changes
bad, used, some = [], 0, 0
for seed in range(1000, 1000 + ROUNDS):
    plain, picked = home("p%d" % seed), home("q%d" % seed)
    before = read(picked)
    run(here + "/churn.py", str(seed), cwd=plain)
    after = read(plain)
    t = Term(["-d", picked, here + "/churn.py", str(seed)])
    found = rows(t.until(FIRST))
    r = random.Random(seed)
    want = [r.random() < 0.5 for _ in found]
    for w in want:
        screen = t.key("j" if w else " ")
        if not w:
            screen = t.key("j")
    now = rows(screen)
    t.send("\r")
    out, status = t.end()
    if any("…" in f[2] for f in found):
        continue
    used += 1
    some += 0 < sum(want) < len(want)
    expect = dict(before)
    for (_, what, path, note), w in zip(found, want):
        if not w:
            continue
        if note == "permissions":
            expect[path] = after[path]
            continue
        for d, take in ((expect, False), (after, True)):
            for p in [p for p in d if p == path or p.startswith(path + "/")]:
                if take:
                    expect[p] = after[p]
                else:
                    del expect[p]
    if [m == "●" for m, *_ in now] != want or read(picked) != expect or status or "kept %d, undid %d." % (sum(want), len(want) - sum(want)) not in out:
        bad.append(seed)
ok("%d rounds of random picks end up exactly as picked" % used, not bad, bad)
ok("nearly all rounds were usable, with some picked and some not", used > ROUNDS * 0.8 and some > ROUNDS * 0.6, (used, some))

# everything is picked at first; enter keeps it, u and q and ctrl-c undo it, and so does hanging up
for key, kept in (("\r", True), ("u", False), ("q", False), ("\x03", False)):
    h = home("key%d" % ord(key))
    t = Term(["-d", h, here + "/rogue.sh"])
    start = t.until(FIRST)
    between = start[start.index("agent: oops\r\n") + 13:start.index("\x1b[?1049h")]
    ok("only whole escape codes come before the screen", between and not ESC.sub("", between), repr(between))
    t.send(key)
    out, status = t.end()
    ok("key %r" % key, os.path.exists(h + "/Documents") != kept and status == 0, out)
h = home("gone")
t = Term(["-d", h, here + "/rogue.sh"])
t.until(FIRST)
os.close(t.fd)
os.waitpid(t.pid, 0)
ok("hanging up undoes", os.path.exists(h + "/Documents"))

# late answers from the terminal are not keys, and "a" is all or nothing
h = home("junk")
t = Term(["-d", h, here + "/rogue.sh"])
t.until(FIRST)
t.send("\x1b[12;40R\x1b]11;rgb:aaaa/uuuu/qqqq\x1b\\\x1bP1$ru\r q\x1b\\")
ok("answers from the terminal are not keys", all(m == "●" for m, *_ in rows(t.key("g"))))
ok("a picks nothing", all(m == "○" for m, *_ in rows(t.key("a"))))
ok("a picks all", all(m == "●" for m, *_ in rows(t.key("a"))))
t.key("a")
t.send("\r")
out, _ = t.end()
ok("keeping nothing keeps nothing", os.path.exists(h + "/Documents") and "kept 0" in out, out)

# a repository is one thing to pick
for take in (True, False):
    h = home("git%d" % take)
    git = ["git", "-C", h, "-c", "user.name=a", "-c", "user.email=a@b.example"]
    run(*git, "init", "-q")
    run(*git, "add", ".zshrc")
    run(*git, "commit", "-qm", "one")
    t = Term(["-d", h, "sh", "-c", "echo x > x; git add x; git -c user.name=a -c user.email=a@b.example commit -qm two"])
    found = rows(t.until(FIRST))
    ok("a commit is one change to .git", [f[1:3] for f in found] == [("changed", ".git"), ("new", "x")], found)
    if not take:
        t.key(" ")
    t.send("\r")
    t.end()
    log = subprocess.run(git + ["log", "--format=%s"], capture_output=True, text=True).stdout.split()
    whole = subprocess.run(git + ["fsck", "--strict"], capture_output=True).returncode == 0
    ok("the repository is whole, with the commit kept: %s" % take, whole and log == (["two", "one"] if take else ["one"]), log)

# the diff, and a pipe that would make diff wait forever
h = home("diff")
t = Term(["-d", h, "sh", "-c", "echo changed-line >> .zshrc; mkfifo pipe"], rows=30)
t.until(FIRST)
t.send("d")
t.until(r"\+changed-line")
t.send("q")
t.until(FIRST)
t.key("j")
t.key("d")
t.send("u")
ok("the diff can be left again", t.end()[1] == 0)

# the command's own terminal
h = home("tty")
t = Term(["-d", h, "sh", "-c", "ls -1 /dev/pts; stty size; trap 'echo got-int' INT; echo ready; read -r x; read -r x; echo typed-$x; stty size"], rows=33, cols=90)
got = t.until("ready")
ok("it sees no terminal but its own", re.findall(r"^(\w+)\r$", got, re.M)[:2] == ["0", "ptmx"], got)
ok("it knows the size", "33 90" in got, got)
t.send("\x03")
t.until("got-int")
t.size(44, 99)
t.send("\r" if "typed-" in t.out else "")
t.send("hello\r")
got = t.until(r"\d+ \d+\r\n")
t.end()
ok("it hears of a new size", "44 99" in got, got)

# small and odd window sizes don't break it
for size in ((1, 1), (5, 20), (12, 200)):
    h = home("size%d" % size[0])
    t = Term(["-d", h, here + "/rogue.sh"], *size)
    t.until(FIRST)
    for k in "jjjjjjjjjjjjkkkGg":
        t.key(k)
    t.send("u")
    ok("window of %dx%d" % size, t.end()[1] == 0)

print("screen: %d passed, %d failed" % (sum(results), len(results) - sum(results)))
sys.exit(not all(results))
