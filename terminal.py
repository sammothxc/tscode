"""A shell on the PC and the screen it draws on. The client is sent finished rows of
characters and colors, so all the escape sequences are dealt with here."""
import codecs
import fcntl
import os
import pty
import re
import signal
import struct
import subprocess
import termios
import unicodedata
from itertools import groupby

COLS = 80
NORMAL = 0x07
PC_COLOR = (0, 4, 2, 6, 1, 5, 3, 7)     # ANSI's order of colors to the PC's

TOKEN = re.compile(r"""
    [^\x00-\x1f\x7f]+                                   # text
  | \x1b\[ [0-?]* [ -/]* [@-~]                          # CSI
  | \x1b\] (?: R | P[0-9a-fA-F]{7} | [^\x07\x1b]* (?: \x07 | \x1b\\ ) )     # titles, palettes
  | \x1b[PX^_] [^\x1b]* \x1b\\                          # other strings
  | \x1b [ -/]+ [0-~]
  | \x1b [0-OQ-WYZ\\`-~]
  | [\x00-\x1a\x1c-\x1f\x7f]
""", re.X)

# characters code page 437 has under other names, or something close to
GLYPHS = {ord(k): v for k, v in {
    "►": 0x10, "◄": 0x11, "▲": 0x1E, "▼": 0x1F, "↑": 0x18, "↓": 0x19, "→": 0x1A, "←": 0x1B, "•": 0x07, "●": 0x07,
    "❯": 0x3E, "➜": 0x1A, "✓": 0xFB, "✔": 0xFB, "✗": 0x78, "✘": 0x78, "…": 0x2E, "‘": 0x27, "’": 0x27, "“": 0x22,
    "”": 0x22, "–": 0x2D, "—": 0x2D, "━": 0xC4, "┃": 0xB3, "╭": 0xDA, "╮": 0xBF, "╰": 0xC0, "╯": 0xD9,
    "\ue0b0": 0x10, "\ue0b2": 0x11}.items()}
LINES = dict(zip("jklmnqtuvwxa~", b"\xd9\xbf\xda\xc0\xc5\xc4\xc3\xb4\xc1\xc2\xb3\xb1\x07"))   # the VT100 drawing set


def glyph(ch):
    """-> its byte in code page 437, or None if it takes no room"""
    n = ord(ch)
    if n < 127:
        return n
    if n in GLYPHS:
        return GLYPHS[n]
    if unicodedata.category(ch) in ("Mn", "Me", "Cf"):
        return None
    try:
        return ch.encode("cp437")[0]
    except UnicodeEncodeError:
        return ord("?")


class Screen:
    """what TERM=linux programs expect of a terminal, near enough"""

    def __init__(self, rows, reply=lambda b: None):
        self.rows, self.reply, self.rest = rows, reply, ""
        self.reset()

    def reset(self):
        self.x = self.y = 0
        self.wrap = False               # the last column was just written
        self.fg = self.bg = None
        self.bold = self.reverse = False
        self.cells = [self.blank() for _ in range(self.rows)]
        self.top, self.bottom = 0, self.rows - 1
        self.origin, self.autowrap, self.insert, self.visible = False, True, False, True
        self.sets, self.shift = ["B", "0"], 0
        self.saved, self.main = None, None

    def attr(self):
        fg = 7 if self.fg is None else self.fg
        bg = 0 if self.bg is None else self.bg & 7
        if self.bold:
            fg |= 8
        if self.reverse:
            fg, bg = bg, fg & 7
        return bg << 4 | fg

    def blank(self):
        return [(32, (self.bg or 0) % 8 << 4 | 7)] * COLS

    def resize(self, rows):
        if rows == self.rows:
            return
        if self.main:
            self.alternate(False)
        cut = max(0, self.y - rows + 1)
        self.cells = self.cells[cut:cut + rows]
        self.cells += [self.blank() for _ in range(rows - len(self.cells))]
        self.y -= cut
        self.rows, self.top, self.bottom = rows, 0, rows - 1
        self.saved = None

    def scroll(self, top, n=1):
        """rows from top to the bottom of the region move up by n, or down if negative"""
        size = self.bottom + 1 - top
        k = min(abs(n), size)
        part, new = self.cells[top:self.bottom + 1], [self.blank() for _ in range(k)]
        self.cells[top:self.bottom + 1] = part[k:] + new if n > 0 else new + part[:size - k]

    def down(self):
        if self.y == self.bottom:
            self.scroll(self.top)
        elif self.y < self.rows - 1:
            self.y += 1

    def go(self, y, x):
        top, bottom = (self.top, self.bottom) if self.origin else (0, self.rows - 1)
        self.y = max(top, min(bottom, y + (self.top if self.origin else 0)))
        self.x = max(0, min(COLS - 1, x))
        self.wrap = False

    def write(self, text):
        attr, drawing = self.attr(), self.sets[self.shift] == "0"
        for ch in text:
            byte = LINES.get(ch) if drawing else None
            if byte is None:
                byte = glyph(ch)
            if byte is None:
                continue
            wide = ord(ch) > 0x10FF and unicodedata.east_asian_width(ch) in "WF"
            for b in (byte, 32) if wide else (byte,):
                if self.wrap:
                    self.x, self.wrap = 0, False
                    self.down()
                row = self.cells[self.y]
                if self.insert:
                    row.insert(self.x, (b, attr))
                    row.pop()
                else:
                    row[self.x] = (b, attr)
                if self.x < COLS - 1:
                    self.x += 1
                else:
                    self.wrap = self.autowrap

    def feed(self, text):
        text, pos = self.rest + text, 0
        self.rest = ""
        while pos < len(text):
            m = TOKEN.match(text, pos)
            if not m:
                if len(text) - pos < 4096:      # the end of it has not come yet
                    self.rest = text[pos:]
                    return
                pos += 1
                continue
            t, pos = m.group(), m.end()
            if t[0] >= " ":
                self.write(t)
            elif t[0] != "\x1b":
                self.control(t)
            elif t[1] == "[":
                self.csi(t[2:-1], t[-1])
            else:
                self.escape(t[1:])

    def control(self, c):
        if c == "\r":
            self.x, self.wrap = 0, False
        elif c in "\n\v\f":
            self.down()
            self.wrap = False
        elif c == "\b":
            self.x, self.wrap = max(0, self.x - 1), False
        elif c == "\t":
            self.x = min(COLS - 1, (self.x | 7) + 1)
        elif c in "\x0e\x0f":
            self.shift = int(c == "\x0e")

    def escape(self, s):
        if s == "7":
            self.save()
        elif s == "8":
            self.restore()
        elif s in "DE":
            self.down()
            self.wrap = False
            if s == "E":
                self.x = 0
        elif s == "M":
            if self.y == self.top:
                self.scroll(self.top, -1)
            elif self.y:
                self.y -= 1
            self.wrap = False
        elif s == "c":
            self.reset()
        elif s[0] in "()" and len(s) == 2:
            self.sets[s[0] == ")"] = s[1]

    def save(self):
        self.saved = self.y, self.x, self.fg, self.bg, self.bold, self.reverse, self.shift, list(self.sets)

    def restore(self):
        if self.saved:
            y, x, self.fg, self.bg, self.bold, self.reverse, self.shift, sets = self.saved
            self.sets = list(sets)
            self.y, self.x, self.wrap = min(y, self.rows - 1), x, False
        else:
            self.go(0, 0)

    def alternate(self, on):
        if on and not self.main:
            self.save()
            self.main, self.cells = self.cells, [self.blank() for _ in range(self.rows)]
        elif not on and self.main:
            self.cells, self.main = self.main, None
            self.restore()

    def csi(self, args, c):
        if args[:1] in ("?", ">", "=", "<"):
            if args[0] == "?" and c in "hl":
                for n in args[1:].split(";"):
                    self.mode(n, c == "h")
            return
        if args and not re.fullmatch(r"[0-9;:]*", args):
            return
        p = [min(int(a), 9999) if a else 0 for a in re.split("[;:]", args)]
        n, row = max(1, p[0]), self.cells[self.y]
        space = (32, self.blank()[0][1])
        if c == "m":
            return self.colors(p)
        if c in "Hf":
            self.go(n - 1, max(1, p[1]) - 1 if len(p) > 1 else 0)
        elif c in "AF":
            self.y = max(self.top if self.y >= self.top else 0, self.y - n)
        elif c in "BEe":
            self.y = min(self.bottom if self.y <= self.bottom else self.rows - 1, self.y + n)
        elif c in "Ca":
            self.x = min(COLS - 1, self.x + n)
        elif c == "D":
            self.x = max(0, self.x - n)
        elif c in "G`":
            self.x = min(COLS, n) - 1
        elif c == "d":
            self.go(n - 1, self.x)
        elif c == "J":
            if p[0] in (0, 1):
                self.csi(str(p[0]), "K")
            for y in range(self.rows):
                if p[0] in (2, 3) or (p[0] == 0 and y > self.y) or (p[0] == 1 and y < self.y):
                    self.cells[y] = self.blank()
        elif c == "K":
            a, b = {0: (self.x, COLS), 1: (0, self.x + 1), 2: (0, COLS)}.get(p[0], (0, 0))
            row[a:b] = [space] * (b - a)
        elif c in "LM":
            if self.top <= self.y <= self.bottom:
                self.scroll(self.y, n if c == "M" else -n)
        elif c in "ST":
            self.scroll(self.top, n if c == "S" else -n)
        elif c in "P@X":
            n = min(n, COLS - self.x)
            if c == "P":
                row[self.x:] = row[self.x + n:] + [space] * n
            elif c == "@":
                row[self.x:] = ([space] * n + row[self.x:])[:COLS - self.x]
            else:
                row[self.x:self.x + n] = [space] * n
        elif c == "r":
            bottom = min(self.rows, p[1] if len(p) > 1 and p[1] else self.rows) - 1
            if n - 1 < bottom:
                self.top, self.bottom = n - 1, bottom
                self.go(0, 0)
        elif c == "s":
            self.save()
        elif c == "u":
            self.restore()
        elif c in "hl" and 4 in p:
            self.insert = c == "h"
        elif c == "n" and p[0] in (5, 6):
            self.reply(b"\x1b[0n" if p[0] == 5 else b"\x1b[%d;%dR" % (self.y + 1, self.x + 1))
        elif c == "c":
            self.reply(b"\x1b[?6c")
        if c in "AFBEeCaDG`JKP@X":
            self.wrap = False
        if c in "EF":
            self.x = 0

    def mode(self, n, on):
        if n == "25":
            self.visible = on
        elif n == "7":
            self.autowrap = on
        elif n == "6":
            self.origin = on
            self.go(0, 0)
        elif n in ("47", "1047", "1049"):
            self.alternate(on)

    def colors(self, p):
        p = list(p)
        while p:
            n = p.pop(0)
            if n == 0:
                self.fg = self.bg = None
                self.bold = self.reverse = False
            elif n == 1:
                self.bold = True
            elif n in (2, 21, 22):
                self.bold = False
            elif n in (7, 27):
                self.reverse = n == 7
            elif n in (39, 49):
                if n == 39:
                    self.fg = None
                else:
                    self.bg = None
            elif n in (38, 48):
                value = None
                if p[:1] == [5] and len(p) > 1:
                    value = nearest256(p[1])
                    del p[:2]
                elif p[:1] == [2] and len(p) > 3:
                    value = nearest(*p[1:4])
                    del p[:4]
                else:
                    p = []
                if n == 38:
                    self.fg = value
                else:
                    self.bg = value
            elif 30 <= n <= 37:
                self.fg = PC_COLOR[n - 30]
            elif 40 <= n <= 47:
                self.bg = PC_COLOR[n - 40]
            elif 90 <= n <= 97:
                self.fg = PC_COLOR[n - 90] | 8
            elif 100 <= n <= 107:
                self.bg = PC_COLOR[n - 100]

    def packed(self, y):
        """-> the row as runs of attribute, length, characters; plain blanks at its end left out"""
        row = self.cells[y]
        end = COLS
        while end and row[end - 1] == (32, NORMAL):
            end -= 1
        out = b""
        for attr, run in groupby(row[:end], key=lambda cell: cell[1]):
            text = bytes(cell[0] for cell in run)
            out += bytes((attr, len(text))) + text
        return out


def nearest(r, g, b):
    top = max(r, g, b)
    if top < 48:
        return 0
    if top - min(r, g, b) < 32:
        return 8 if top < 128 else 7 if top < 208 else 15
    return (r > top // 2) << 2 | (g > top // 2) << 1 | (b > top // 2) | (top > 191) << 3


def nearest256(n):
    if n < 16:
        return PC_COLOR[n & 7] | (n & 8)
    if n < 232:
        n -= 16
        return nearest(*(v and 55 + 40 * v for v in (n // 36, n // 6 % 6, n % 6)))
    return nearest(*[8 + 10 * (min(n, 255) - 232)] * 3)


# what TERM=linux sends for the client's keys: up down left right home end pgup pgdn ins F1..F12
KEYS = [b"\x1b" + k for k in (b"[A", b"[B", b"[D", b"[C", b"[1~", b"[4~", b"[5~", b"[6~", b"[2~", b"[[A", b"[[B",
                             b"[[C", b"[[D", b"[[E", b"[17~", b"[18~", b"[19~", b"[20~", b"[21~", b"[23~", b"[24~")]


class Terminal:
    """a shell in the project folder; it goes on while the panel is hidden or the client away"""

    def __init__(self, folder, loop, changed):
        self.folder, self.loop, self.changed = folder, loop, changed
        self.master, self.child, self.unsent = None, None, b""
        self.screen = Screen(8, self.type)

    def running(self):
        return self.master is not None

    def show(self, rows):
        """make it this high, and start the shell if there is none"""
        if not self.running():
            self.screen = Screen(rows, self.type)
            self.decode = codecs.getincrementaldecoder("utf-8")("replace").decode
            self.master, slave = pty.openpty()
            self.size(rows)
            env = dict(os.environ, TERM="linux")
            for name in ("COLUMNS", "LINES", "COLORTERM", "TERM_PROGRAM"):
                env.pop(name, None)
            try:
                self.child = subprocess.Popen(
                    [os.environ.get("SHELL") or "/bin/sh"], cwd=self.folder, env=env, stdin=slave, stdout=slave,
                    stderr=slave, start_new_session=True, preexec_fn=lambda: fcntl.ioctl(0, termios.TIOCSCTTY, 0))
            except (OSError, subprocess.SubprocessError):
                os.close(self.master)
                self.master = None
                raise
            finally:
                os.close(slave)
            os.set_blocking(self.master, False)
            self.loop.add_reader(self.master, self.output)
        elif rows != self.screen.rows:
            self.screen.resize(rows)
            self.size(rows)

    def size(self, rows):
        fcntl.ioctl(self.master, termios.TIOCSWINSZ, struct.pack("HHHH", rows, COLS, 0, 0))

    def output(self):
        try:
            data = os.read(self.master, 16384)
        except BlockingIOError:
            return
        except OSError:                         # the shell is gone
            data = b""
        if data:
            self.screen.feed(self.decode(data))
        else:
            self.close()
        self.changed()

    def key(self, special, char):
        """special counts from 1 in KEYS; 0 for an ordinary character"""
        if special:
            self.type(KEYS[special - 1] if special <= len(KEYS) else b"")
        elif char == 8:
            self.type(b"\x7f")
        elif char == 127:
            self.type(b"\x1b[3~")
        else:
            self.type(bytes([char]).decode("cp437").encode() if char > 127 else bytes([char]))

    def type(self, data):
        if self.running():
            self.unsent = (self.unsent + data)[-4096:]
            self.push()

    def push(self):
        try:
            self.unsent = self.unsent[os.write(self.master, self.unsent):]
        except BlockingIOError:
            pass
        except OSError:
            self.unsent = b""
        if self.unsent:
            self.loop.add_writer(self.master, self.push)
        else:
            self.loop.remove_writer(self.master)

    def close(self):
        if not self.running():
            return
        self.loop.remove_reader(self.master)
        self.loop.remove_writer(self.master)
        os.close(self.master)
        self.master, self.unsent = None, b""
        try:
            os.killpg(self.child.pid, signal.SIGHUP)
        except OSError:
            pass
        try:
            self.child.wait(0.5)
        except subprocess.TimeoutExpired:
            self.child.kill()
            self.child.wait()
