#!/usr/bin/env python3
"""Random editing sessions against a real tscode-server. The saved file and the
client's colors must both match what they should be."""
import os, subprocess, sys, tempfile, random
from concurrent.futures import ThreadPoolExecutor
here = os.path.dirname(os.path.abspath(__file__)); top = os.path.dirname(here)
sys.path.insert(0, top)
import highlight
steps = sys.argv[1] if len(sys.argv) > 1 else "20000"
tmp = tempfile.mkdtemp(prefix="tscode-fuzz-")
exe = tmp + "/client"
subprocess.check_call(["cc", "-g", "-O1", "-Wall", "-fsanitize=address,undefined", here + "/fuzz_client.c", top + "/core.c", "-o", exe])
src = open(top + "/core.c").read().rstrip("\n").replace("\t", "    ").split("\n")

def one(seed):
    rnd = random.Random(seed); name = f"s{seed}.c"; start = f"{tmp}/start{seed}"; proj = f"{tmp}/p{seed}"; os.mkdir(proj)
    text = "\n".join((src * 4)[:rnd.choice([1, 30, 400, 1000])]) + "\n"
    for p in (start, f"{proj}/{name}"): open(p, "w").write(text)
    open(proj + "/other", "w").write("other\n" * 90)
    port = 26000 + (os.getpid() * 20 + seed) % 6000      # below 32768: Linux gives higher ones to outgoing connections
    srv = subprocess.Popen([os.path.abspath(os.environ.get("TSCODE_SERVER", top + "/tscode-server")), "-b", "127.0.0.1", "-p", str(port), "-c", "123456", proj], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    said = srv.stdout.readline() + srv.stdout.readline()
    if "Pairing code" not in said: sys.exit("The server did not start: " + said + srv.communicate()[0])
    try:
        r = subprocess.run([exe, str(seed), steps, str(port), name, start, f"{tmp}/col{seed}", f"{tmp}/want{seed}"], capture_output=True, text=True, timeout=100)
    finally:
        srv.terminate()
    log = srv.stdout.read()
    if r.returncode: return f"seed {seed}: {r.stdout} {r.stderr[-1500:]} server: {log[-1500:]}"
    got = open(f"{proj}/{name}").read()
    if open(proj + "/other").read() != "other\n" * 90: return f"seed {seed}: FAIL edits went to the wrong file"
    if got != open(f"{tmp}/want{seed}").read(): return f"seed {seed}: FAIL saved file differs"
    state, want = "", []
    for l in got.split("\n"):
        runs, state = highlight.color("c", state, l); c = "".join(str(b >> 5) * ((b & 31) + 1) for b in runs); want.append(c or "0" * len(l))
    k = 0
    for row in open(f"{tmp}/col{seed}"):
        i, c = row.rstrip("\n").split(" "); k += 1
        if c != want[int(i)]: return f"seed {seed}: FAIL colors of line {i}\n {c}\n {want[int(i)]}"
    return f"seed {seed}: ok, {r.stdout}{k} lines of color checked"
with ThreadPoolExecutor(8) as ex: res = list(ex.map(one, range(int(sys.argv[2]) if len(sys.argv) > 2 else 1, (int(sys.argv[2]) if len(sys.argv) > 2 else 1) + 8)))
print("\n".join(res)); sys.exit(any(": ok" not in r for r in res))
