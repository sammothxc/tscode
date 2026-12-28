#!/usr/bin/env python3
"""What the terminal's screen must look like after what programs print."""
import os, random, sys
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from terminal import COLS, Screen
bad = 0
def ok(name, cond):
    global bad; bad += not cond; print("ok  " if cond else "FAIL", name)
def text(s): return [bytes(c for c, _ in r).decode("cp437").rstrip() for r in s.cells]
def run(t, rows=4, split=False):
    s = Screen(rows)
    for part in t if split else [t]: s.feed(part)
    return s
s = run("one\r\ntwo\r\n" + "x" * 81); ok("wraps", text(s) == ["one", "two", "x" * 80, "x"])
s = run("x" * 80 + "\r\ny"); ok("a full line does not wrap by itself", text(s)[:2] == ["x" * 80, "y"])
s = run("".join(f"{i}\r\n" for i in range(9))); ok("scrolls", text(s) == ["6", "7", "8", ""])
s = run("abcdef\x1b[3D\x1b[P\x1b[2@\x1b[1;1HZ\x1b[K"); ok("inserts, deletes, erases", text(s)[0] == "Z")
s = run("abcdef\x1b[1;3H\x1b[2P\x1b[1;2H\x1b[@"); ok("moves the rest of a line", text(s)[0] == "a bef")
s = run("1\r\n2\r\n3\r\n4\x1b[2;3r\x1b[3;1H\nnew\x1b[r"); ok("scrolls a region", text(s) == ["1", "3", "new", "4"])
s = run("1\r\n2\r\n3\r\n4\x1b[2;1H\x1b[L"); ok("inserts a line", text(s) == ["1", "", "2", "3"])
s = run("1\r\n2\r\n3\r\n4\x1b[1;1H\x1bM"); ok("scrolls back", text(s) == ["", "1", "2", "3"])
s = run("shell\x1b[?1049h\x1b[Hvim\x1b[?1049l"); ok("alternate screen comes back", text(s)[0] == "shell" and s.x == 5)
s = run("\x1b[1;31mR\x1b[0;44mB\x1b[7mI\x1b[0;38;5;196mX\x1b[38;2;0;200;0mG\x1b[mn"); ok("colors", [a for _, a in s.cells[0][:6]] == [0x0C, 0x17, 0x71, 0x0C, 0x0A, 0x07])
s = run("é─│█❯☃\x1b(0qx\x1b(B e\u0301 \u4e2d."); ok("characters", bytes(c for c, _ in s.cells[0][:15]) == b"\x82\xc4\xb3\xdb>?\xc4\xb3 e ? . ")
s = run("\x1b]0;title\x07a\x1b]P7aabbccb\x1b[?2004hc\x1bP1$r\x1b\\d"); ok("ignores what it should", text(s)[0] == "abcd")
s = run("a\x1b[1;33mbc\x1b]0;t\x07d\x1b[2Ce", split=True); ok("sequences in pieces", text(s)[0] == "abcd  e" and s.cells[0][1][1] == 0x0E)
got = []; s = Screen(4, got.append); s.feed("ab\x1b[6n\x1b[c"); ok("answers questions", got == [b"\x1b[1;3R", b"\x1b[?6c"])
s = run("ab\x1b[31mc"); ok("packs", s.packed(0) == b"\x07\x02ab\x04\x01c" and s.packed(1) == b"")
s = run("1\r\n2\r\n3\r\n4"); s.resize(2); a = text(s); s.resize(3); ok("resizes around the cursor", a == ["3", "4"] and text(s) == ["3", "4", ""] and s.y == 1)
rnd = random.Random(1); parts = ["\x1b[", "\x1b", "\x1b]", "?", ";", "0", "7", "99999", "x" * 30, "\r", "\n", "\b", "\t", "é", "中"] + list("ABCDEFGHJKLMPSTXdfhlmnrsuc@`(") + ["\x1b[2;3r", "\x1b[?6h", "\x1b[?1049h", "\x1b[?1049l", "\x1b[4h", "\x1b7", "\x1b8", "\x1bM"]
s = Screen(8); fine = True
for i in range(60000):
    s.feed(rnd.choice(parts))
    if i % 5000 == 0: s.resize(rnd.randint(1, 20))
    fine = fine and len(s.cells) == s.rows and 0 <= s.y < s.rows and 0 <= s.x < COLS and len(s.cells[s.y]) == COLS
ok("survives garbage", fine and all(len(r) == COLS for r in s.cells) and all(len(s.packed(y)) <= 240 for y in range(s.rows)))
sys.exit(bad > 0)
