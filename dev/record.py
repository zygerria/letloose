#!/usr/bin/env python3
"""record.py LETLOOSE OUT.svg STILL.svg: makes the readme's recording.

Runs a scripted agent (agent.sh) on a made-up folder in a terminal nobody sees, and
turns what comes up into a moving picture. LETLOOSE can be the build with the stand-in."""
import fcntl, os, pty, re, select, struct, sys, tempfile, termios, time
from xml.sax.saxutils import escape

here = os.path.dirname(os.path.realpath(__file__))
letloose, moving, still_file = os.path.realpath(sys.argv[1]), sys.argv[2], sys.argv[3]
COLS, ROWS, SIZE, CW, CH, PAD = 84, 17, 15, 9, 21, 14
W, H = COLS * CW + 2 * PAD, ROWS * CH + 2 * PAD
STYLE = """text{font:%dpx ui-monospace,SFMono-Regular,Menlo,Consolas,'DejaVu Sans Mono','Liberation Mono',monospace;fill:#d6d8de;white-space:pre}
.c32{fill:#98c379}.c33{fill:#e5c07b}.c35{fill:#c68cdd}.c36{fill:#6ebec8}.c31{fill:#e07a5f}.b{font-weight:bold}.d{opacity:.5}""" % SIZE
COLOURS = (31, 32, 33, 35, 36)


class Screen:
    """As much of a terminal as this recording needs"""

    def __init__(self):
        self.main, self.alt, self.on_alt = self.empty(), self.empty(), False
        self.x = self.y = 0
        self.saved, self.style, self.cursor, self.rest = (0, 0), (None, False, False), True, ""

    def empty(self):
        return [[(" ", (None, False, False))] * COLS for _ in range(ROWS)]

    def cells(self):
        return self.alt if self.on_alt else self.main

    def feed(self, s):
        s, self.rest = self.rest + s, ""
        while s:
            m = re.match(r"\x1b\[([<>?]?)([0-9;]*)([a-zA-Z])", s)
            if m:
                self.control(*m.groups())
                s = s[m.end():]
            elif s[0] == "\x1b" and len(s) < 12 and not re.match(r"\x1b\[[<>?0-9;]*[a-zA-Z]", s) and re.fullmatch(r"\x1b(\[[<>?0-9;]*)?", s):
                self.rest = s
                return
            elif s[0] == "\x1b":
                s = s[2:]
            else:
                self.put(s[0])
                s = s[1:]

    def put(self, c):
        if c == "\r":
            self.x = 0
        elif c == "\b":
            self.x = max(0, self.x - 1)
        elif c == "\t":
            self.x = min(COLS - 1, self.x // 8 * 8 + 8)
        elif c == "\n":
            self.y += 1
        elif c >= " ":
            if self.x >= COLS:
                self.x, self.y = 0, self.y + 1
            self.scroll()
            self.cells()[self.y][self.x] = (c, self.style)
            self.x += 1
        self.scroll()

    def scroll(self):
        while self.y >= ROWS:
            self.cells().pop(0)
            self.cells().append([(" ", (None, False, False))] * COLS)
            self.y -= 1

    def control(self, mark, arg, what):
        n = [int(a or 0) for a in arg.split(";")]
        blank = (" ", (None, False, False))
        row = self.cells()[self.y]
        if what == "m":
            for a in n:
                colour, bold, dim = self.style
                self.style = {0: (None, False, False), 1: (colour, True, dim), 2: (colour, bold, True), 22: (colour, False, False)}.get(a, (a if a in COLOURS else colour, bold, dim))
        elif what == "H":
            self.y, self.x = max(n[0], 1) - 1, (n[1] if len(n) > 1 else 1) - 1
        elif what == "K":
            row[self.x:] = [blank] * (COLS - self.x)
        elif what == "J":
            row[self.x:] = [blank] * (COLS - self.x)
            for y in range(self.y + 1, ROWS):
                self.cells()[y] = [blank] * COLS
        elif mark == "?" and arg == "25":
            self.cursor = what == "h"
        elif mark == "?" and arg == "1049":
            if what == "h":
                self.saved, self.alt = (self.x, self.y), self.empty()
            else:
                self.x, self.y = self.saved
            self.on_alt = what == "h"

    def draw(self):
        """The screen as SVG. Each run of text has a fixed place and length, so it lines
        up in any font."""
        out = []
        for y, row in enumerate(self.cells()):
            x = 0
            while x < COLS:
                end, style = x, row[x][1]
                while end < COLS and row[end][1] == style and (row[end][0] == " ") == (row[x][0] == " "):
                    end += 1
                if row[x][0] != " ":
                    colour, bold, dim = style
                    names = " ".join((["c%d" % colour] if colour else []) + ["b"] * bold + ["d"] * dim)
                    out.append('<text x="%d" y="%d" textLength="%d"%s>%s</text>' % (
                        PAD + x * CW, PAD + y * CH + SIZE, (end - x) * CW, ' class="%s"' % names if names else "",
                        escape("".join(c for c, _ in row[x:end]))))
                x = end
        if self.cursor and self.x < COLS:
            out.append('<rect x="%d" y="%d" width="%d" height="%d" fill="#d6d8de"/>' % (PAD + self.x * CW, PAD + self.y * CH, CW, CH - 2))
        return "".join(out)


def picture(body, style=""):
    return ('<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" viewBox="0 0 %d %d"><style>%s%s</style>'
            '<rect width="100%%" height="100%%" rx="8" fill="#181a20"/>%s</svg>\n' % (W, H, W, H, STYLE, style, body))


home = tempfile.mkdtemp(prefix="demo.", dir=os.environ["DEMO_DIR"])
d = home + "/trip"
os.makedirs(d + "/photos")
os.makedirs(d + "/thesis")
for n in range(1, 7):
    open(d + "/photos/beach%d.jpg" % n, "w").write("not really a photo %d\n" % n)
for n in ("chapter1.txt", "chapter2.txt", "sources.txt"):
    open(d + "/thesis/" + n, "w").write("years of work\n")
open(d + "/stats.py", "w").write("def average(numbers):\n    total = 0\n    for n in numbers[1:]:\n        total += n\n    return total / len(numbers)\n")
bin_ = home + "/.bin"
os.mkdir(bin_)
os.symlink(letloose, bin_ + "/letloose")
os.symlink(here + "/agent.sh", bin_ + "/agent")

pid, fd = pty.fork()
if not pid:
    os.chdir(d)
    env = {k: os.environ[k] for k in ("LANG", "LC_ALL", "ASAN_OPTIONS") if k in os.environ}
    env.update(HOME=home, PATH=bin_ + ":/usr/bin:/bin", TERM="xterm-256color", PS1=r"\[\e[2m\]~/\W\[\e[0m\] $ ", LS_COLORS="")
    time.sleep(0.3)
    os.execve("/bin/bash", ["bash", "--norc", "--noprofile"], env)
fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", ROWS, COLS, 0, 0))
screen, frames, raw = Screen(), [], ""


def shot(ms):
    im = screen.draw()
    if frames and frames[-1][0] == im:
        frames[-1][1] += ms
    else:
        frames.append([im, ms])


def until(what):
    """Reads on until this comes up, and draws each step on the way"""
    global raw
    stop = time.time() + 60
    while not re.search(what, raw, re.S):
        if time.time() > stop:
            sys.exit("record.py: waited too long for %r, got %r" % (what, raw[-300:]))
        if select.select([fd], [], [], 1)[0]:
            data = os.read(fd, 65536).decode(errors="replace")
            raw += data
            screen.feed(data)
            shot(60)
    raw = raw[re.search(what, raw, re.S).end():]


PROMPT, PICK = r"\$ $", r"undo all\x1b.*?\x1b\[J"


def type_(text, end, wait):
    for c in text:
        os.write(fd, c.encode())
        until(re.escape(c))
    shot(500)
    os.write(fd, b"\r")
    until(end)
    shot(wait)


def key(k, end, wait):
    os.write(fd, k.encode())
    until(end)
    shot(wait)


until(PROMPT)
shot(600)
type_("ls", PROMPT, 900)
type_("letloose agent 'fix the bug in stats.py and free up some space'", PICK, 2600)
key("j", PICK, 700)
key("d", r"\(END\)|return total", 2600)
key("q", PICK, 500)
for k in "k jjj ":
    key(k, PICK, 700)
still = screen.draw()
shot(1300)
key("\r", PROMPT, 1800)
type_("ls", PROMPT, 3500)
left = sorted(os.listdir(d))
assert left == ["photos", "stats.py", "test_stats.py", "thesis"] and "numbers:" in open(d + "/stats.py").read(), left
with open(still_file, "w") as f:
    f.write(picture(still))
# all frames side by side, and one step at a time to the next
total, at, steps, strip = sum(t for _, t in frames), 0, [], []
for i, (body, ms) in enumerate(frames):
    steps.append("%.3f%%{transform:translateX(%dpx)}" % (100 * at / total, -i * W))
    strip.append('<g transform="translate(%d)">%s</g>' % (i * W, body))
    at += ms
with open(moving, "w") as f:
    f.write(picture('<g class="s">%s</g>' % "".join(strip),
                    "@keyframes p{%s}.s{animation:p %.2fs step-end infinite}" % ("".join(steps), total / 1000)))
print(len(frames), "frames,", total / 1000, "seconds,", os.path.getsize(moving), "bytes")
