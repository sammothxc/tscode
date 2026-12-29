"""Running git on the PC, and passing on what it asks for, such as a password."""
import asyncio
import os
import re
import shlex
import signal
import socket
import subprocess
import sys
import tempfile

NOTHING, COMMIT, COMMIT_ALL, PUSH, PULL, BUSY = range(6)       # what the panel's button does


def pass_on(at, question):
    """git starts the server again, with --ask, to ask something: pass the question on to
    the one that is running, and print the answer"""
    s = socket.socket(socket.AF_UNIX)
    s.connect(at)
    s.sendall(question.encode("utf-8", "replace") + b"\0")
    answer = b"".join(iter(lambda: s.recv(4096), b""))
    if answer[:1] != b"+":
        sys.exit(1)
    sys.stdout.buffer.write(answer[1:] + b"\n")


class State:
    """what git status says; staged and changes are (path, letter, ...) below the folder"""

    def __init__(self):
        self.branch, self.marks, self.name = "", {}, ""
        self.staged, self.changes = [], []
        self.ahead = self.behind = 0
        self.upstream, self.remote = False, None

    def button(self):
        """-> what comes next, and how many it is about"""
        if self.staged:
            return COMMIT, len(self.staged)
        if self.changes:
            return COMMIT_ALL, len(self.changes)
        if self.behind:
            return PULL, self.behind
        if self.ahead or self.remote:
            return PUSH, self.ahead
        return (PULL if self.upstream else NOTHING), 0


def below(path, prefix):
    """a path in the repository as seen from the folder we serve"""
    return os.path.relpath("/" + path, "/" + prefix) + "/" * path.endswith("/")


def only(path):
    """the path as git is to read it: no wildcards. (GIT_LITERAL_PATHSPECS would do that
    in the project's hooks too)"""
    return ":(literal)" + path


NEWER = "Not pushed: there are newer commits to pull first"


def trouble(err):
    """-> one line on why git failed"""
    if "[rejected]" in err and ("fetch first" in err or "non-fast-forward" in err):
        return NEWER
    if "divergent branches" in err or "Not possible to fast-forward" in err:
        return "Both sides have new commits. In the terminal: git pull --no-rebase"
    if "Please tell me who you are" in err or "empty ident name" in err:
        return "Git does not know your name: set user.name and user.email"
    if "terminal prompts disabled" in err or "could not read" in err or "Authentication failed" in err:
        return "Not logged in: wrong or no password"
    lines = [l.strip() for l in err.splitlines() if l.strip()]
    for start in ("CONFLICT", "fatal:", "error:", "! ["):
        for l in lines:
            if l.startswith(start):
                return l.removeprefix("fatal: ").removeprefix("error: ")
    return lines[-1] if lines else "Git failed"


class Repo:
    def __init__(self, folder, ask):
        self.folder, self.ask = folder, ask     # ask(question) -> the answer, or None
        self.running = None
        self.quiet = self.refused = False       # may it ask; did it get no answer
        self.why = None                         # what to tell the user then
        self.env = dict(os.environ, GIT_TERMINAL_PROMPT="0", GIT_EDITOR="true", GIT_MERGE_AUTOEDIT="no",
                        LC_ALL="C.UTF-8", LANGUAGE="C")
        self.dir = self.listener = None

    async def listen(self):
        """be there for what git asks; only this user can get at the folder"""
        self.dir = tempfile.TemporaryDirectory(prefix="tscode-git-")
        at, script = os.path.join(self.dir.name, "s"), os.path.join(self.dir.name, "ask")
        self.listener = await asyncio.start_unix_server(self.asked, at)
        # as a binary we are the executable; otherwise Python is, and has to be given the script or zip
        us = [sys.executable] if getattr(sys, "frozen", False) else [sys.executable, "-I", os.path.realpath(sys.argv[0])]
        with open(script, "w") as f:
            f.write(f"#!/bin/sh\nexec {shlex.join([*us, '--ask', at])} \"$1\"\n")
        os.chmod(script, 0o700)
        self.env.update(GIT_ASKPASS=script, SSH_ASKPASS=script, SSH_ASKPASS_REQUIRE="force")
        self.env.setdefault("DISPLAY", ":0")            # older ssh asks this way only with a display

    async def asked(self, reader, writer):
        try:
            question = (await reader.readuntil(b"\0"))[:-1].decode("utf-8", "replace")
            answer = None if self.quiet or self.refused else await self.ask(question)
            if answer is not None:
                writer.write(b"+" + answer)
            else:                               # ssh would only ask again
                self.refused = True
                self.stop()
            await writer.drain()
        except (asyncio.IncompleteReadError, asyncio.LimitOverrunError, ConnectionError):
            pass
        finally:
            writer.close()

    def start(self, args, timeout, quiet=False):
        """-> (it worked, output, errors). quiet: rather fail than ask the user anything"""
        self.quiet, self.refused, self.why = quiet, False, None
        try:
            p = subprocess.Popen(["git", *args], cwd=self.folder, env=self.env, start_new_session=True,
                                 stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        except OSError as e:
            return False, b"", str(e.strerror)
        self.running = p
        try:
            out, err = p.communicate(timeout=timeout)
            if self.refused and p.returncode:
                return False, b"", self.why or "Not logged in: cancelled"
            return p.returncode == 0, out, err.decode("utf-8", "replace")
        except subprocess.TimeoutExpired:
            self.stop()
            p.communicate()
            return False, b"", "It took too long"
        finally:
            self.running = None

    async def run(self, *args, timeout=300, quiet=False):
        return await asyncio.get_running_loop().run_in_executor(None, self.start, args, timeout, quiet)

    def stop(self):
        p = self.running
        if p and p.poll() is None:
            try:
                os.killpg(p.pid, signal.SIGTERM)
            except OSError:
                pass

    def close(self):
        self.stop()
        if self.listener:
            self.listener.close()
        if self.dir:
            self.dir.cleanup()

    def look(self, *args):
        """only looking -> what it prints as bytes, or None if it fails"""
        try:
            p = subprocess.run(["git", "--no-optional-locks", "-c", "core.fsmonitor=false", "-C", self.folder, *args],
                               env=self.env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=20)
        except (OSError, subprocess.TimeoutExpired):
            return None
        return None if p.returncode else p.stdout

    async def read(self, *args):
        # in a thread: asyncio's own subprocesses can hang when cancelled as they start
        out = await asyncio.get_running_loop().run_in_executor(None, self.look, *args)
        return None if out is None else os.fsdecode(out)

    async def branches(self):
        """-> names, the latest first; those only on a remote too"""
        out = await self.read("for-each-ref", "--sort=-committerdate", "--format=%(refname)", "refs/heads", "refs/remotes")
        refs = (out or "").split()
        names = [r[11:] for r in refs if r.startswith("refs/heads/")]
        for r in refs:
            if r.startswith("refs/remotes/") and r.count("/") > 2:
                name = r.split("/", 3)[3]
                if name != "HEAD" and name not in names:
                    names.append(name)
        return names

    def diff(self, path, staged):
        """-> lines, without git's heading"""
        out = self.look("diff", "--no-ext-diff", "--no-textconv", "--no-color", *["--cached"] * staged, "--", only(path))
        if not out:
            return None
        lines = out.rstrip(b"\n").split(b"\n")
        first = next((i for i, l in enumerate(lines) if l.startswith(b"@@")), None)
        return lines[first:] if first is not None else [l for l in lines if l.startswith((b"Binary", b"old mode", b"new mode"))]


async def status(repo, every):
    """-> State. Its branch is "main", "main*" with uncommitted changes, or "" without
    git. marks has a letter for each changed path below the folder; a path ending in /
    stands for everything in it, unless every new file is asked for."""
    out, prefix = await repo.read("status", "--porcelain=v2", "--branch", "-z", *["-uall"] * every), None
    if out is not None:
        prefix = await repo.read("rev-parse", "--show-prefix")
    if prefix is None:
        return State()
    prefix, info, marks = prefix.rstrip("\n"), {}, {}
    state = State()
    out = iter(out.split("\0"))
    for l in out:
        kind = l[:1]
        if kind == "#":
            key, _, info[key] = l[2:].partition(" ")
            continue
        origin = None
        if kind == "?":
            letter, path = "?", l[2:]
            state.changes.append((below(path, prefix), "?"))
        elif kind in ("1", "2"):
            letter = l[3] if l[3] != "." else l[2]
            path = l.split(" ", 8 if kind == "1" else 9)[-1]
            if kind == "2":
                origin = next(out, None)                # the name it had before
            if l[2] != ".":
                state.staged.append((below(path, prefix), l[2], origin and below(origin, prefix)))
            if l[3] != ".":
                state.changes.append((below(path, prefix), l[3]))
        elif kind == "u":
            letter, path = "U", l.split(" ", 10)[-1]
            state.changes.append((below(path, prefix), "U"))
        else:
            continue
        if path.startswith(prefix):
            marks[path[len(prefix):]] = letter
        elif path.endswith("/") and prefix.startswith(path):
            marks[""] = letter                          # all of folder is untracked
        else:
            marks.setdefault("../", letter)             # elsewhere, for the branch's *
    head = info.get("branch.head", "")
    if head == "(detached)":
        head = info.get("branch.oid", "")[:7]
    if len(head) > 20:
        head = head[:18] + ".."
    state.branch, state.marks = head + "*" * bool(marks), marks
    state.ahead, state.behind = (abs(int(n)) for n in info.get("branch.ab", "+0 -0").split())
    state.upstream, state.name = "branch.ab" in info, info.get("branch.head", "")
    if not state.upstream and state.name != "(detached)" and info.get("branch.oid") != "(initial)":
        remotes = (await repo.read("remote") or "").split()
        state.remote = "origin" if "origin" in remotes else remotes[0] if remotes else None
    return state
