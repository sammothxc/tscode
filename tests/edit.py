#!/usr/bin/env python3
"""Undo, the clipboard, comments and searching, as a client sees them."""
import atexit, os, random, re, signal, socket, struct, subprocess, sys, tempfile, time
top = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
root = tempfile.mkdtemp(prefix="tscode-server-edit-"); proj = root + "/proj"; os.mkdir(proj)
def put(p, d): open(p, "wb").write(d)
def get(p): return open(p, "rb").read()
class Srv:
    def __init__(self, port, *more):
        self.port = port; self.p = subprocess.Popen([os.path.abspath(os.environ.get("TSCODE_SERVER", top + "/tscode-server")), "-b", "127.0.0.1", "-p", str(port), "-c", "123456", *more, proj], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        atexit.register(self.p.terminate)
        start = self.p.stdout.readline() + self.p.stdout.readline()
        if "Pairing code" not in start: sys.exit("The server did not start: " + start + self.p.communicate()[0])
    def stop(self): self.p.send_signal(signal.SIGINT); return self.p.communicate(timeout=10)[0]
class C:
    def __init__(self, s, path, code=b"123456"):
        self.s = socket.create_connection(("127.0.0.1", s.port), 15); self.f = self.s.makefile("rb")
        self.op(b"H", b"\10" + code + b"\0" + path); self.first = self.msg()
    def op(self, k, a=b""): self.s.sendall(bytes([len(a) + 2]) + k + a)
    def msg(self):
        h = self.f.read(2)
        return self.f.read(struct.unpack("<H", h)[0]) if len(h) == 2 else b""
    def until(self, k):
        while (m := self.msg()) and m[:1] != k: pass
        return m
bad = 0
def ok(name, cond):
    global bad; bad += not cond; print("ok  " if cond else "FAIL", name)
# below 32768: Linux gives higher ports to outgoing connections
base = 16000 + os.getpid() * 20 % 5000
class E(C):
    """keeps the text as a client would, from what it is told"""
    def __init__(self, s, path): super().__init__(s, path); self.t = [None] * struct.unpack("<H", self.first[3:5])[0]; self.fill()
    def fill(self):
        for i in range(0, len(self.t), 200): self.op(b"G", struct.pack("<HB", i, 200))
        self.sync()
    def sync(self):
        """handle all messages up to the answer to a last, harmless frame"""
        self.said = b""; self.op(b"U"); self.sent = getattr(self, "sent", 0)
        while m := self.msg():
            if m[:1] == b"t": l, cut, n = struct.unpack("<HBB", m[3:7]); self.t[l] = m[7:7 + n]
            if m[:1] == b"e": first, gone, new, l, c, self.dirty = struct.unpack("<HHHHBB", m[3:13]); self.t[first:first + gone] = [None] * new; self.at = (l, c)
            if m[:1] == b"f":
                self.rows, self.top, self.found, self.pick = struct.unpack("<HHHH", m[3:11]); p, self.hits = 11, []
                while p < len(m): i, l, c, n = struct.unpack("<HHBB", m[p:p + 6]); self.hits.append((l if l < 65535 else None, c, m[p + 6:p + 6 + n], i)); p += 6 + n
            if m[:1] == b"m": self.said = m[3:]
            if m[:1] == b"a" and struct.unpack("<H", m[1:3])[0] == self.count & 0xffff: break
    def op(self, k, a=b""): self.count = getattr(self, "count", -1) + 1; super().op(k, a)
    def do(self, k, a=b""):
        self.op(k, a); self.sync()
        if None in self.t: self.fill()
        return b"\n".join(self.t)
def sp(*a): return struct.pack("<HBHB", *a)
def src(every, l, c, t): return struct.pack("<BHBB", every, l, c, 5) + t
put(proj + "/e.c", b"one two\n  three\n\nfour One\n"); s = Srv(base + 11); c = E(s, b"e.c")
ok("copies", c.do(b"Y", b"\0" + sp(0, 4, 1, 4)) == b"one two\n  three\n\nfour One\n" and c.said == b"Copied 2 lines")
ok("pastes over a selection", c.do(b"V", sp(3, 0, 3, 4)) == b"one two\n  three\n\ntwo\n  th One\n" and c.at == (4, 4) and c.dirty == 1)
ok("cuts", c.do(b"Y", b"\1" + sp(0, 3, 3, 0)) == b"onetwo\n  th One\n" and c.at == (0, 3))
ok("select all is column 255", c.do(b"Y", b"\2" + sp(0, 0, 2, 255)) == b"")
ok("undoes", c.do(b"Z", b"\0") == b"onetwo\n  th One\n" and c.do(b"Z", b"\0") == b"one two\n  three\n\ntwo\n  th One\n" and c.dirty == 1)
ok("to the saved text, which is then not unsaved", c.do(b"Z", b"\0") == b"one two\n  three\n\nfour One\n" and c.dirty == 0)
c.do(b"Z", b"\0"); ok("says when there is no more", c.said == b"Nothing to undo")
ok("redoes", [c.do(b"Z", b"\1") for _ in "123"][-1] == b"" and c.do(b"Z", b"\1") == b"" and c.said == b"Nothing to redo"); [c.do(b"Z", b"\0") for _ in "123"]
for i, ch in enumerate(b"int x"): c.op(b"R", struct.pack("<HBB", 2, i, 0) + bytes([ch]))
c.op(b"N", b"\2\0\5"); c.t.append(None); c.fill(); ok("typing is undone a word at a time", c.do(b"Z", b"\0").split(b"\n")[2] == b"int " and c.do(b"Z", b"\0").split(b"\n")[2] == b"" and c.do(b"Z", b"\1").split(b"\n")[2] == b"int "); c.do(b"Z", b"\0")
c.op(b"R", b"\0\0\6\1"); c.op(b"R", b"\0\0\5\1"); c.fill(); ok("so is backspacing", c.t[0] == b"one t" and c.do(b"Z", b"\0").split(b"\n")[0] == b"one two" and c.at[:2] == (0, 7))
c.op(b"R", b"\0\0\0\1"); c.op(b"R", b"\0\0\0\1"); c.fill(); ok("and deleting", c.t[0] == b"e two" and c.do(b"Z", b"\0").split(b"\n")[0] == b"one two")
c.do(b"F", src(0, 0, 3, b"ONE")); ok("finds whatever the capitals, from the cursor on", c.found == 2 and c.pick == 1 and [h[:3] for h in c.hits] == [(0, 0, b"one two"), (3, 5, b"One")])
c.do(b"F", src(0, 3, 6, b"one")); ok("goes around", c.pick == 0); c.do(b"F", src(0, 0, 0, b"nope")); ok("says when there is none", c.said == b"Not found" and c.pick == 65535 and c.rows == 0)
c.do(b"F", src(0, 0, 0, b"one")); ok("replaces one and goes to the next", c.do(b"W", b"\0\0\0" + b"1one").split(b"\n")[0] == b"1one two" and c.pick == 1 and c.hits[0][:2] == (0, 1))
c.op(b"R", b"\0\0\0\0ONE "); c.sync(); ok("matches follow what is typed", c.found == 3 and c.pick == 65535 and [h[:2] for h in c.hits] == [(0, 0), (0, 5), (3, 5)]); c.do(b"Z", b"\0"); c.do(b"Z", b"\0"); ok("and undone", c.found == 2 and c.hits[0][:2] == (0, 0))
c.do(b"F", src(0, 0, 0, b"o")); ok("replaces all as one step", c.do(b"W", b"\1\0\0" + b"\\0") == b"\\0ne tw\\0\n  three\n\nf\\0ur \\0ne\n" and c.said == b"Replaced 4" and c.found == 0 and c.do(b"Z", b"\0") == b"one two\n  three\n\nfour One\n")
ok("comments out", c.do(b"C", struct.pack("<HHHB", 0, 3, 1, 4)) == b"// one two\n//   three\n\n// four One\n" and c.at == (1, 7)); ok("and back", c.do(b"C", struct.pack("<HHHB", 0, 3, 1, 7)) == b"one two\n  three\n\nfour One\n" and c.at == (1, 4))
rnd = random.Random(3); seen = [b"\n".join(c.t)]; [c.do(b"Z", b"\0") for _ in "12"]; seen = [b"\n".join(c.t)]
for _ in range(150):
    l = sorted((rnd.randrange(len(c.t)), rnd.randrange(12)) for _ in "12"); l = [(y, min(x, len(c.t[y]))) for y, x in l]; l = l[0] + l[1] if l[0] <= l[1] else l[1] + l[0]
    k = rnd.randrange(6); before = b"\n".join(c.t)
    now = c.do(b"Y", bytes([rnd.randrange(3)]) + sp(*l)) if k < 2 else c.do(b"V", sp(*l)) if k < 4 else c.do(b"C", struct.pack("<HHHB", l[0], l[2], l[2], l[3])) if k == 4 else (c.do(b"F", src(0, 0, 0, b"e")), c.do(b"W", b"\1\0\0" + b"ee"[:rnd.randrange(3)]))[1]
    if len(now) > 3000: now = c.do(b"Y", b"\2" + sp(1, 0, len(c.t) - 1, 255))
    if now != before: seen.append(now)
    c.fill()
back = []
while True:
    back.append(b"\n".join(c.t)); c.do(b"Z", b"\0")
    if c.said == b"Nothing to undo": break
fwd = [back[-1]]
while True:
    c.do(b"Z", b"\1")
    if c.said == b"Nothing to redo": break
    fwd.append(b"\n".join(c.t))
ok(f"{len(back) - 1} random edits undone and redone", back[-1] == b"one two\n  three\n\nfour One\n" and fwd == back[::-1] and len(back) > 80 and all(x in back for x in seen))
c.op(b"S"); c.sync(); ok("what is saved is what is shown", get(proj + "/e.c") == b"\n".join(c.t)); c.s.close(); time.sleep(.2); c = E(s, b"e.c"); c.do(b"Z", b"\0"); ok("undo outlasts the connection", b"\n".join(c.t) == back[1]); c.do(b"V", sp(0, 0, 0, 0)); ok("so does the clipboard", c.said != b"Nothing to paste")
put(proj + "/big.txt", b"x\n" * 20000); c = E(s, b"big.txt"); c.op(b"Y", b"\0" + sp(0, 0, 20000, 255)); c.op(b"V", sp(0, 0, 0, 0)); c.sync(); ok("refuses to grow a file past the limit", b"too many lines" in c.said); s.stop()
os.mkdir(proj + "/sub"); put(proj + "/sub/deep.c", b"a needle\r\nb\r\n"); put(proj + "/B.txt", b"Needle needle\n"); put(proj + "/bin", b"needle\0"); put(proj + "/skip.o", b"needle\n"); put(proj + "/.gitignore", b"*.o\n")
put(root + "/out", b"needle\n"); os.symlink(root + "/out", proj + "/link"); put(proj + "/main.c", b"x\nneedle = 1;\n")
subprocess.check_call(["git", "init", "-q", proj]); s = Srv(base + 12); c = E(s, b"main.c"); c.op(b"P", b"\0\0")
def names(c): return [(h[0], h[2]) for h in c.hits]
c.do(b"F", src(1, 0, 0, b"needle")); pick, top_ = c.pick, c.top; c.do(b"M", b"\0\0"); ok("searches all files, but not ignored, binary or outside ones", c.found == 4 and names(c) == [(None, b"B.txt"), (0, b"Needle needle"), (0, b"needle"), (None, b"main.c"), (1, b"needle = 1;"), (None, b"sub/deep.c"), (0, b"needle")])
ok("starting with this one", pick == 4 and top_ == 1 and c.hits[4][3] == struct.unpack("<H", c.first[7:9])[0])
c.do(b"M", b"\5\0"); ok("sends the rows asked for", c.top == 5 and names(c) == [(None, b"sub/deep.c"), (0, b"needle")])
c.op(b"E", struct.pack("<H", c.hits[0][3])); ok("which can be opened", c.until(b"o")[9:] == b"sub/deep.c"); c.s.close(); time.sleep(.2); c = E(s, b"main.c"); c.op(b"P", b"\0\0"); c.op(b"R", b"\0\0\0\0needle "); c.do(b"F", src(1, 0, 0, b"NEEDLE")); ok("unsaved edits are searched too", c.found == 5)
c.do(b"W", b"\1\0\0pin"); ok("replaces in all files", c.said == b"Replaced 5 in 3 files" and get(proj + "/B.txt") == b"pin pin\n" and get(proj + "/sub/deep.c") == b"a pin\r\nb\r\n" and c.t[:2] == [b"pin x", b"pin = 1;"])
ok("but not in others", get(root + "/out") == b"needle\n" and get(proj + "/skip.o") == b"needle\n" and get(proj + "/bin") == b"needle\0"); ok("one that is open waits to be saved", get(proj + "/main.c") == b"x\nneedle = 1;\n" and c.dirty == 1)
c.s.close(); time.sleep(.2); c = E(s, b"B.txt"); ok("a file it changed can be undone", c.do(b"Z", b"\0") == b"Needle needle\n")
put(proj + "/sub/deep.c", b"pin\n"); c.do(b"F", src(1, 0, 0, b"pin")); put(proj + "/sub/deep.c", b"changed\n"); c.do(b"W", b"\0" + struct.pack("<H", c.rows - 1) + b"x"); ok("leaves alone what changed meanwhile", c.said == b"That has changed since" and get(proj + "/sub/deep.c") == b"changed\n")
out = s.stop(); ok("nothing went wrong in the server", "Traceback" not in out and "Protocol" not in out)
sys.exit(bad > 0)
