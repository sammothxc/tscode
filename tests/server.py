#!/usr/bin/env python3
"""What the server must refuse and what it must never lose."""
import atexit, os, signal, socket, struct, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
top = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
root = tempfile.mkdtemp(prefix="tscode-server-"); proj = root + "/proj"; os.mkdir(proj)
def put(p, d): open(p, "wb").write(d)
def get(p): return open(p, "rb").read()
put(root + "/secret", b"x"); os.symlink(root + "/secret", proj + "/link"); put(proj + "/bin", b"a\0b")
put(proj + "/dos.txt", b"one\r\ntwo\r\n"); put(proj + "/a.c", b"int a;\n"); os.chmod(proj + "/a.c", 0o755); put(proj + "/odd", b"\xff\xe9 caf\xe9\r\nx\n")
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
base = 11000 + os.getpid() * 20 % 5000
s = Srv(base)
for p in (b"../secret", b"link", root.encode() + b"/secret", b"bin", b".", b"nodir/x"): ok(f"refuses {p.decode()[-12:]}", C(s, p).first[:1] == b"x")
c = C(s, b"dos.txt"); c.op(b"R", b"\0\0\3\0!"); c.op(b"N", b"\1\0\1"); c.op(b"S"); c.until(b"m"); ok("keeps CRLF", get(proj + "/dos.txt") == b"one!\r\nt\r\nwo\r\n")
c = C(s, b"odd"); c.op(b"R", b"\1\0\0\1"); c.op(b"S"); c.until(b"m"); ok("keeps odd bytes", get(proj + "/odd") == b"\xff\xe9 caf\xe9\r\n\n")
c = C(s, b"a.c"); c.op(b"R", b"\0\0\0\0X"); c.until(b"a"); c.s.close(); time.sleep(.2)
c = C(s, b"a.c"); ok("unsaved edits survive a disconnect", c.first[5] == 1); c.op(b"G", b"\0\0\1"); ok("and come back", b"Xint a;" in c.until(b"t"))
put(proj + "/a.c", b"other change\n"); c.op(b"S"); m = c.until(b"q"); ok("asks when the file changed on disk", m[3:] == c.first[7:9] and get(proj + "/a.c") == b"other change\n")
c.op(b"A", b"\1\0"); c.until(b"m"); ok("overwrites if told to, mode kept", get(proj + "/a.c") == b"Xint a;\n" and os.stat(proj + "/a.c").st_mode & 0o777 == 0o755)
c.op(b"R", b"\0\0\0\0Y"); c.until(b"a"); out = s.stop(); ok("stopping keeps unsaved work beside the file", get(proj + "/a.c.unsaved") == b"YXint a;\n" and get(proj + "/a.c") == b"Xint a;\n" and "Traceback" not in out)
s = Srv(base + 1)
with ThreadPoolExecutor(12) as ex: r = list(ex.map(lambda i: C(s, b"a.c", b"%06d" % i).first, range(12)))
ok("wrong codes refused", all(m[:1] == b"x" for m in r)); ok("locked after ten, even for the right code", C(s, b"a.c").first[:1] == b"x")
s.stop(); s = Srv(base + 2); c = C(s, b"a.c"); c.op(b"R", b"\x99\0\0\0Z"); ok("bad line number refused", c.until(b"x")[:1] == b"x"); s.stop()
def git(*a): subprocess.check_call(["git", "-C", proj, "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-c", "commit.gpgsign=false", *a], stdout=subprocess.DEVNULL)
s = Srv(base + 3); c = C(s, b"a.c"); ok("names the language", c.until(b"i")[3:] == b"\0C"); s.stop()
git("init", "-q", "-b", "trunk"); git("add", "-A"); git("commit", "-q", "-m", "x")
s = Srv(base + 4); c = C(s, b"a.c"); c.until(b"i"); ok("shows the branch", c.until(b"i")[3:] == b"trunk\0C")
c.op(b"R", b"\0\0\0\0Q"); c.op(b"S"); ok("marks uncommitted changes after a save", c.until(b"i")[3:] == b"trunk*\0C"); s.stop()
def rows(m):
    p, out = 7, []
    while p < len(m): i, f, k, n = struct.unpack("<HBBB", m[p:p + 5]); out.append((m[p + 5:p + 5 + n].decode(), i, f, chr(k))); p += 5 + n
    return out
def pick(c, name): return struct.pack("<H", [r[1] for r in c.rows if r[0] == name][0])
def listed(c, want, n=30):
    for _ in range(n):
        c.rows = rows(c.until(b"l"))
        if want(c.rows): return True
os.makedirs(proj + "/sub/deep"); put(proj + "/sub/in.py", b"x = 1\n"); put(proj + "/sub/deep/d", b"d\n"); os.symlink(root, proj + "/up"); git("add", "-A"); git("commit", "-q", "-m", "y")
s = Srv(base + 5); c = C(s, b"a.c"); c.op(b"L", b"\0\0"); c.rows = rows(c.until(b"l")); n = [r[0] for r in c.rows]
ok("lists folders first, without .git", n[0] == "sub" and c.rows[0][2] == 8 and ".git" not in n and "a.c" in n)
ok("knows the open file by the same id", c.first[7:9] == pick(c, "a.c"))
c.op(b"E", pick(c, "sub")); ok("opens a folder", listed(c, lambda r: [x[0] for x in r[:3]] == ["sub", "deep", "in.py"] and r[0][2] == 24 and r[2][2] == 1))
c.op(b"R", b"\0\0\0\0U"); ok("marks unsaved edits", listed(c, lambda r: ("a.c", "\xfe") in [(x[0], x[3]) for x in r]))
for bad_one in ("link", "up", "bin"): c.op(b"E", pick(c, bad_one)); m = c.until(b"m"); ok(f"list refuses {bad_one}", b"outside" in m or b"folder" in m or b"binary" in m)
c.op(b"E", pick(c, "in.py")); m = c.until(b"o"); ok("opens a file from the list", m[7:9] == pick(c, "in.py") and m[9:] == b"sub/in.py" and m[1:3] == struct.pack("<H", c_seq := 7)); ok("with its language", c.until(b"i").endswith(b"\0Python"))
c.op(b"E", pick(c, "a.c")); m = c.until(b"o"); ok("unsaved edits are there on coming back", m[5] == 1); c.op(b"G", b"\0\0\1"); ok("with their text", b"U" == c.until(b"t")[7:8])
c.op(b"S"); ok("marks what git sees as changed", listed(c, lambda r: ("a.c", "M") in [(x[0], x[3]) for x in r]))
put(proj + "/new.c", b""); ok("notices new files", listed(c, lambda r: ("new.c", "?") in [(x[0], x[3]) for x in r]))
os.unlink(proj + "/new.c"); c.op(b"E", pick(c, "new.c")); ok("says when a file is gone", b"gone" in c.until(b"m"))
c.op(b"E", b"\xff\xff"); ok("bad row refused", c.until(b"x")[:1] == b"x"); s.stop()
def saved(p, d):
    end = time.time() + 5
    while time.time() < end and not (os.path.exists(p) and get(p) == d): time.sleep(.05)
    return os.path.exists(p) and get(p) == d
s = Srv(base + 8); c = C(s, b"a.c"); c.op(b"P", b"\0\1"); c.op(b"L", b"\0\0"); c.rows = rows(c.until(b"l")); c.op(b"R", b"\0\0\0\0T"); c.op(b"E", pick(c, "dos.txt")); c.until(b"o")
m = c.until(b"d"); ok("auto saves a file in another tab", m[3:] == pick(c, "a.c") and get(proj + "/a.c")[:1] == b"T"); s.stop()
f = proj + "/auto.txt"; put(f, b"a\n")
s = Srv(base + 6); c = C(s, b"auto.txt"); c.op(b"P", b"\0\1")
c.op(b"R", b"\0\0\0\0b"); c.until(b"a"); ok("not saved while typing", get(f) == b"a\n"); m = c.until(b"d"); ok("auto saves, and says which file", get(f) == b"ba\n" and m[3:] == c.first[7:9])
put(f, b"from the PC\n"); c.op(b"R", b"\0\0\0\0c"); m = c.until(b"q"); time.sleep(1.2); ok("auto save asks about a changed file, and leaves it alone", m[3:] == c.first[7:9] and get(f) == b"from the PC\n")
c.op(b"R", b"\0\0\1\0c"); ok("then only says so", b"auto.txt changed" in c.until(b"m") and get(f) == b"from the PC\n")
c.op(b"S"); ok("Ctrl-S asks again", c.until(b"q")[3:] == c.first[7:9]); c.op(b"A", b"\0\0"); m = c.until(b"o"); c.op(b"G", b"\0\0\1"); ok("loads the PC's version if told to", m[5] == 0 and c.until(b"t")[7:18] == b"from the PC")
put(f, b"again\n"); ok("asks with no edits here too", c.until(b"q")[3:] == c.first[7:9]); c.op(b"A", b"\1\0"); c.until(b"m"); ok("and can put this version back", get(f) == b"from the PC\n")
os.utime(f, (1, 1)); c.op(b"R", b"\0\0\0\0!"); c.until(b"d"); ok("a file only touched is no question", get(f) == b"!from the PC\n")
c.op(b"L", b"\0\0"); c.rows = rows(c.until(b"l")); c.op(b"E", pick(c, "dos.txt")); c.until(b"o"); put(f, b"behind\n"); c.op(b"B", c.first[7:9]); m = c.until(b"o"); ok("coming back to a tab asks, not loads", m[3:5] == b"\2\0" and c.until(b"q")[3:] == c.first[7:9])
c.op(b"E", pick(c, "dos.txt")); c.until(b"o"); c.op(b"E", c.first[7:9]); c.until(b"o"); c.op(b"G", b"\0\0\1"); ok("opening it afresh loads", c.until(b"t")[7:13] == b"behind")
c.op(b"R", b"\0\0\0\6cba"); c.until(b"d")
os.unlink(f); c.op(b"R", b"\0\0\0\0d"); m = c.until(b"m"); ok("auto save does not bring back a deleted file", b"gone" in m and not os.path.exists(f)); c.op(b"S"); c.until(b"m"); ok("Ctrl-S does", get(f) == b"dcba\n")
c.op(b"R", b"\0\0\0\0e"); c.until(b"a"); c.s.close(); ok("auto saves after a disconnect too", saved(f, b"edcba\n"))
c = C(s, b"auto.txt"); c.op(b"P", b"\0\0"); c.op(b"R", b"\0\0\0\0f"); c.until(b"a"); time.sleep(1.5); ok("auto save can be turned off", get(f) == b"edcba\n")
c.op(b"P", b"\0\1"); ok("turning it on saves what is waiting", saved(f, b"fedcba\n"))
c.op(b"R", b"\0\0\0\0g"); c.until(b"a"); s.stop(); ok("stopping saves, leaving nothing beside it", get(f) == b"gfedcba\n" and not os.path.exists(f + ".unsaved"))
s = Srv(base + 7); c = C(s, b"auto.txt"); c.op(b"P", b"\1\0"); ok("unknown setting refused", c.until(b"x")[:1] == b"x"); s.stop()
class T(C):
    """with the terminal open"""
    def show(self, rows=8): self.rows = {}; self.op(b"T", bytes([rows]))
    def type(self, t):
        for ch in t: self.op(b"K", b"\0" + bytes([ch]))
    def wait(self, want, t=8):
        end = time.time() + t
        while time.time() < end:
            try: self.f.peek(1)
            except OSError: break
            m = self.msg()
            if m[:1] == b"s":
                p, line = 4, b""
                while p < len(m): line += m[p + 2:p + 2 + m[p + 1]]; p += 2 + m[p + 1]
                self.rows[m[3]] = line.decode("cp437")
            if m[:1] == b"u":
                self.at = m[3:]
                if want(self): self.op(b"U"); return True
                self.op(b"U")
        print("     on screen:", self.rows)
def has(x): return lambda c: any(r in (x, "$ " + x) for r in c.rows.values())     # typing ahead puts output after the prompt
os.environ.update(SHELL="/bin/sh", PS1="$ ", ENV="", HOME=root)
s = Srv(base + 9); c = T(s, b"a.c"); c.s.settimeout(8); c.show(); c.wait(has("$")); c.type(b"pwd; echo $((6*7)) $(stty size)\r"); ok("terminal runs commands in the project", c.wait(has("42 8 80")) and has(os.path.realpath(proj))(c))
c.type(b"sleep 60\r"); time.sleep(.3); c.type(b"\3echo back\r"); ok("Ctrl-C works", c.wait(has("back")))
c.type(b"ech\x08ho e\x08\x82\r"); ok("backspace and accents", c.wait(has("\u00e9")))
c.type(b"yes | head -300000; echo done\r"); t = time.time(); ok("a flood of output does not bury the client", c.wait(has("done"), 20) and time.time() - t < 20)
c.op(b"R", b"\0\0\0\0V"); c.op(b"T", b"\0"); c.type(b"echo hid\"\"den\r"); time.sleep(.3); c.show(); ok("goes on while hidden", c.wait(has("hidden")))
c.s.close(); time.sleep(.2); c = T(s, b"a.c"); c.show(); ok("and after a reconnect", c.wait(has("hidden")))
c.type(b"exit\r"); ok("says when the shell ends", c.wait(lambda c: getattr(c, "at", b"\1")[:1] == b"\0")); c.show(); c.type(b"echo again\r"); ok("and starts another", c.wait(has("again")))
c.type(b"sleep %d\r" % (10**6 + os.getpid())); time.sleep(.3); s.stop(); time.sleep(.3); ok("stopping leaves nothing running", subprocess.run(["pgrep", "-f", f"^sleep {10**6 + os.getpid()}$"], stdout=subprocess.DEVNULL).returncode == 1)
s = Srv(base + 10, "--no-terminal"); c = T(s, b"a.c"); c.show(); c.type(b"touch pwned\r"); m = c.until(b"u"); ok("--no-terminal refuses", m[3] == 0 and b"does not allow" in c.until(b"m")); time.sleep(.3); s.stop(); ok("and runs nothing", not os.path.exists(proj + "/pwned"))
left = [n for n in os.listdir(proj) if "tscode-" in n]; ok("no temporary files left", not left)
sys.exit(bad > 0)
