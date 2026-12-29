#!/usr/bin/env python3
"""The git panel, on throwaway repositories with a home folder and remotes of their own."""
import atexit, os, random, re, shutil, signal, socket, struct, subprocess, sys, tempfile, time
from http_remote import serve
top = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
root = tempfile.mkdtemp(prefix="tscode-server-git-"); proj = root + "/proj"; os.mkdir(proj)
atexit.register(shutil.rmtree, root, ignore_errors=True)      # it gets very many files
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
base = 21000 + os.getpid() * 20 % 5000
os.environ.update(HOME=root, GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=root + "/config", XDG_CONFIG_HOME=root, TMPDIR=root)
for v in ("SSH_AUTH_SOCK", "GIT_ASKPASS", "SSH_ASKPASS"): os.environ.pop(v, None)
def git(*a, at=proj): return subprocess.run(["git", "-C", at, *a], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True).stdout.strip()
git("config", "--global", "user.name", "t"); git("config", "--global", "user.email", "t@example.invalid"); git("config", "--global", "init.defaultBranch", "main")
NOTHING, COMMIT, ALL, PUSH, PULL, BUSY = range(6)
class G(C):
    def __init__(self, s, path):
        super().__init__(s, path); self.warned, self.flags, self.said, self.rows, self.asks, self.button, self.opens, self.lines, self.edits = [], [], [], [], [], None, [], {}, []; self.op(b"P", b"\0\0"); self.op(b"I", b"\0\0")
    def take(self, m):
        if m[:1] == b"m": self.said.append(m[3:].decode())
        if m[:1] == b"w": self.asks.append((m[3], m[4:].decode()))
        if m[:1] == b"v": self.warned.append((m[4:6], m[6:8], m[8:].split(b"\0")[0].decode(), m[3], m[8:].split(b"\0")[1].decode()))
        if m[:1] == b"o": self.opens.append((m[5], m[9:].decode())); self.lines = {}
        if m[:1] == b"e": self.edits.append(m[3:]); self.unsaved = m[12]
        if m[:1] == b"t": l, cut, n = struct.unpack("<HBB", m[3:7]); self.lines[l] = (cut, m[7:7 + n], m[7 + n:])
        if m[:1] == b"g":
            self.done, self.button, self.n, self.total, first = struct.unpack("<BBHHH", m[3:11]); p, self.rows = 11, []; self.flags.append(self.done)
            while p < len(m): i, k, mark, n = struct.unpack("<HBBB", m[p:p + 5]); self.rows.append((k, chr(mark), m[p + 5:p + 5 + n].decode(), i)); p += 5 + n
    def wait(self, f, t=12):
        end = time.time() + t; self.s.settimeout(t)
        while not f(self):
            if time.time() > end: break
            try: m = self.msg()
            except OSError: break
            if not m: break
            self.take(m)
        good = bool(f(self))
        if not good: print("     ", self.button, self.rows, self.said[-3:], self.asks)
        return good
    def shows(self, *rows, button=None): return self.wait(lambda c: [r[:3] for r in c.rows] == list(rows) and (button is None or c.button == button))
    def id(self, kind, name): return struct.pack("<H", next(r[3] for r in self.rows if r[0] == kind and r[2] == name))
    def x(self, what, a=b""): self.said = []; self.op(b"X", bytes([what]) + a)
    def says(self, t): return self.wait(lambda c: any(t in s for s in c.said))
git("init", "-q"); put(proj + "/a.c", b"one\ntwo\nthree\n"); put(proj + "/b.c", b"b\n"); s = Srv(base); c = G(s, b"a.c")
CH, ST = (0, " ", "CHANGES"), (0, " ", "STAGED")
ok("lists what is new", c.shows(CH, (2, "?", "a.c"), (2, "?", "b.c"), button=ALL)); c.x(1, c.id(2, "a.c")); ok("stages, before there is any commit", c.shows(ST, (1, "A", "a.c"), CH, (2, "?", "b.c"), button=COMMIT)); c.x(1, c.id(1, "a.c")); ok("and takes it back", c.shows(CH, (2, "?", "a.c"), (2, "?", "b.c")))
c.x(1, c.id(2, "a.c")); c.shows(ST, (1, "A", "a.c"), CH, (2, "?", "b.c")); c.x(3, b"first \"$(touch pwned)\""); ok("commits what is staged", c.says("Committed to main") and c.shows(CH, (2, "?", "b.c")) and git("log", "--format=%s") == 'first "$(touch pwned)"' and not os.path.exists(proj + "/pwned"))
c.x(3, b"all"); ok("or all of it", c.says("Committed") and c.shows(button=NOTHING) and git("status", "--porcelain") == "")
git("init", "-q", "--bare", root + "/r.git", at=root); git("remote", "add", "origin", root + "/r.git"); c.op(b"I", b"\xff\xff"); c.op(b"I", b"\0\0"); ok("then the button pushes", c.wait(lambda c: c.button == PUSH))
c.x(4); ok("a new branch too", c.says("Pushed") and c.wait(lambda c: c.button == PULL) and git("rev-parse", "main", at=root + "/r.git") == git("rev-parse", "HEAD")); c.x(5); ok("then it pulls", c.says("There was nothing new"))
git("clone", "-q", root + "/r.git", root + "/other", at=root); put(root + "/other/b.c", b"b2\n"); git("commit", "-qam", "theirs", at=root + "/other"); git("push", "-q", at=root + "/other"); c.x(5); ok("and gets what others did", c.says("Pulled") and get(proj + "/b.c") == b"b2\n")
put(proj + "/a.c", b"one\nTWO\nthree\n"); c.op(b"I", b"\xff\xff"); c.op(b"I", b"\0\0"); ok("any edit makes it commit again", c.shows(CH, (2, "M", "a.c"), button=ALL)); c.op(b"A", b"\0\0")
c.op(b"E", c.id(2, "a.c")); c.wait(lambda c: c.opens and "changes" in c.opens[-1][1]); c.op(b"G", b"\0\0\x28"); ok("shows what changed, read only", c.opens[-1] == (2, "a.c (changes)") and c.wait(lambda c: 4 in c.lines) and [l[1] for _, l in sorted(c.lines.items())][1:] == [b" one", b"-two", b"+TWO", b" three"] and c.lines[2] == (1, b"-two", b"\x43") and c.lines[3][2] == b"\x23")
c.said = []; c.op(b"V", b"\0" * 6); ok("no edit gets into it", c.says("read only")); c.op(b"S"); c.op(b"F", b"\0\0\0\0\5two"); ok("but it can be searched", c.wait(lambda c: True) and c.until(b"f")[7:9] == b"\2\0")
c.s.close(); time.sleep(.2); c = G(s, b"a.c"); c.shows(CH, (2, "M", "a.c")); c.op(b"R", b"\0\0\0\0X"); c.op(b"F", b"\0\0\0\0\5zz"); c.x(3, b"no"); ok("does not commit over unsaved edits", c.wait(lambda c: c.warned) and c.warned[0][2:4] == ("a.c has unsaved edits", 3) and git("status", "--porcelain") == "M a.c")
c.x(2, c.id(2, "a.c")); ok("discards, unsaved edits too", c.says("Discarded") and get(proj + "/a.c") == b"one\ntwo\nthree\n" and c.unsaved == 0); c.op(b"Z", b"\0"); c.op(b"S"); ok("and undo brings it all back", c.says("Saved") and get(proj + "/a.c") == b"Xone\nTWO\nthree\n")
put(proj + "/new", b"n\n"); os.unlink(proj + "/b.c"); c.op(b"I", b"\xff\xff"); c.op(b"I", b"\0\0"); c.shows(CH, (2, "M", "a.c"), (2, "D", "b.c"), (2, "?", "new")); c.x(2, c.id(2, "b.c")); ok("brings a deleted file back", c.says("Discarded") and get(proj + "/b.c") == b"b2\n"); c.x(2, c.id(2, "new")); ok("deletes a new one", c.says("Deleted") and not os.path.exists(proj + "/new"))
c.shows(CH, (2, "M", "a.c")); c.x(3, b"mine"); c.says("Committed"); put(root + "/other/b.c", b"b3\n"); git("commit", "-qam", "more", at=root + "/other"); git("push", "-q", at=root + "/other"); c.x(4); ok("a refused push turns the button to pull", c.says("newer commits to pull first") and c.wait(lambda c: c.button == PULL and c.n == 1))
c.x(5); ok("says when both sides moved on", c.says("Both sides have new commits")); git("pull", "-q", "--no-rebase", "--no-edit"); git("push", "-q")
git("branch", "side"); git("push", "-q", "origin", "main:far"); git("fetch", "-q"); c.x(6); ok("lists the branches", c.wait(lambda c: sorted(r[1] + r[2] for r in c.rows) == [" SWITCH TO", " far", " side", "*main"])); c.x(7, c.id(3, "side")); ok("switches", c.says("Now on side") and git("branch", "--show-current") == "side" and c.wait(lambda c: not c.rows))
git("switch", "-q", "main"); port = serve(root, "me:pa ss*w0rd"); git("remote", "set-url", "origin", f"http://127.0.0.1:{port}/r.git"); git("config", "http.receivepack", "true", at=root + "/r.git"); put(proj + "/b.c", b"b4\n"); c.op(b"I", b"\xff\xff"); c.op(b"I", b"\0\0"); c.shows(CH, (2, "M", "b.c")); c.x(3, b"four"); c.says("Committed"); c.wait(lambda c: c.button == PUSH)
c.x(4); ok("asks for a name", c.wait(lambda c: c.asks == [(1, f"Username for 127.0.0.1:{port}:" if port < 10000 else f"Username for <7.0.0.1:{port}:")])); c.op(b"Q", b"\1me"); ok("and a password, hidden", c.wait(lambda c: len(c.asks) == 2 and c.asks[1][0] == 2 and c.asks[1][1].startswith("Password for "))); c.op(b"Q", b"\1pa ss*w0rd")
ok("and pushes with them", c.says("Pushed") and git("rev-parse", "main", at=root + "/r.git") == git("rev-parse", "HEAD")); ok("keeping them nowhere", "w0rd" not in subprocess.run(["grep", "-r", "w0rd", root], stdout=subprocess.PIPE, text=True).stdout)
c.asks = []; c.x(5); c.wait(lambda c: c.asks); c.op(b"Q", b"\1me"); c.wait(lambda c: len(c.asks) == 2); c.op(b"Q", b"\1wrong"); ok("says when the password is wrong", c.says("Not logged in")); c.asks = []; c.wait(lambda c: c.button != BUSY); c.x(5); c.wait(lambda c: c.asks); c.op(b"Q", b"\0"); ok("can be cancelled", c.says("Not logged in"))
c.wait(lambda c: c.button != BUSY); c.asks = []; c.x(5); c.wait(lambda c: c.asks); c.x(4); ok("one thing at a time", c.says("still busy")); t = time.time(); c.s.close(); time.sleep(.5); c = G(s, b"a.c"); ok("a lost connection does not leave it hanging", c.wait(lambda c: c.button == PULL, 6)); c.x(5); c.wait(lambda c: c.asks)
t = time.time(); out = s.stop(); ok("nor does stopping the server", time.time() - t < 3 and "Traceback" not in out and "Protocol" not in out)
hook = proj + "/.git/hooks/pre-commit"; put(hook, b"#!/bin/sh\ntouch ../hooked\n"); os.chmod(hook, 0o755); put(proj + "/a.c", b"z\n"); s = Srv(base + 1, "--no-terminal"); c = G(s, b"b.c"); ok("--no-terminal still shows changes", c.shows(CH, (2, "M", "a.c"))); c.x(3, b"no"); ok("but does nothing with them", c.says("--no-terminal") and git("status", "--porcelain") == "M a.c" and not os.path.exists(root + "/hooked")); s.stop()
os.unlink(hook); git("checkout", "-q", "--", "."); git("remote", "set-url", "origin", root + "/r.git"); git("fetch", "-q"); git("reset", "-q", "--hard", "origin/main")
s = Srv(base + 2); c = G(s, b"a.c"); again = lambda: (c.op(b"I", b"\xff\xff"), c.op(b"I", b"\0\0"))
put(proj + "/a.c", b"disk\n"); again(); c.shows(CH, (2, "M", "a.c")); c.op(b"A", b"\0\0"); c.op(b"E", struct.pack("<H", 1)); c.wait(lambda c: c.opens); c.op(b"R", b"\0\0\0\0X"); c.x(1, c.id(2, "a.c")); ok("staging unsaved edits asks first", c.wait(lambda c: c.warned) and c.warned[0][2] == "a.c has unsaved edits" and git("diff", "--cached") == "")
c.wait(lambda c: c.button != BUSY); c.warned = []; h = struct.pack("<H", c.rows[0][3]); c.x(1, h); ok("on the heading too", c.wait(lambda c: c.warned) and c.warned[0][0] == h and git("diff", "--cached") == ""); c.wait(lambda c: c.button != BUSY); c.x(9, b"\1" + h); ok("and saves and stages", c.shows(ST, (1, "M", "a.c")) and git("show", ":a.c") == get(proj + "/a.c").decode().strip() and b"X" in get(proj + "/a.c"))
def type(): c.wait(lambda c: c.button != BUSY); c.warned = []; c.op(b"R", b"\0\0\0\0U")
type(); c.x(3, b"x"); ok("so does committing, and says what is left out", c.wait(lambda c: c.warned) and c.warned[0][3] == 3 and "not be in it" in c.warned[0][4]); c.wait(lambda c: c.button != BUSY); c.x(9, b"\3x"); ok("then it saves, and commits what is staged", c.says("Committed") and get(proj + "/a.c")[:1] == b"U" and git("show", "HEAD:a.c")[:1] != "U" and c.shows(CH, (2, "M", "a.c")))
type(); c.x(9, b"\3y"); ok("or everything", c.says("Committed") and git("show", "HEAD:a.c")[:2] == "UU" and git("status", "--porcelain") == "")
type(); c.x(5); ok("pulling asks", c.wait(lambda c: c.warned) and c.warned[0][3] == 5 and get(proj + "/a.c")[:3] != b"UUU"); c.wait(lambda c: c.button != BUSY); c.x(9, b"\5"); ok("saves and pulls", c.says("nothing new") and get(proj + "/a.c")[:3] == b"UUU"); c.wait(lambda c: c.button != BUSY); c.x(3, b"z"); c.says("Committed")
git("branch", "twin"); type(); c.x(6); c.wait(lambda c: any(r[2] == "twin" for r in c.rows)); c.wait(lambda c: c.button != BUSY); n = c.id(3, "twin"); c.x(7, n); ok("switching asks", c.wait(lambda c: c.warned) and c.warned[0][0] == n and c.warned[0][3] == 7 and git("branch", "--show-current") == "main"); c.wait(lambda c: c.button != BUSY); c.x(9, b"\7" + n); ok("saves and switches", c.says("Now on twin") and get(proj + "/a.c")[:4] == b"UUUU"); c.wait(lambda c: c.button != BUSY); git("commit", "-qam", "u"); git("switch", "-q", "main"); git("reset", "-q", "--hard", "twin"); time.sleep(1.3)
put(proj + "/a.c", b"first\n"); os.symlink("a.c", proj + "/ln"); git("add", "-A"); git("commit", "-qm", "ln"); os.unlink(proj + "/ln"); os.symlink("b.c", proj + "/ln"); again(); c.shows(CH, (2, "M", "ln")); n = struct.pack("<H", 1)
c.op(b"E", n); time.sleep(.5); c.said = []; t = get(proj + "/b.c"); c2 = c; c.s.close(); time.sleep(.3); c = G(s, b"b.c"); c.shows(CH, (2, "M", "ln")); c.op(b"R", b"\0\0\0\0Q"); c.x(2, c.id(2, "ln")); c.says("Discarded"); c.said = []; c.op(b"S"); ok("discarding a link leaves the file it led to", c.says("Saved") and os.readlink(proj + "/ln") == "a.c" and get(proj + "/b.c") == b"Q" + t); git("checkout", "-q", "--", "b.c")
put(proj + "/no", b"n\n"); os.chmod(proj + "/no", 0); again(); c.wait(lambda c: any(r[2] == "no" for r in c.rows)); c.said = []; c.op(b"E", c.id(2, "no")); ok("an unreadable file is only a message", c.says("Permission denied")); os.unlink(proj + "/no")
put(proj + "/b.c", b"find me\n"); again(); c.shows(CH, (2, "M", "b.c")); c.opens = []; n = c.id(2, "b.c"); c.op(b"E", n); c.wait(lambda c: c.opens); c.op(b"F", b"\0\0\0\0\5find"); m = c.until(b"f"); ok("matches in a changes tab lead there", m[11:13] == n); git("checkout", "-q", "--", "b.c")
put(hook, b"#!/bin/sh\ngit diff --cached --name-only -- '*.c' > ../globbed\necho $LD_LIBRARY_PATH > ../libs\nsleep 1\n"); os.chmod(hook, 0o755); put(proj + "/a.c", b"slow\n"); again(); c.wait(lambda c: ("a.c" in [r[2] for r in c.rows]) and len(c.rows) == 2); c.x(3, b"slow"); time.sleep(.3); c.op(b"I", b"\xff\xff"); c.says("Committed"); time.sleep(.5); c.flags = []; c.op(b"I", b"\0\0"); ok("the message is cleared after closing the panel", c.wait(lambda c: c.flags) and c.flags[0] & 1); c.flags = []; again(); ok("once", c.wait(lambda c: c.flags) and not c.flags[0] & 1); ok("hooks can use wildcards", get(root + "/globbed") == b"a.c\n"); ok("and get the PC's own libraries", get(root + "/libs").decode() == os.environ.get("LD_LIBRARY_PATH", "") + "\n"); os.unlink(hook)
put(proj + "/[ab].c", b"w\n"); put(proj + "/a.c", b"w\n"); again(); c.wait(lambda c: len(c.rows) == 3); c.x(1, c.id(2, "[ab].c")); ok("but file names are no wildcards", c.shows(ST, (1, "A", "[ab].c"), CH, (2, "M", "a.c"))); git("reset", "-q", "--hard")
git("switch", "-qc", "left"); put(proj + "/a.c", b"L\n"); git("commit", "-qam", "L"); git("switch", "-q", "main"); put(proj + "/a.c", b"R\n"); git("commit", "-qam", "R"); git("merge", "left"); head = git("rev-parse", "HEAD"); again(); c.shows(CH, (2, "U", "a.c")); c.x(3, b"m"); ok("does not commit a conflict", c.says("Settle the conflict in a.c") and git("rev-parse", "HEAD") == head); c.wait(lambda c: c.button != BUSY); c.x(1, struct.pack("<H", c.rows[0][3])); ok("nor stage it with all the rest", c.says("Settle") and "UU a.c" in git("status", "--porcelain")); git("merge", "--abort")
ssh = root + "/ssh"; put(ssh, b'#!/bin/sh\nfor i in 1 2 3; do echo x >> ' + root.encode() + b'/tries; "$SSH_ASKPASS" "u@h password: " >/dev/null; done\necho "Permission denied" >&2\nexit 255\n'); os.chmod(ssh, 0o755); git("config", "core.sshCommand", ssh); git("remote", "set-url", "origin", "ssh://u@h/r"); again(); c.wait(lambda c: c.button == PUSH); c.asks = []; c.x(5); c.wait(lambda c: c.asks); c.op(b"Q", b"\0"); ok("ssh asks no more after Esc", c.says("cancelled") and c.wait(lambda c: c.button != BUSY) and [a for a in c.asks if a[0]].__len__() == 1 and get(root + "/tries") == b"x\n")
git("remote", "set-url", "origin", f"http://127.0.0.1:{port}/r.git"); c.asks = []; c.x(4); c.wait(lambda c: c.asks); c.op(b"Q", b"\0"); c.says("cancelled"); ok("nor does a cancelled push", c.wait(lambda c: c.button != BUSY) and len([a for a in c.asks if a[0]]) == 1)
git("fetch", "-q", root + "/r.git", "main", at=root + "/other"); git("reset", "-q", "--hard", "FETCH_HEAD", at=root + "/other"); put(root + "/other/z", b"z\n"); git("add", "-A", at=root + "/other"); git("commit", "-qm", "z", at=root + "/other"); git("push", "-q", "origin", "HEAD:main", at=root + "/other")
c.asks = []; c.x(4); c.wait(lambda c: c.asks); c.op(b"Q", b"\1me"); c.wait(lambda c: len(c.asks) == 2); c.op(b"Q", b"\1pa ss*w0rd"); ok("a refused push shows Pull without asking again", c.says("newer commits") and c.wait(lambda c: c.button == PULL) and len([a for a in c.asks if a[0]]) == 2)
git("reset", "-q", "--hard"); os.mkdir(proj + "/many"); [open(f"{proj}/many/{i}", "w").close() for i in range(66000)]; again(); ok("lives with very many files", c.wait(lambda c: c.button == ALL and c.n == 65535 and c.total == 5000, 20)); out = s.stop(); ok("no errors in all that", "Traceback" not in out and "Protocol" not in out and "exception" not in out); os.rename(proj + "/many", root + "/many")
os.mkdir(proj + "/sub"); put(proj + "/sub/in", b"i\n"); put(proj + "/secret", b"s3\n"); whole = proj; proj += "/sub"; s = Srv(base + 3, "--no-terminal"); c = G(s, b"in"); c.wait(lambda c: "../secret" in [r[2] for r in c.rows]); c.opens = []; c.op(b"E", c.id(2, "../secret")); ok("--no-terminal shows nothing outside the folder", c.says("outside the project folder") and not c.opens); s.stop(); proj = whole
left = [f for f in os.listdir(root) if f.startswith("tscode-git-")]; ok("cleans up after itself", not left)
sys.exit(bad > 0)
