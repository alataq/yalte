#!/usr/bin/env python3
import fcntl
import os
import pty
import select
import shutil
import signal
import stat
import struct
import subprocess
import sys
import tempfile
import termios
import time

REPO_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.join(REPO_DIR, "yalte")


def CTRL(c):
    return bytes([ord(c.upper()) & 0x1F])


ESC = "\x1b"
UP, DOWN, RIGHT, LEFT = "\x1b[A", "\x1b[B", "\x1b[C", "\x1b[D"


class Screen:
    def __init__(self, rows, cols):
        self.resize(rows, cols)
        self.autowrap = True

    def resize(self, rows, cols):
        self.rows, self.cols = rows, cols
        self.grid = [[" "] * cols for _ in range(rows)]
        self.r = 0
        self.c = 0
        self.pending = False

    def feed(self, data):
        s = data.decode("utf-8", "replace")
        i = 0
        while i < len(s):
            ch = s[i]
            if ch == "\x1b":
                if i + 1 < len(s) and s[i + 1] == "[":
                    j = i + 2
                    while j < len(s) and not ("@" <= s[j] <= "~"):
                        j += 1
                    params = s[i + 2 : j]
                    final = s[j] if j < len(s) else ""
                    self.csi(params, final)
                    i = j + 1
                    continue
                i += 2
                continue
            if ch == "\r":
                self.c = 0
                self.pending = False
            elif ch == "\n":
                self.r = min(self.rows - 1, self.r + 1)
                self.pending = False
            elif ch == "\b":
                if self.c > 0:
                    self.c -= 1
            elif ord(ch) >= 32:
                if self.pending and self.autowrap:
                    self.c = 0
                    self.r = min(self.rows - 1, self.r + 1)
                    self.pending = False
                self.grid[self.r][self.c] = ch
                if self.c == self.cols - 1:
                    if self.autowrap:
                        self.pending = True
                else:
                    self.c += 1
            i += 1

    def csi(self, params, final):
        self.pending = False
        if params.startswith("?"):
            if final == "l" and params == "?7":
                self.autowrap = False
            elif final == "h" and params == "?7":
                self.autowrap = True
            return
        nums = [int(x) if x.isdigit() else 0 for x in params.split(";")] if params else []
        if final in ("H", "f"):
            r = (nums[0] if len(nums) > 0 else 1) or 1
            c = (nums[1] if len(nums) > 1 else 1) or 1
            self.r = min(self.rows, max(1, r)) - 1
            self.c = min(self.cols, max(1, c)) - 1
        elif final == "J":
            if (nums[0] if nums else 0) == 2:
                self.grid = [[" "] * self.cols for _ in range(self.rows)]
        elif final == "K":
            n = nums[0] if nums else 0
            if n == 2:
                for x in range(self.cols):
                    self.grid[self.r][x] = " "
            elif n == 0:
                for x in range(self.c, self.cols):
                    self.grid[self.r][x] = " "

    def lines(self):
        return ["".join(row).rstrip() for row in self.grid]

    def dump(self):
        return "\n".join("|" + "".join(row) + "|" for row in self.grid)


class Term:
    def __init__(self, args=None, env=None, cwd=None, rows=24, cols=80):
        self.rows, self.cols = rows, cols
        env = dict(env or {})
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            os.environ["TERM"] = "xterm-256color"
            os.environ.pop("NO_COLOR", None)
            isolated = os.path.join(cwd or "/tmp", ".yalte_test_home")
            os.environ["HOME"] = env.get("HOME", isolated)
            os.environ["XDG_CONFIG_HOME"] = env.get("XDG_CONFIG_HOME", isolated + "/xdg")
            os.environ["YALTE_CONFIG"] = env.get("YALTE_CONFIG", "")
            os.environ["YALTE_LSP"] = env.get("YALTE_LSP", "off")
            if "YALTE_HOME" in env:
                os.environ["YALTE_HOME"] = env["YALTE_HOME"]
            else:
                os.environ.pop("YALTE_HOME", None)
            for k, v in env.items():
                os.environ[k] = v
            if cwd:
                os.chdir(cwd)
            os.execv(BIN, ["yalte"] + list(args or []))
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        self.out = b""
        self.screen = Screen(rows, cols)
        self.drain(0.25)

    def drain(self, timeout=0.15):
        end = time.time() + timeout
        data = b""
        while time.time() < end:
            r, _, _ = select.select([self.fd], [], [], 0.02)
            if r:
                try:
                    chunk = os.read(self.fd, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                data += chunk
        self.out += data
        self.screen.feed(data)
        return data

    def send(self, s, delay=0.06):
        if isinstance(s, str):
            s = s.encode()
        os.write(self.fd, s)
        time.sleep(delay)
        return self.drain(0.05)

    def set_size(self, rows, cols):
        self.rows, self.cols = rows, cols
        self.screen.resize(rows, cols)
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        os.kill(self.pid, signal.SIGWINCH)
        time.sleep(0.08)
        return self.drain(0.08)

    def alive(self):
        pid, st = os.waitpid(self.pid, os.WNOHANG)
        return (True, None) if pid == 0 else (False, st)

    def wait(self, timeout=1.5):
        end = time.time() + timeout
        while time.time() < end:
            p, st = os.waitpid(self.pid, os.WNOHANG)
            if p != 0:
                return st
            time.sleep(0.02)
        os.kill(self.pid, signal.SIGKILL)
        os.waitpid(self.pid, 0)
        raise RuntimeError("process did not exit")


failures = []


def check(name, cond, detail=""):
    print(("PASS: " if cond else "FAIL: ") + name + ("" if cond else " :: " + str(detail)))
    if not cond:
        failures.append(name)


def line(t, i):
    return t.screen.lines()[i]


def rss_kb(pid):
    try:
        with open(f"/proc/{pid}/status", "r") as fh:
            for row in fh:
                if row.startswith("VmRSS:"):
                    return int(row.split()[1])
    except OSError:
        pass
    return 0


base = tempfile.mkdtemp(prefix="yalte_suite_")
try:
    def p(name):
        return os.path.join(base, name)

    def mk(name, text):
        fp = p(name)
        with open(fp, "w") as fh:
            fh.write(text)
        return fp

    # 1. CLI flags: --help, --version, unknown option, bad +line
    r = subprocess.run([BIN, "--help"], capture_output=True, text=True)
    check("--help exits 0 and prints usage", r.returncode == 0 and "Usage:" in r.stdout)

    r = subprocess.run([BIN, "--version"], capture_output=True, text=True)
    check("--version exits 0", r.returncode == 0 and "yalte" in r.stdout)

    r = subprocess.run([BIN, "--no-such-flag"], capture_output=True, text=True)
    check("unknown flag exits nonzero", r.returncode != 0)

    r = subprocess.run([BIN, "+abc"], capture_output=True, text=True)
    check("invalid +line exits nonzero", r.returncode != 0)

    # 2. No-arg launch -> untitled-1
    t = Term([], cwd=base)
    check("no-arg launch opens untitled-1", "untitled-1" in line(t, 0) and "untitled-1" in line(t, 1), (line(t, 0), line(t, 1)))
    t.send("hello")
    t.send(ESC, delay=0.1)
    # :w on untitled should prefill untitled-1 in SAVE AS prompt (not wipe it)
    t.send(":w\r")
    check(":w on untitled prefills save prompt", "SAVE AS" in line(t, 23) and "save: untitled-1" in line(t, 23), line(t, 23))
    out_u = p("saved_untitled.txt")
    t.send(CTRL("u"))
    t.send(out_u + "\r")
    check("Save As from :w saves untitled", open(out_u).read() == "hello\n", repr(open(out_u).read()))
    t.send(":q\r")
    t.wait()

    # 3. Multi-file launch + +N line jump + canonical path deduplication
    f1 = mk("first.txt", "l1\nl2\nl3\nl4\n")
    f2 = mk("second.txt", "two\n")
    t = Term(["+3", f1, f2, "./first.txt"], cwd=base)
    check("multi-file starts on first tab", "first.txt" in line(t, 0), line(t, 0))
    check("multi-file deduplicates ./first.txt", line(t, 1).count("first.txt") == 1 and "second.txt" in line(t, 1), line(t, 1))
    check("+3 starts at line 3", "Ln 3, Col 1" in line(t, 23), line(t, 23))
    t.send(ESC, delay=0.1)
    t.send(":e ./second.txt\r")
    check(":e relative path switches to existing tab", "second.txt" in line(t, 0) and line(t, 1).count("second.txt") == 1, (line(t, 0), line(t, 1)))
    t.send(":qa\r")
    t.wait()

    # 4. -- dash filename
    dash = mk("-dashed.txt", "dash\n")
    t = Term(["--", "-dashed.txt"], cwd=base)
    check("-- opens dash-prefixed filename", "-dashed.txt" in line(t, 0), line(t, 0))
    t.send(CTRL("q"))
    t.wait()

    # 5. Deferred file creation: quit without saving does not create file
    ghost = p("ghost.txt")
    t = Term([ghost], cwd=base)
    check("opening new path shows New file message", "New file:" in line(t, 23), line(t, 23))
    t.send(CTRL("q"))
    t.wait()
    check("deferred file not created when quitting clean", not os.path.exists(ghost))

    t = Term([ghost], cwd=base)
    t.send("real")
    t.send(CTRL("s"))
    t.send(CTRL("q"))
    t.wait()
    check("deferred file created on save", os.path.exists(ghost) and open(ghost).read() == "real\n")

    # 6. Read-only fallback
    if os.geteuid() != 0:
        ro = mk("readonly.txt", "locked\n")
        os.chmod(ro, stat.S_IRUSR | stat.S_IRGRP | stat.S_IROTH)
        t = Term([ro], cwd=base)
        check("read-only shows [RO] indicator", "[RO]" in line(t, 0), line(t, 0))
        t.send(ESC, delay=0.1)
        t.send(":w\r")
        check(":w on read-only shows error", "Read-only" in line(t, 23), line(t, 23))
        ro_copy = p("ro_copy.txt")
        t.send(":w " + ro_copy + "\r")
        check(":w newpath succeeds from read-only", open(ro_copy).read() == "locked\n")
        t.send(":q\r")
        t.wait()
        os.chmod(ro, 0o644)

    # 7. Tab completion (command + path) and prompt history
    sub = p("compdir")
    os.makedirs(sub, exist_ok=True)
    mk("compdir/target_file.txt", "comp\n")
    t = Term([f1], cwd=base)
    t.send(ESC, delay=0.1)
    t.send(":cl\t")
    check("Tab completes :cl -> :close", ":close" in line(t, 23), line(t, 23))
    t.send(ESC, delay=0.1)
    t.send(":e compdir/tar\t")
    check("Tab completes path in :e", "compdir/target_file.txt" in line(t, 23), line(t, 23))
    t.send("\r")
    check(":e with Tab-completed path opens file", "target_file.txt" in line(t, 0), line(t, 0))

    # History: press : then Up recalls previous command
    t.send(":set number\r")
    t.send(":" + UP)
    check("Up arrow recalls command history", ":set number" in line(t, 23), line(t, 23))
    t.send(ESC, delay=0.1)

    # Search history
    t.send("/comp\r")
    t.send("/" + UP)
    check("Up arrow recalls search history", "/comp" in line(t, 23), line(t, 23))
    t.send(ESC, delay=0.1)
    t.send(":qa!\r")
    t.wait()

    # 8. :set runtime options, :wqa, :qa!
    wqa1 = mk("wqa1.txt", "a\n")
    wqa2 = mk("wqa2.txt", "b\n")
    t = Term([wqa1, wqa2], cwd=base)
    t.send("1")
    t.send(ESC, delay=0.1)
    t.send(":bn\r")
    t.send("i2")
    t.send(ESC, delay=0.1)
    t.send(":set nonumber\r")
    check(":set nonumber hides gutter", line(t, 2).startswith("2b"), repr(line(t, 2)))
    t.send(":set relativenumber\r")
    check(":set relativenumber enables relative", "relative" in line(t, 23), line(t, 23))
    t.send(":wqa\r")
    t.wait()
    check(":wqa saves all dirty tabs and exits", open(wqa1).read() == "1a\n" and open(wqa2).read() == "2b\n")

    t = Term([wqa1, wqa2], cwd=base)
    t.send("DIRTY")
    t.send(ESC, delay=0.1)
    t.send(":qa!\r")
    t.wait()
    check(":qa! discards and quits all", open(wqa1).read() == "1a\n")

    # 9. SIGWINCH resize
    t = Term([f1], cwd=base, rows=24, cols=80)
    t.set_size(16, 60)
    alive, _ = t.alive()
    check("SIGWINCH does not exit editor", alive)
    check("SIGWINCH redraws status on new last row", "INSERT" in line(t, 15), repr(line(t, 15)))
    t.send(CTRL("q"))
    t.wait()

    # 10. Narrow tab bar clipping (long filename)
    long_name = "very_long_filename_that_exceeds_terminal_width_easily.txt"
    mk(long_name, "hi\n")
    t = Term([p(long_name)], cwd=base, rows=24, cols=30)
    check("narrow tab bar still renders active tab", "very_long" in line(t, 1), repr(line(t, 1)))
    t.send(CTRL("q"))
    t.wait()

    # 11. Grouped typing undo, line operations, auto-indent
    undo_f = mk("undo_group.txt", "abc\ndef\n")
    t = Term([undo_f], cwd=base)
    t.send("XY")
    t.send(CTRL("z"))
    t.send(CTRL("s"))
    check("consecutive typing is one undo group", open(undo_f).read() == "abc\ndef\n", repr(open(undo_f).read()))
    t.send(CTRL("y"))
    t.send(CTRL("s"))
    check("redo restores grouped typing", open(undo_f).read() == "XYabc\ndef\n", repr(open(undo_f).read()))
    t.send(ESC, delay=0.1)
    t.send(":q\r")
    t.wait()

    ops_f = mk("line_ops.txt", "aa\nbb\ncc\n")
    t = Term([ops_f], cwd=base)
    t.send(ESC, delay=0.1)
    t.send(DOWN)
    t.send(CTRL("d"))
    t.send(CTRL("s"))
    check("Ctrl+D duplicates current line", open(ops_f).read() == "aa\nbb\nbb\ncc\n", repr(open(ops_f).read()))
    t.send(CTRL("k"))
    t.send(CTRL("s"))
    check("Ctrl+K deletes current line", open(ops_f).read() == "aa\nbb\ncc\n", repr(open(ops_f).read()))
    t.send(UP)
    t.send("\x1b[1;3B")
    t.send(CTRL("s"))
    check("Alt+Down moves current line down", open(ops_f).read() == "aa\ncc\nbb\n", repr(open(ops_f).read()))
    t.send(CTRL("z"))
    t.send(CTRL("s"))
    check("undo line move restores order", open(ops_f).read() == "aa\nbb\ncc\n", repr(open(ops_f).read()))
    t.send(":q\r")
    t.wait()

    ind_f = mk("indent.txt", "    foo\n")
    t = Term([ind_f], cwd=base)
    t.send("\x1b[F")
    t.send("\rXYZ")
    t.send(CTRL("z"))
    t.send(CTRL("s"))
    check("typing after auto-indent is one undo group", open(ind_f).read() == "    foo\n    \n", repr(open(ind_f).read()))
    t.send(CTRL("z"))
    t.send(CTRL("s"))
    check("undo newline+auto-indent as one group", open(ind_f).read() == "    foo\n", repr(open(ind_f).read()))
    t.send(ESC, delay=0.1)
    t.send(":q\r")
    t.wait()

    # 12. Ignore-case substitute and search highlighting
    rep_f = mk("replace.txt", "Foo foo FOO\n")
    t = Term([rep_f], cwd=base)
    t.send(ESC, delay=0.1)
    t.send(":set ignorecase\r")
    t.send(":%s/foo/bar/g\r")
    t.send(CTRL("s"))
    check("ignorecase substitute replaces all cases", open(rep_f).read() == "bar bar bar\n", repr(open(rep_f).read()))
    t.send(":set noignorecase\r")
    t.send(":s/BAR/x/\r")
    t.send(CTRL("s"))
    check("noignorecase substitute does not match wrong case", open(rep_f).read() == "bar bar bar\n", repr(open(rep_f).read()))
    t.send(":q\r")
    t.wait()

    hl_f = mk("highlight.txt", "Foo\nfoo bar FOO\n")
    t = Term([hl_f], cwd=base)
    t.send(ESC, delay=0.1)
    t.send(":set ignorecase\r")
    t.send("/foo\r")
    check("ignorecase search jumps to first match", "line 1" in line(t, 23), line(t, 23))
    check("all matches highlighted with distinct current match",
          b"\x1b[48;5;58m" in t.out and b"\x1b[48;5;24m" in t.out)
    t.send(":q\r")
    t.wait()

    # 13. Selection, clipboard, word delete
    sel_f = mk("selection.txt", "abcdef\nghij\n")
    t = Term([sel_f], cwd=base)
    t.send(ESC, delay=0.1)
    t.send("\x1b[1;2C" * 3)
    check("shift+right renders selection", b"\x1b[48;5;61m" in t.out)
    t.send(CTRL("x"))
    t.send(CTRL("s"))
    check("cut removes selected text", open(sel_f).read() == "def\nghij\n", repr(open(sel_f).read()))
    t.send(CTRL("v"))
    t.send(CTRL("s"))
    check("paste restores cut text", open(sel_f).read() == "abcdef\nghij\n", repr(open(sel_f).read()))
    t.send(CTRL("a"))
    t.send("\x1b[3~")
    t.send(CTRL("z"))
    t.send(CTRL("s"))
    check("select all + delete is undoable", open(sel_f).read() == "abcdef\nghij\n", repr(open(sel_f).read()))
    t.send(":q\r")
    t.wait()

    mouse_f = mk("mouse_select.txt", "abcdef\n")
    t = Term([mouse_f], cwd=base)
    t.send("\x1b[<0;3;3M")
    t.send("\x1b[<32;6;3M")
    t.send(CTRL("x"))
    t.send(CTRL("s"))
    check("mouse drag selects text", open(mouse_f).read() == "def\n", repr(open(mouse_f).read()))
    t.send(ESC, delay=0.1)
    t.send(":q\r")
    t.wait()

    word_f = mk("word_delete.txt", "one two three\n")
    t = Term([word_f], cwd=base)
    t.send("\x1b[F")
    t.send("\x1b[127;5u")
    t.send(CTRL("s"))
    check("Ctrl+Backspace deletes previous word", open(word_f).read() == "one two \n", repr(open(word_f).read()))
    t.send("\x1b[H")
    t.send("\x1b[3;5~")
    t.send(CTRL("s"))
    check("Ctrl+Delete deletes next word", open(word_f).read() == "two \n", repr(open(word_f).read()))
    t.send(ESC, delay=0.1)
    t.send(":q\r")
    t.wait()

    # 14. Reload with :e! and force write with :w!
    rel_f = mk("reload.txt", "orig\n")
    t = Term([rel_f], cwd=base)
    t.send("ZZ")
    t.send(ESC, delay=0.1)
    with open(rel_f, "w") as fh:
        fh.write("external\n")
    t.send(":e!\r")
    check(":e! reloads file and discards unsaved edits", "external" in line(t, 2) and "*" not in line(t, 0), (line(t, 0), line(t, 2)))
    t.send(":q\r")
    t.wait()

    force_f = mk("force.txt", "base\n")
    t = Term([force_f], cwd=base)
    t.send("NEW")
    t.send(ESC, delay=0.1)
    t.send(":w!\r")
    check(":w! force-saves current file", open(force_f).read() == "NEWbase\n", repr(open(force_f).read()))
    t.send(":q\r")
    t.wait()

    # 15. Bracketed paste, indentation, bracket matching, search toggles
    paste_f = mk("bracket_paste.txt", "")
    t = Term([paste_f], cwd=base)
    t.send("\x1b[200~one\r\ntwo\n\tthree\x1b[201~")
    t.send(CTRL("s"))
    check("bracketed paste preserves text and normalizes CRLF",
          open(paste_f).read() == "one\ntwo\n\tthree\n", repr(open(paste_f).read()))
    t.send(CTRL("z"))
    t.send(CTRL("s"))
    check("bracketed paste is one undo group", open(paste_f).read() == "\n", repr(open(paste_f).read()))
    t.send(ESC, delay=0.1)
    t.send(":q\r")
    t.wait()

    ind_f = mk("indent_select.txt", "a\nb\nc\n")
    t = Term([ind_f], cwd=base)
    t.send(ESC, delay=0.1)
    t.send(":set tabwidth=4\r")
    t.send(CTRL("a"))
    t.send("\t")
    t.send(CTRL("s"))
    check("Tab indents all selected lines with tabwidth",
          open(ind_f).read() == "    a\n    b\n    c\n", repr(open(ind_f).read()))
    t.send("\x1b[Z")
    t.send(CTRL("s"))
    check("Shift+Tab dedents all selected lines",
          open(ind_f).read() == "a\nb\nc\n", repr(open(ind_f).read()))
    t.send(":q\r")
    t.wait()

    ded_f = mk("dedent_insert.txt", "    foo\n")
    t = Term([ded_f], cwd=base)
    t.send("\x1b[Z")
    t.send(CTRL("s"))
    check("Shift+Tab dedents current line in INSERT",
          open(ded_f).read() == "foo\n", repr(open(ded_f).read()))
    t.send(ESC, delay=0.1)
    t.send(":q\r")
    t.wait()

    br_f = mk("brackets.txt", "(a[b]c)\n")
    t = Term([br_f], cwd=base)
    check("matching bracket pair is highlighted", b"\x1b[48;5;240m" in t.out)
    t.send(CTRL("q"))
    t.wait()

    unbr_f = mk("unmatched_bracket.txt", "(abc\n")
    t = Term([unbr_f], cwd=base)
    check("unmatched bracket has no match highlight", b"\x1b[48;5;240m" not in t.out)
    t.send(CTRL("q"))
    t.wait()

    hl_f = mk("hl_toggle.txt", "Foo foo\n")
    t = Term([hl_f], cwd=base)
    t.send(ESC, delay=0.1)
    t.send(":set ignorecase\r")
    t.send("/foo\r")
    check("hlsearch shows current and other matches",
          b"\x1b[48;5;58m" in t.out and b"\x1b[48;5;24m" in t.out)
    d = t.send(":set nohlsearch\r")
    last = d.rsplit(b"\x1b[?25l", 1)[-1]
    check("nohlsearch hides match highlights",
          b"\x1b[48;5;58m" not in last and b"\x1b[48;5;24m" not in last)
    d = t.send("/foo\r")
    last = d.rsplit(b"\x1b[?25l", 1)[-1]
    check("nohlsearch suppresses new search highlights",
          b"\x1b[48;5;58m" not in last and b"\x1b[48;5;24m" not in last)
    d = t.send(":set hlsearch\r")
    last = d.rsplit(b"\x1b[?25l", 1)[-1]
    check("hlsearch re-enables match highlights", b"\x1b[48;5;24m" in last)
    t.send("/foo")
    d = t.send(ESC, delay=0.1)
    last = d.rsplit(b"\x1b[?25l", 1)[-1]
    check("Esc in search prompt clears match highlights",
          b"\x1b[48;5;58m" not in last and b"\x1b[48;5;24m" not in last)
    t.send(":q\r")
    t.wait()

    hl_esc_f = mk("hl_esc.txt", "foo bar foo\n")
    t = Term([hl_esc_f], cwd=base)
    t.send(ESC, delay=0.1)
    t.send("/foo\r")
    check("search shows match highlights before Esc",
          b"\x1b[48;5;58m" in t.out and b"\x1b[48;5;24m" in t.out)
    d = t.send(ESC, delay=0.1)
    last = d.rsplit(b"\x1b[?25l", 1)[-1]
    check("Esc in normal mode clears match highlights",
          b"\x1b[48;5;58m" not in last and b"\x1b[48;5;24m" not in last)
    t.send(ESC, delay=0.1)
    t.send(":q\r")
    t.wait()

    wrap_f = mk("wrap_scan.txt", "foo\nbar\nfoo\n")
    t = Term([wrap_f], cwd=base)
    t.send(ESC, delay=0.1)
    t.send(":set nowrapscan\r")
    t.send("/foo\r")
    check("nowrapscan finds first match", "line 1" in line(t, 23), line(t, 23))
    t.send("\x1b[13~")
    check("nowrapscan F3 finds later match", "line 3" in line(t, 23), line(t, 23))
    t.send("\x1b[13~")
    check("nowrapscan stops at end of file", "Pattern not found" in line(t, 23), line(t, 23))
    t.send(":set wrapscan\r")
    t.send("\x1b[13~")
    check("wrapscan F3 wraps to first match", "line 1" in line(t, 23), line(t, 23))
    t.send(":q\r")
    t.wait()

    # 16. Built-in syntax highlighting via the generic highlight layer
    syn_c = mk("syntax.c",
               "// note\n#include <stdio.h>\nint main(void) {\n"
               "    const char *s = \"hi\";\n    return 42;\n}\n")
    t = Term([syn_c], cwd=base)
    check("syntax highlights comments", b"\x1b[38;5;241m" in t.out)
    check("syntax highlights keywords", b"\x1b[38;5;81m" in t.out)
    check("syntax highlights types", b"\x1b[38;5;73m" in t.out)
    check("syntax highlights functions", b"\x1b[38;5;75m" in t.out)
    check("syntax highlights strings", b"\x1b[38;5;114m" in t.out)
    check("syntax highlights numbers", b"\x1b[38;5;221m" in t.out)
    t.send(CTRL("q"))
    t.wait()

    syn_py = mk("syntax.py",
                "# note\ndef greet(name):\n"
                "    \"\"\"multi\n    line\"\"\"\n"
                "    return \"hi\"\n")
    t = Term([syn_py], cwd=base)
    check("syntax highlights Python comments/keywords/strings",
          b"\x1b[38;5;241m" in t.out and
          b"\x1b[38;5;81m" in t.out and
          b"\x1b[38;5;114m" in t.out)
    t.send(CTRL("q"))
    t.wait()

    # 17. More built-in languages and shebang detection
    syn_js = mk("syntax.js",
                "// note\nconst answer = 42;\nfunction greet(x) {\n"
                "    return \"hi\" + x;\n}\n")
    t = Term([syn_js], cwd=base)
    check("JavaScript syntax highlighting",
          b"\x1b[38;5;241m" in t.out and
          b"\x1b[38;5;81m" in t.out and
          b"\x1b[38;5;114m" in t.out and
          b"\x1b[38;5;221m" in t.out and
          b"\x1b[38;5;75m" in t.out)
    t.send(CTRL("q"))
    t.wait()

    syn_rs = mk("syntax.rs",
                "// note\nfn main() {\n    let count: i32 = 42;\n"
                "    let msg = \"hi\";\n}\n")
    t = Term([syn_rs], cwd=base)
    check("Rust syntax highlighting",
          b"\x1b[38;5;241m" in t.out and
          b"\x1b[38;5;81m" in t.out and
          b"\x1b[38;5;73m" in t.out and
          b"\x1b[38;5;114m" in t.out and
          b"\x1b[38;5;221m" in t.out)
    t.send(CTRL("q"))
    t.wait()

    syn_sql = mk("syntax.sql",
                 "SELECT COUNT(*) FROM users; -- note\n"
                 "WHERE name = 'bob' AND active = true;\n")
    t = Term([syn_sql], cwd=base)
    check("SQL syntax highlighting is case-insensitive",
          b"\x1b[38;5;81m" in t.out and
          b"\x1b[38;5;75m" in t.out and
          b"\x1b[38;5;114m" in t.out and
          b"\x1b[38;5;241m" in t.out)
    t.send(CTRL("q"))
    t.wait()

    syn_html = mk("syntax.html",
                  "<!-- note -->\n<div class=\"box\">Hi</div>\n")
    t = Term([syn_html], cwd=base)
    check("HTML syntax highlighting",
          b"\x1b[38;5;241m" in t.out and
          b"\x1b[38;5;81m" in t.out and
          b"\x1b[38;5;73m" in t.out and
          b"\x1b[38;5;114m" in t.out)
    t.send(CTRL("q"))
    t.wait()

    syn_css = mk("syntax.css",
                 "/* note */\n.box { color: #ff00aa; margin: 10px; }\n")
    t = Term([syn_css], cwd=base)
    check("CSS syntax highlighting",
          b"\x1b[38;5;241m" in t.out and
          b"\x1b[38;5;73m" in t.out and
          b"\x1b[38;5;221m" in t.out)
    t.send(CTRL("q"))
    t.wait()

    syn_yaml = mk("syntax.yaml",
                  "# note\nname: \"app\"\nenabled: true\nport: 8080\n")
    t = Term([syn_yaml], cwd=base)
    check("YAML syntax highlighting",
          b"\x1b[38;5;241m" in t.out and
          b"\x1b[38;5;73m" in t.out and
          b"\x1b[38;5;114m" in t.out and
          b"\x1b[38;5;81m" in t.out and
          b"\x1b[38;5;221m" in t.out)
    t.send(CTRL("q"))
    t.wait()

    syn_md = mk("syntax.md",
                "# Title\n\n> quoted\n\nSome `code` here\n")
    t = Term([syn_md], cwd=base)
    check("Markdown syntax highlighting",
          b"\x1b[38;5;81m" in t.out and
          b"\x1b[38;5;241m" in t.out and
          b"\x1b[38;5;114m" in t.out)
    t.send(CTRL("q"))
    t.wait()

    inc_f = mk("include_header.c", "#include <string.h>\n")
    t = Term([inc_f], cwd=base)
    check("system include header is a string, not code",
          b"\x1b[38;5;81m" in t.out and
          b"\x1b[38;5;114m" in t.out and
          b"\x1b[38;5;73m" not in t.out)
    t.send(CTRL("q"))
    t.wait()

    syn_shebang = mk("runme",
                     "#!/usr/bin/env python3\n# note\n"
                     "def greet(name):\n    return \"hi\"\n")
    t = Term([syn_shebang], cwd=base)
    check("shebang selects Python highlighting",
          b"\x1b[38;5;241m" in t.out and
          b"\x1b[38;5;81m" in t.out and
          b"\x1b[38;5;114m" in t.out)
    t.send(CTRL("q"))
    t.wait()

    # 18. Navigation, selection, tab switching and rainbow brackets
    goal_f = mk("nav_goal.txt", "abcdef\nx\nabcdef\nabcdef\n")
    t = Term([goal_f], cwd=base)
    for _ in range(3):
        t.send(RIGHT)
    check("cursor starts at column 4", "Ln 1, Col 4" in line(t, 23), line(t, 23))
    t.send(DOWN)
    check("vertical move clamps short line", "Ln 2, Col 2" in line(t, 23), line(t, 23))
    t.send(DOWN)
    check("goal column restored after short line",
          "Ln 3, Col 4" in line(t, 23), line(t, 23))
    t.send(RIGHT)
    t.send(DOWN)
    check("horizontal move resets goal column",
          "Ln 4, Col 5" in line(t, 23), line(t, 23))
    t.send(CTRL("q"))
    t.wait()

    tab_goal_f = mk("nav_tab_goal.txt", "abcdefgh\na\tb\nabcdefgh\n")
    t = Term([tab_goal_f], cwd=base)
    for _ in range(7):
        t.send(RIGHT)
    t.send(DOWN)
    check("goal column respects tab stops",
          "Ln 2, Col 2" in line(t, 23), line(t, 23))
    t.send(DOWN)
    check("goal column survives a tab line",
          "Ln 3, Col 8" in line(t, 23), line(t, 23))
    t.send(CTRL("q"))
    t.wait()

    sel_f = mk("nav_sel.txt", "one\ntwo\n")
    t = Term([sel_f], cwd=base)
    t.send("\x1b[1;2C")
    t.send("\x1b[1;2C")
    t.send(LEFT)
    t.send("X")
    t.send(CTRL("s"))
    check("plain Left collapses selection to start",
          open(sel_f).read() == "Xone\ntwo\n", repr(open(sel_f).read()))
    t.send(CTRL("q"))
    t.wait()

    sel2_f = mk("nav_sel2.txt", "abc\ndef\nghi\n")
    t = Term([sel2_f], cwd=base)
    t.send(DOWN)
    t.send("\x1b[1;2A")
    t.send(DOWN)
    check("plain Down collapses selection to bottom edge then moves",
          "Ln 3, Col 1" in line(t, 23), line(t, 23))
    t.send(CTRL("q"))
    t.wait()

    word_sel_f = mk("nav_word_sel.txt", "one two three\n")
    t = Term([word_sel_f], cwd=base)
    t.send("\x1b[1;6C")
    t.send(CTRL("x"))
    t.send(CTRL("s"))
    check("Ctrl+Shift+Right selects next word",
          open(word_sel_f).read() == "two three\n",
          repr(open(word_sel_f).read()))
    t.send(CTRL("q"))
    t.wait()

    para_f = mk("nav_para.txt", "a1\na2\n\nb1\nb2\n\nc1\n")
    t = Term([para_f], cwd=base)
    t.send("\x1b[1;5B")
    check("Ctrl+Down jumps to next paragraph",
          "Ln 4, Col 1" in line(t, 23), line(t, 23))
    t.send("\x1b[1;5B")
    check("Ctrl+Down jumps across blank lines",
          "Ln 7, Col 1" in line(t, 23), line(t, 23))
    t.send("\x1b[1;5A")
    check("Ctrl+Up jumps to previous paragraph",
          "Ln 4, Col 1" in line(t, 23), line(t, 23))
    t.send(CTRL("q"))
    t.wait()

    home_f = mk("nav_home.txt", "    abc\n")
    t = Term([home_f], cwd=base)
    t.send("\x1b[H")
    check("smart Home goes to first non-blank",
          "Ln 1, Col 5" in line(t, 23), line(t, 23))
    t.send("\x1b[H")
    check("smart Home toggles back to column 1",
          "Ln 1, Col 1" in line(t, 23), line(t, 23))
    t.send("\x1b[H")
    check("smart Home returns to first non-blank",
          "Ln 1, Col 5" in line(t, 23), line(t, 23))
    t.send(CTRL("q"))
    t.wait()

    tab_alt1 = mk("tab_alt1.txt", "one\n")
    tab_alt2 = mk("tab_alt2.txt", "two\n")
    t = Term([tab_alt1, tab_alt2], cwd=base)
    t.send("\x1b[1;3C")
    check("Alt+Right switches to next tab",
          "tab_alt2.txt" in line(t, 0), line(t, 0))
    t.send("\x1b[1;3C")
    check("Alt+Right wraps to first tab",
          "tab_alt1.txt" in line(t, 0), line(t, 0))
    t.send("\x1b[1;3D")
    check("Alt+Left wraps to last tab",
          "tab_alt2.txt" in line(t, 0), line(t, 0))
    t.send(CTRL("q"))
    t.wait()

    rb_f = mk("rainbow.c", "int main() {\n    int x = ([{1}]);\n    return x;\n}\n")
    t = Term([rb_f], cwd=base)
    check("rainbow brackets color nested depths",
          b"\x1b[38;5;215m" in t.out and
          b"\x1b[38;5;141m" in t.out and
          b"\x1b[38;5;80m" in t.out)
    t.send(ESC, delay=0.1)
    t.send(":set colors=16\r")
    for _ in range(8):
        t.send(RIGHT)
    check("16-color bracket match remains visible",
          b"\x1b[44m" in t.out and b"\x1b[97m" in t.out)
    t.send(CTRL("q"))
    t.wait()

    # Panes: explorer sidebar (left/right) and bottom panel
    pane_dir = p("pane_project")
    os.makedirs(os.path.join(pane_dir, "adir"), exist_ok=True)
    pane_file = os.path.join(pane_dir, "tree.txt")
    with open(pane_file, "w") as fh:
        fh.write("tree root\n")
    pane_child = os.path.join(pane_dir, "adir", "inside.txt")
    with open(pane_child, "w") as fh:
        fh.write("inside child\n")

    t = Term([pane_file], cwd=pane_dir)
    t.send(ESC, delay=0.1)
    t.send(CTRL("b"), delay=0.15)
    check("Ctrl+B opens explorer on the left",
          line(t, 2).startswith(" Files | Git | Outline") and
          "tree root" in line(t, 2), line(t, 2))
    check("explorer shows root and lists directories before files",
          "pane_project/" in line(t, 3) and
          "> adir" in "\n".join(t.screen.lines()) and
          "tree.txt" in "\n".join(t.screen.lines()),
          t.screen.dump())
    t.send("\r", delay=0.1)
    check("explorer expands folder with Enter",
          "v adir" in "\n".join(t.screen.lines()) and
          "inside.txt" in "\n".join(t.screen.lines()), t.screen.dump())
    t.send(DOWN, delay=0.08)
    t.send("\r", delay=0.15)
    check("explorer opens selected file",
          "inside.txt" in line(t, 0) and "inside child" in "\n".join(t.screen.lines()),
          (line(t, 0), t.screen.dump()))
    t.send(":set explorer_position=right\r", delay=0.15)
    check("explorer can move to the right side",
          "Outline" in line(t, 2) and line(t, 2).startswith("1 inside") and
          "| Files" in line(t, 2), line(t, 2))
    t.send(CTRL("j"), delay=0.15)
    dump = "\n".join(t.screen.lines())
    check("Ctrl+J opens bottom panel with Problems and Terminal tabs",
          "Problems" in dump and "Terminal" in dump and
          "No problems detected." in dump, dump)
    t.send("\t", delay=0.1)
    dump = "\n".join(t.screen.lines())
    check("bottom panel switches tabs",
          "Panel: Terminal 1/1" in line(t, 23) or "sh-" in dump,
          t.screen.dump())
    t.send(ESC, delay=0.1)
    t.send(CTRL("j"), delay=0.1)
    check("Ctrl+J hides bottom panel",
          "No problems detected." not in "\n".join(t.screen.lines()) and
          "Panel: Terminal" not in "\n".join(t.screen.lines()) and
          "sh-" not in "\n".join(t.screen.lines()),
          t.screen.dump())
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # Explorer view tabs, keyboard/mouse switching, and pane resizing
    t = Term([pane_file], cwd=pane_dir)
    t.send(ESC, delay=0.1)
    t.send(CTRL("b"), delay=0.15)
    t.send("\t", delay=0.1)
    check("explorer Tab switches to Git view placeholder",
          "Not a git repository." in "\n".join(t.screen.lines()),
          t.screen.dump())
    t.send("3", delay=0.1)
    check("explorer number key switches to Outline view",
          "Outline unavailable" in "\n".join(t.screen.lines()),
          t.screen.dump())
    t.send("1", delay=0.1)
    check("explorer number key returns to Files view",
          "> adir" in "\n".join(t.screen.lines()), t.screen.dump())
    # Click the Git tab in the sidebar header (left sidebar, row 3, col 10)
    t.send("\x1b[<0;10;3M")
    t.send("\x1b[<0;10;3m")
    check("mouse click switches explorer view tab",
          "Not a git repository." in "\n".join(t.screen.lines()),
          t.screen.dump())
    t.send("1", delay=0.1)

    before_border = line(t, 3).index("|")
    t.send("+", delay=0.1)
    check("explorer '+' widens pane and updates status",
          line(t, 3).index("|") == before_border + 2 and
          "Explorer width: 26" in line(t, 23), (line(t, 3), line(t, 23)))
    t.send("-", delay=0.1)
    check("explorer '-' narrows pane",
          line(t, 3).index("|") == before_border and
          "Explorer width: 24" in line(t, 23), (line(t, 3), line(t, 23)))
    # Drag the explorer border from col 25 to col 29 (width 24 -> 28)
    t.send("\x1b[<0;25;4M")
    t.send("\x1b[<32;29;4M")
    t.send("\x1b[<0;29;4m")
    check("mouse drag resizes explorer pane",
          line(t, 3).index("|") == 28, (line(t, 3), t.screen.dump()))
    t.send(":set explorer_width = 24\r", delay=0.1)
    check("spaced :set commands work",
          "Explorer width: 24" in line(t, 23), line(t, 23))

    t.send(CTRL("j"), delay=0.15)
    t.send("+", delay=0.1)
    check("bottom panel '+' grows panel",
          "Bottom panel height: 9" in line(t, 23), line(t, 23))
    border_row = next(i for i, l in enumerate(t.screen.lines())
                      if l.startswith("----")) + 1
    t.send(f"\x1b[<0;10;{border_row}M")
    t.send("\x1b[<32;10;12M")
    t.send(f"\x1b[<0;10;12m")
    check("mouse drag resizes bottom panel",
          next(i for i, l in enumerate(t.screen.lines())
               if l.startswith("----")) == 11, t.screen.dump())
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # Shortcut upgrades and menu overlay behavior
    menu_f = mk("menu_bg.txt", "LEFTMARK" + "x" * 60 + "RIGHTMARK\n" +
                "".join(f"line{i}\n" for i in range(2, 21)))
    t = Term([menu_f], cwd=base)
    t.send(ESC, delay=0.1)
    t.send("\x1bf", delay=0.12)
    dump = "\n".join(t.screen.lines())
    check("opening menu leaves editor visible below dropdown",
          "New Tab" in dump and "line15" in dump, t.screen.dump())
    check("opening menu leaves editor visible on both sides",
          line(t, 2).startswith(" 1 LE") and "RIGHTMARK" in line(t, 2),
          repr(line(t, 2)))
    t.send(ESC, delay=0.1)
    t.send(":q!\r", delay=0.1)
    t.wait()

    # Closing a large tab releases memory back to the OS
    mem_small = mk("mem_small.txt", "small\n")
    mem_big = mk("mem_big.txt", "a\n" * 80000)
    t = Term([mem_small], cwd=base)
    t.send(ESC, delay=0.1)
    before_rss = rss_kb(t.pid)
    t.send(":e " + mem_big + "\r", delay=0.35)
    peak_rss = rss_kb(t.pid)
    t.send(":q\r", delay=0.2)
    after_rss = rss_kb(t.pid)
    if os.environ.get("ASAN_OPTIONS"):
        check("closing large tab releases memory (skipped under ASan)", True)
    else:
        check("closing large tab releases memory",
              peak_rss > before_rss + 500 and after_rss <= before_rss + 768,
              (before_rss, peak_rss, after_rss))
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # Project .yalte config layering, :config commands, and history persistence
    store_proj = p("store_proj")
    store_sub = os.path.join(store_proj, "sub")
    os.makedirs(os.path.join(store_proj, ".yalte"), exist_ok=True)
    os.makedirs(store_sub, exist_ok=True)
    with open(os.path.join(store_proj, ".yalte", "config.ini"), "w") as fh:
        fh.write("explorer = on\nexplorer_view = git\ntheme = midnight\n"
                 "tab_width = 4\n")
    store_file = os.path.join(store_sub, "stored.txt")
    with open(store_file, "w") as fh:
        fh.write("stored\n")
    fake_home = p("fake_home")
    fake_xdg = p("fake_xdg")
    store_home = p("store_home")
    os.makedirs(fake_home, exist_ok=True)
    os.makedirs(fake_xdg, exist_ok=True)
    os.makedirs(store_home, exist_ok=True)
    env = {
        "HOME": fake_home,
        "XDG_CONFIG_HOME": fake_xdg,
        "YALTE_HOME": store_home,
        "YALTE_CONFIG": "",
    }
    t = Term([store_file], cwd=store_sub, env=env)
    t.send(ESC, delay=0.1)
    dump = "\n".join(t.screen.lines())
    check("project .yalte config.ini is discovered upward",
          "Not a git repository." in dump and "Files | Git | Outline" in dump, dump)
    check("project .yalte theme overrides defaults", b"48;5;17m" in t.out)
    t.send(":config paths\r", delay=0.1)
    check(":config paths reports project and user storage",
          "Project:" in line(t, 23) and "User:" in line(t, 23), line(t, 23))
    t.send(":set tabwidth=8\r", delay=0.1)
    t.send(":q\r", delay=0.15)
    t.wait()
    hist_file = os.path.join(store_home, "history", "command.history")
    check("command history persists under user .yalte/history",
          os.path.exists(hist_file) and
          "set tabwidth=8" in open(hist_file).read(),
          open(hist_file).read() if os.path.exists(hist_file) else "missing")

    t = Term([store_file], cwd=store_sub, env=env)
    t.send(ESC, delay=0.1)
    t.send(":")
    t.send(UP)
    t.send(UP)
    check("persisted command history is recalled with Up",
          "set tabwidth=8" in line(t, 23), line(t, 23))
    t.send(ESC, delay=0.1)
    t.send(":q\r", delay=0.1)
    t.wait()

    sc_a = mk("short_a.txt", "alpha\n")
    sc_b = mk("short_b.txt", "beta\n")
    t = Term([sc_a, sc_b], cwd=base)
    t.send(ESC, delay=0.1)
    check("tab strip displays shortcut index",
          line(t, 1).startswith(" 1 short_a.txt") and "2 short_b.txt" in line(t, 1),
          line(t, 1))
    t.send("\x1b[6;5~")
    check("Ctrl+PgDn switches to next tab", "short_b.txt" in line(t, 0), line(t, 0))
    t.send("\x1b[5;5~")
    check("Ctrl+PgUp switches to previous tab", "short_a.txt" in line(t, 0), line(t, 0))
    t.send(CTRL("t"))
    check("Ctrl+T creates a new tab", "untitled-1" in line(t, 1), line(t, 1))
    t.send(":qa!\r", delay=0.1)
    t.wait()

    redo_f = mk("redo_shortcut.txt", "")
    t = Term([redo_f], cwd=base)
    t.send("a")
    t.send(CTRL("z"))
    t.send(CTRL("r"))
    t.send(CTRL("s"))
    check("Ctrl+R redoes an undone edit", open(redo_f).read() == "a\n", repr(open(redo_f).read()))
    t.send(CTRL("q"))
    t.wait()

    t = Term([pane_file], cwd=pane_dir)
    t.send(ESC, delay=0.1)
    t.send("\x1b[14~")
    check("F4 cycles and opens explorer view",
          "Not a git repository." in "\n".join(t.screen.lines()), t.screen.dump())
    t.send("\x1b[19~")
    check("F8 grows focused explorer pane",
          "Explorer width: 26" in line(t, 23), line(t, 23))
    t.send("\x1b[18~")
    check("F7 shrinks focused explorer pane",
          "Explorer width: 24" in line(t, 23), line(t, 23))
    t.send(CTRL("j"), delay=0.1)
    t.send("\x1b[19~")
    check("F8 grows focused bottom panel",
          "Bottom panel height: 9" in line(t, 23), line(t, 23))
    t.send("\x1b[17~")
    check("F6 cycles focus back to editor", "NORMAL" in line(t, 23), line(t, 23))
    t.send("\x1b[17~")
    check("F6 cycles focus to explorer", "EXPLORER" in line(t, 23), line(t, 23))
    t.send("\x1b[17~")
    check("F6 cycles focus to bottom panel", "PANEL" in line(t, 23), line(t, 23))
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # Config menu and visual UI config editor
    cfg_proj = p("cfg_menu_proj")
    os.makedirs(cfg_proj, exist_ok=True)
    cfg_file = os.path.join(cfg_proj, "menu_cfg.txt")
    with open(cfg_file, "w") as fh:
        fh.write("cfg\n")
    cfg_home = p("cfg_menu_home")
    cfg_fake_home = p("cfg_menu_fake_home")
    cfg_xdg = p("cfg_menu_xdg")
    os.makedirs(cfg_home, exist_ok=True)
    os.makedirs(cfg_fake_home, exist_ok=True)
    os.makedirs(cfg_xdg, exist_ok=True)
    cfg_env = {
        "HOME": cfg_fake_home,
        "XDG_CONFIG_HOME": cfg_xdg,
        "YALTE_HOME": cfg_home,
        "YALTE_CONFIG": "",
    }
    t = Term([cfg_file], cwd=cfg_proj, env=cfg_env)
    t.send(ESC, delay=0.1)
    t.send("\x1bc", delay=0.12)
    dump = "\n".join(t.screen.lines())
    check("Alt+C opens Config menu",
          "UI Config Editor" in dump and "Reload Config" in dump and
          "Open Project Config" in dump and "Open User Config" in dump, dump)
    t.send("\r", delay=0.18)
    dump = "\n".join(t.screen.lines())
    check("Config menu opens visual UI config editor",
          "UI Config Editor" in dump and "Theme" in dump and
          "default" in dump and "CONFIG" in line(t, 23), dump)
    t.send(RIGHT, delay=0.1)
    check("UI config editor changes setting live",
          "midnight" in "\n".join(t.screen.lines()), t.screen.dump())
    t.send("s", delay=0.15)
    saved_cfg = os.path.join(cfg_home, "config.ini")
    check("UI config editor saves user config.ini",
          os.path.exists(saved_cfg) and "Config saved:" in line(t, 23) and
          "theme = midnight" in open(saved_cfg).read(),
          (line(t, 23), open(saved_cfg).read() if os.path.exists(saved_cfg) else "missing"))
    t.send(ESC, delay=0.1)
    t.send("\x1bc", delay=0.1)
    t.send(DOWN, delay=0.06)
    t.send("\r", delay=0.1)
    check("Config menu reload reports success",
          "Config reloaded" in line(t, 23), line(t, 23))
    t.send(":config edit project\r", delay=0.15)
    check(":config edit project opens project config.ini",
          "config.ini" in line(t, 0), line(t, 0))
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # LSP integration with a mock language server
    lsp_proj = p("lsp_proj")
    os.makedirs(os.path.join(lsp_proj, ".yalte"), exist_ok=True)
    mock_lsp = os.path.join(REPO_DIR, "tests", "mock_lsp.py")
    with open(os.path.join(lsp_proj, ".yalte", "config.ini"), "w") as fh:
        fh.write(f"lsp.python = python3 {mock_lsp}\n")
    lsp_file = os.path.join(lsp_proj, "test.py")
    with open(lsp_file, "w") as fh:
        fh.write("def bad():\n  return 0\n")
    lsp_env = {"YALTE_LSP": "on", "YALTE_CONFIG": ""}
    t = Term([lsp_file], cwd=lsp_proj, env=lsp_env)
    for _ in range(30):
        if "LSP ready: python" in line(t, 23):
            break
        time.sleep(0.05)
        t.drain(0.05)
    check("LSP starts server and initializes",
          "LSP ready: python" in line(t, 23), line(t, 23))
    t.send(CTRL("j"), delay=0.15)
    for _ in range(15):
        if "mock error" in "\n".join(t.screen.lines()):
            break
        time.sleep(0.05)
        t.drain(0.05)
    dump = "\n".join(t.screen.lines())
    check("LSP diagnostics appear in Problems panel",
          "mock error" in dump and "E test.py" in dump, t.screen.dump())
    t.send(CTRL("j"), delay=0.1)

    t.send("\x00", delay=0.25)
    for _ in range(15):
        if "Completion" in "\n".join(t.screen.lines()):
            break
        time.sleep(0.05)
        t.drain(0.05)
    dump = "\n".join(t.screen.lines())
    check("LSP completion popup lists items",
          "Completion" in dump and "print" in dump and "printf" in dump, dump)
    t.send(DOWN, delay=0.06)
    t.send("\r", delay=0.15)
    t.send(CTRL("s"), delay=0.15)
    check("LSP completion inserts selected item",
          open(lsp_file).read().startswith("printfdef bad():"),
          repr(open(lsp_file).read()))
    t.send(ESC, delay=0.1)

    t.send("\x1bOQ", delay=0.25)
    for _ in range(15):
        if "Mock hover info" in "\n".join(t.screen.lines()):
            break
        time.sleep(0.05)
        t.drain(0.05)
    check("LSP hover popup shows server text",
          "Mock hover info" in "\n".join(t.screen.lines()), t.screen.dump())
    t.send(ESC, delay=0.1)

    t.send(DOWN, delay=0.06)
    t.send("\x1b[24~", delay=0.25)
    for _ in range(15):
        if "Ln 2, Col 3" in line(t, 23):
            break
        time.sleep(0.05)
        t.drain(0.05)
    check("LSP definition jumps to location",
          "Ln 2, Col 3" in line(t, 23), line(t, 23))

    t.send(":lsp references\r", delay=0.05)
    for _ in range(15):
        if "References" in "\n".join(t.screen.lines()):
            break
        time.sleep(0.05)
        t.drain(0.05)
    dump = "\n".join(t.screen.lines())
    check("LSP references popup lists locations",
          "References" in dump and "test.py:1:5" in dump and "test.py:2:3" in dump,
          dump)
    t.send(ESC, delay=0.1)

    t.send(":lsp code-actions\r", delay=0.05)
    for _ in range(15):
        if "Fix it" in "\n".join(t.screen.lines()):
            break
        time.sleep(0.05)
        t.drain(0.05)
    check("LSP code actions popup",
          "Code Actions" in "\n".join(t.screen.lines()) and
          "Fix it" in "\n".join(t.screen.lines()), t.screen.dump())
    t.send("\r", delay=0.15)
    t.send(CTRL("s"), delay=0.15)
    check("LSP code action applies edit",
          "good" in open(lsp_file).read(), repr(open(lsp_file).read()))

    t.send(":lsp rename renamed\r", delay=0.05)
    time.sleep(0.2)
    t.send(CTRL("s"), delay=0.15)
    check("LSP rename applies workspace edit",
          "renamed" in open(lsp_file).read(), repr(open(lsp_file).read()))

    t.send(":lsp format\r", delay=0.05)
    time.sleep(0.25)
    t.send(CTRL("s"), delay=0.15)
    check("LSP formatting applies full-document edit",
          open(lsp_file).read() == "formatted\n", repr(open(lsp_file).read()))

    t.send(":lsp signature\r", delay=0.05)
    for _ in range(15):
        if "print(value)" in "\n".join(t.screen.lines()):
            break
        time.sleep(0.05)
        t.drain(0.05)
    dump = "\n".join(t.screen.lines())
    check("LSP signature help popup",
          "Signature Help" in dump and "print(value)" in dump and
          "the value" in dump, dump)
    t.send(ESC, delay=0.1)

    t.send(":lsp document-symbols\r", delay=0.05)
    for _ in range(15):
        if "Document Symbols" in "\n".join(t.screen.lines()):
            break
        time.sleep(0.05)
        t.drain(0.05)
    dump = "\n".join(t.screen.lines())
    check("LSP document symbols popup",
          "Document Symbols" in dump and "func" in dump, dump)
    t.send(ESC, delay=0.1)

    t.send(":lsp workspace-symbols func\r", delay=0.05)
    for _ in range(15):
        if "Workspace Symbols" in "\n".join(t.screen.lines()):
            break
        time.sleep(0.05)
        t.drain(0.05)
    dump = "\n".join(t.screen.lines())
    check("LSP workspace symbols popup",
          "Workspace Symbols" in dump and "func (test)" in dump, dump)
    t.send(ESC, delay=0.1)

    t.send(":lsp incoming-calls\r", delay=0.05)
    for _ in range(15):
        if "Incoming Calls" in "\n".join(t.screen.lines()):
            break
        time.sleep(0.05)
        t.drain(0.05)
    dump = "\n".join(t.screen.lines())
    check("LSP call hierarchy incoming calls",
          "Incoming Calls" in dump and "caller" in dump, dump)
    t.send(ESC, delay=0.1)

    t.send(":lsp outgoing-calls\r", delay=0.05)
    for _ in range(15):
        if "Outgoing Calls" in "\n".join(t.screen.lines()):
            break
        time.sleep(0.05)
        t.drain(0.05)
    dump = "\n".join(t.screen.lines())
    check("LSP call hierarchy outgoing calls",
          "Outgoing Calls" in dump and "callee" in dump, dump)
    t.send(ESC, delay=0.1)

    t.send(":lsp status\r", delay=0.1)
    check("LSP status command reports server",
          "LSP: python" in line(t, 23), line(t, 23))
    t.send("\x1bl", delay=0.1)
    dump = "\n".join(t.screen.lines())
    check("Alt+L opens LSP menu",
          "Completion" in dump and "Go to Definition" in dump and
          "Rename Symbol" in dump, dump)
    t.send(ESC, delay=0.1)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    inc_file = os.path.join(lsp_proj, "inc.py")
    with open(inc_file, "w") as fh:
        fh.write("\n")
    t = Term([inc_file], cwd=lsp_proj, env=lsp_env)
    for _ in range(30):
        if "LSP ready: python" in line(t, 23):
            break
        time.sleep(0.05)
        t.drain(0.05)
    t.send("#inc", delay=0.08)
    for _ in range(30):
        if "Completion" in "\n".join(t.screen.lines()):
            break
        time.sleep(0.05)
        t.drain(0.05)
    dump = "\n".join(t.screen.lines())
    check("LSP live autocomplete appears while typing",
          "Completion" in dump and "include" in dump, dump)
    check("LSP completion filters by typed prefix",
          "Completion" in dump and "include" in dump and "printf" not in dump, dump)
    t.send("\r", delay=0.15)
    t.send(CTRL("s"), delay=0.15)
    check("LSP completion replaces typed prefix",
          open(inc_file).read() == "#include\n", repr(open(inc_file).read()))
    t.send(ESC, delay=0.1)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # Explorer Outline view backed by LSP document symbols
    outline_file = os.path.join(lsp_proj, "outline.py")
    with open(outline_file, "w") as fh:
        fh.write("def func():\n  return 0\n")
    t = Term([outline_file], cwd=lsp_proj, env=lsp_env)
    for _ in range(30):
        if "LSP ready: python" in line(t, 23):
            break
        time.sleep(0.05)
        t.drain(0.05)
    t.send(CTRL("b"), delay=0.15)
    t.send("3", delay=0.1)
    for _ in range(25):
        dump = "\n".join(t.screen.lines())
        if "func" in dump and "second" in dump:
            break
        time.sleep(0.05)
        t.drain(0.05)
    dump = "\n".join(t.screen.lines())
    check("Outline view lists LSP document symbols",
          "Outline" in line(t, 2) and "func" in dump and "second" in dump, dump)
    t.send(DOWN, delay=0.08)
    t.send("\r", delay=0.15)
    check("Outline view Enter jumps to symbol",
          "Ln 2, Col 3" in line(t, 23), line(t, 23))
    t.send(ESC, delay=0.1)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # Project workflow: search, replace, recent files, session restore
    wf_dir = p("wf_proj")
    wf_sub = os.path.join(wf_dir, "sub")
    os.makedirs(wf_sub, exist_ok=True)
    wf_a = os.path.join(wf_dir, "a.txt")
    wf_b = os.path.join(wf_sub, "b.txt")
    with open(wf_a, "w") as fh:
        fh.write("one needle two\nneedle again\n")
    with open(wf_b, "w") as fh:
        fh.write("needle in sub\n")
    wf_home = p("wf_home")
    os.makedirs(wf_home, exist_ok=True)
    wf_env = {"YALTE_HOME": wf_home, "YALTE_CONFIG": "", "YALTE_LSP": "off"}
    t = Term([wf_a], cwd=wf_dir, env=wf_env)
    t.send(ESC, delay=0.1)
    t.send(":grep needle\r", delay=0.05)
    for _ in range(20):
        if "Find in Files" in "\n".join(t.screen.lines()):
            break
        time.sleep(0.05)
        t.drain(0.05)
    dump = "\n".join(t.screen.lines())
    check("Project search lists recursive matches",
          "Find in Files: needle (3 matches)" in dump and
          "a.txt:1:5" in dump and "b.txt:1:1" in dump, dump)
    t.send(DOWN, delay=0.08)
    t.send("\r", delay=0.15)
    check("Project search Enter jumps to match",
          "Ln 2, Col 1" in line(t, 23), line(t, 23))

    t.send(":greplace needle => haystack\r", delay=0.1)
    time.sleep(0.15)
    t.drain(0.1)
    check("Project replace updates all files",
          open(wf_a).read() == "one haystack two\nhaystack again\n" and
          open(wf_b).read() == "haystack in sub\n",
          (open(wf_a).read(), open(wf_b).read()))
    check("Project replace reports counts",
          "Replaced 3 occurrences in 2 files" in line(t, 23), line(t, 23))

    t.send(":recent\r", delay=0.1)
    dump = "\n".join(t.screen.lines())
    check("Recent files picker lists opened file",
          "Recent Files" in dump and "a.txt" in dump, dump)
    t.send(ESC, delay=0.1)

    t.send(":set explorer=on\r", delay=0.1)
    t.send(":set explorer_width=30\r", delay=0.1)
    t.send(":e " + wf_b + "\r", delay=0.2)
    t.send(":vsplit\r", delay=0.15)
    t.send(":qa!\r", delay=0.15)
    t.wait()
    sess_dir = os.path.join(wf_home, "sessions")
    sess_files = [f for f in os.listdir(sess_dir)] if os.path.isdir(sess_dir) else []
    session_file = os.path.join(sess_dir, sess_files[0]) if sess_files else ""
    recent_file = os.path.join(wf_home, "recent.ini")
    check("Per-project session and recent state files are saved",
          len(sess_files) >= 1 and os.path.exists(recent_file),
          (sess_files, os.path.exists(recent_file)))

    t = Term([], cwd=wf_dir, env=wf_env)
    lines = t.screen.lines()
    dump = "\n".join(lines)
    check("Session restore reopens tabs",
          "a.txt" in lines[1] and "b.txt" in lines[1], lines[1])
    check("Session restore restores pane size, explorer, and split",
          "Files | Git | Outline" in dump and
          lines[3].index("|") == 30 and
          "one haystack two" in dump and "haystack in sub" in dump,
          (lines[2], lines[3], lines[4], dump))
    t.send(ESC, delay=0.1)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # Editor power features
    pair_f = mk("pairs.c", "\n")
    t = Term([pair_f], cwd=base, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(ESC, delay=0.1)
    t.send(":set auto_pairs=on\r", delay=0.1)
    t.send("i", delay=0.05)
    t.send("foo(")
    t.send(")")
    t.send(";")
    t.send("\r")
    t.send("(")
    t.send("\x7f")
    t.send(CTRL("s"), delay=0.1)
    check("Auto-pairs inserts, skips, and deletes pairs",
          open(pair_f).read() == "foo();\n\n", repr(open(pair_f).read()))
    t.send(ESC, delay=0.1)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    indent_f = mk("autoindent.c", "\n")
    t = Term([indent_f], cwd=base, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(ESC, delay=0.1)
    t.send(":set auto_pairs=off\r", delay=0.1)
    t.send(":set tab_width=4\r", delay=0.1)
    t.send("i", delay=0.05)
    t.send("void f() {\rreturn 1;")
    t.send(CTRL("s"), delay=0.1)
    check("Language-aware auto-indent after brace",
          open(indent_f).read() == "void f() {\n    return 1;\n",
          repr(open(indent_f).read()))
    t.send(ESC, delay=0.1)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    comment_f = mk("comment.c", "one\ntwo\nthree\n")
    t = Term([comment_f], cwd=base, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(ESC, delay=0.1)
    t.send("gc")
    t.send(CTRL("s"), delay=0.1)
    check("Comment toggle on current line",
          open(comment_f).read() == "// one\ntwo\nthree\n",
          repr(open(comment_f).read()))
    t.send("gc")
    t.send(CTRL("s"), delay=0.1)
    check("Comment toggle removes comment",
          open(comment_f).read() == "one\ntwo\nthree\n",
          repr(open(comment_f).read()))
    t.send(":2\r")
    t.send("gc")
    t.send(CTRL("s"), delay=0.1)
    check("Comment toggle on second line",
          open(comment_f).read() == "one\n// two\nthree\n",
          repr(open(comment_f).read()))
    t.send(":qa!\r", delay=0.1)
    t.wait()

    surround_f = mk("surround.txt", "hello world\n")
    t = Term([surround_f], cwd=base, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(ESC, delay=0.1)
    t.send(":surround \"\r", delay=0.1)
    t.send(CTRL("s"), delay=0.1)
    check("Surround wraps word with delimiters",
          open(surround_f).read() == "\"hello\" world\n",
          repr(open(surround_f).read()))
    t.send(":qa!\r", delay=0.1)
    t.wait()

    bracket_f = mk("brackets.c", "(abc)\n")
    t = Term([bracket_f], cwd=base, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(ESC, delay=0.1)
    t.send("%")
    check("Percent jumps to matching bracket",
          "Ln 1, Col 5" in line(t, 23), line(t, 23))
    t.send(":qa!\r", delay=0.1)
    t.wait()

    word_f = mk("wordcomp.txt", "foobar\nfoo \n")
    t = Term([word_f], cwd=base, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send("\x1b[F", delay=0.05)
    t.send("\x1b[B", delay=0.05)
    t.send("\x1b[F", delay=0.05)
    t.send("fo")
    t.send("\x1b[20~", delay=0.15)
    t.send(CTRL("s"), delay=0.1)
    check("Word completion expands typed identifier",
          open(word_f).read() == "foobar\nfoo foobar\n",
          repr(open(word_f).read()))
    t.send(ESC, delay=0.1)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    regex_f = mk("regex.txt", "foo:123 bar:45\n")
    t = Term([regex_f], cwd=base, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(ESC, delay=0.1)
    t.send(":rs/([a-z]+):([0-9]+)/\\2-\\1/g\r", delay=0.1)
    t.send(CTRL("s"), delay=0.1)
    check("Regex replace with capture groups",
          open(regex_f).read() == "123-foo 45-bar\n", repr(open(regex_f).read()))
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # Fuzzy quick open with preview, snippets, and multiple cursors
    fuzzy_dir = p("fuzzy_proj")
    fuzzy_sub = os.path.join(fuzzy_dir, "sub")
    os.makedirs(fuzzy_sub, exist_ok=True)
    fuzzy_target = os.path.join(fuzzy_sub, "deep_target.txt")
    with open(fuzzy_target, "w") as fh:
        fh.write("hello preview line\nsecond line\n")
    fuzzy_root = os.path.join(fuzzy_dir, "root.txt")
    with open(fuzzy_root, "w") as fh:
        fh.write("root\n")
    t = Term([fuzzy_root], cwd=fuzzy_dir, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(CTRL("p"), delay=0.1)
    t.send("dtg", delay=0.1)
    dump = "\n".join(t.screen.lines())
    check("Fuzzy quick open finds nested project file",
          "deep_target.txt" in dump, dump)
    check("Quick open shows file preview",
          "Preview:" in dump and "hello preview line" in dump, dump)
    t.send("\r", delay=0.15)
    check("Fuzzy quick open opens selected file",
          "deep_target.txt" in line(t, 0), line(t, 0))
    t.send(ESC, delay=0.1)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    snip_f = mk("snip.py", "\n")
    t = Term([snip_f], cwd=base, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(ESC, delay=0.1)
    t.send(":snippet def\r", delay=0.1)
    t.send(CTRL("s"), delay=0.1)
    check("Snippet inserts language template",
          "def name(args):" in open(snip_f).read(), repr(open(snip_f).read()))
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # Snippet files in .yalte/snippets (language folder and flat header formats)
    snip_dir = p("snippet_proj")
    os.makedirs(os.path.join(snip_dir, ".yalte", "snippets", "python"), exist_ok=True)
    with open(os.path.join(snip_dir, ".yalte", "snippets", "python", "log.snippet"), "w") as fh:
        fh.write('print("${1:value}")$0\n')
    with open(os.path.join(snip_dir, ".yalte", "snippets", "hello.snippet"), "w") as fh:
        fh.write("all hello\nhello $0 world\n")
    snip_py = os.path.join(snip_dir, "app.py")
    with open(snip_py, "w") as fh:
        fh.write("\n")
    t = Term([snip_py], cwd=snip_dir, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send("log", delay=0.05)
    t.send("\t", delay=0.15)
    t.send("42", delay=0.05)
    t.send(CTRL("s"), delay=0.1)
    check("Project folder snippet expands and replaces placeholder",
          open(snip_py).read() == 'print("42")\n', repr(open(snip_py).read()))
    t.send(ESC, delay=0.1)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    flat_txt = os.path.join(snip_dir, "note.txt")
    with open(flat_txt, "w") as fh:
        fh.write("\n")
    t = Term([flat_txt], cwd=snip_dir, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send("hello", delay=0.05)
    t.send("\t", delay=0.15)
    t.send(CTRL("s"), delay=0.1)
    check("Flat header snippet expands",
          open(flat_txt).read() == "hello  world\n", repr(open(flat_txt).read()))
    t.send(ESC, delay=0.1)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    mc_f = mk("multicursor.txt", "ab\ncd\n")
    t = Term([mc_f], cwd=base, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(ESC, delay=0.1)
    t.send("\x1b[15~", delay=0.1)
    t.send("i", delay=0.05)
    t.send("X")
    t.send(CTRL("s"), delay=0.1)
    check("Multiple cursors insert on all cursor lines",
          open(mc_f).read() == "Xab\nXcd\n", repr(open(mc_f).read()))
    t.send(ESC, delay=0.1)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # Code folding and side-by-side split panes
    fold_f = mk("fold.c", "void f() {\n    int x = 1;\n    int y = 2;\n}\nint z = 3;\n")
    t = Term([fold_f], cwd=base, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(ESC, delay=0.1)
    t.send("za", delay=0.1)
    dump = "\n".join(t.screen.lines())
    check("Code folding hides folded block lines",
          "int x" not in dump and "int z" in dump, dump)
    t.send("za", delay=0.1)
    dump = "\n".join(t.screen.lines())
    check("Code folding unfolds block",
          "int x" in dump and "int y" in dump, dump)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    split_a = mk("split_a.txt", "alpha\n")
    split_b = mk("split_b.txt", "beta\n")
    t = Term([split_a, split_b], cwd=base, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(ESC, delay=0.1)
    t.send(":vsplit\r", delay=0.15)
    dump = "\n".join(t.screen.lines())
    check("Vertical split shows both files side by side",
          "alpha" in dump and "beta" in dump and "|" in line(t, 2), dump)
    t.click(3, 2, 0) if hasattr(t, "click") else t.send("\x1b[<0;2;3M", delay=0.05)
    check("Split pane click focuses left pane",
          "split_a.txt" in line(t, 0), line(t, 0))
    before_bar = line(t, 2).find("|")
    t.send("\x1b[<0;40;3M", delay=0.05)
    t.send("\x1b[<32;30;3M", delay=0.05)
    t.send("\x1b[<0;30;3m", delay=0.05)
    after_bar = line(t, 2).find("|")
    check("Split pane divider can be dragged to resize",
          before_bar > 0 and after_bar > 0 and after_bar != before_bar,
          (before_bar, after_bar, t.screen.dump()))
    t.send(":only\r", delay=0.1)
    check("Closing split keeps active pane",
          "split_a.txt" in line(t, 0) and "beta" not in line(t, 2),
          (line(t, 0), line(t, 2)))
    t.send(":qa!\r", delay=0.1)
    t.wait()

    split_u1 = mk("split_utf8_a.txt", "café naïve\nééééé\nàèìòù\nplain\n")
    split_u2 = mk("split_utf8_b.txt", "beta\n")
    t = Term([split_u1, split_u2], cwd=base,
             env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(ESC, delay=0.1)
    t.send(":vsplit\r", delay=0.15)
    rows = [line(t, r) for r in range(2, 7)]
    bars = [r.find("|") for r in rows if "|" in r]
    check("Split panes keep column alignment with UTF-8 lines",
          len(bars) >= 3 and len(set(bars)) == 1 and
          all("beta" in r or r.find("|") == bars[0] for r in rows),
          (bars, rows))
    t.send(":qa!\r", delay=0.15)
    t.wait()

    toggle_file = os.path.join(lsp_proj, "toggle.py")
    with open(toggle_file, "w") as fh:
        fh.write("x = 1\n")
    toggle_env = {"YALTE_LSP": "", "YALTE_CONFIG": ""}
    t = Term([toggle_file], cwd=lsp_proj, env=toggle_env)
    time.sleep(0.3)
    t.drain(0.1)
    check("LSP is disabled by default",
          "LSP ready" not in "\n".join(t.screen.lines()), t.screen.dump())
    t.send(ESC, delay=0.1)
    t.send(":lsp\r", delay=0.1)
    for _ in range(30):
        if "LSP ready: python" in line(t, 23):
            break
        time.sleep(0.05)
        t.drain(0.05)
    check(":lsp command enables LSP",
          "LSP ready: python" in line(t, 23), line(t, 23))
    t.send(":lsp\r", delay=0.15)
    check(":lsp command disables already-enabled LSP",
          "LSP disabled" in line(t, 23), line(t, 23))
    t.send(":lsp\r", delay=0.1)
    for _ in range(30):
        if "LSP ready: python" in line(t, 23):
            break
        time.sleep(0.05)
        t.drain(0.05)
    check("LSP can restart after disable/enable cycle",
          "LSP ready: python" in line(t, 23), line(t, 23))
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # Build/run task integration, Output panel, and parsed errors
    task_dir = p("task_proj")
    os.makedirs(os.path.join(task_dir, ".yalte"), exist_ok=True)
    with open(os.path.join(task_dir, ".yalte", "config.ini"), "w") as fh:
        fh.write("task.build = sh build.sh\ntask.run = sh run.sh\n")
    with open(os.path.join(task_dir, "build.sh"), "w") as fh:
        fh.write("#!/bin/sh\necho 'main.c:2:3: error: broken build' >&2\nexit 2\n")
    with open(os.path.join(task_dir, "run.sh"), "w") as fh:
        fh.write("#!/bin/sh\necho 'hello from run'\n")
    task_file = os.path.join(task_dir, "main.c")
    with open(task_file, "w") as fh:
        fh.write("int main(void) {\n  return 0;\n}\n")
    t = Term([task_file], cwd=task_dir, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(ESC, delay=0.1)
    t.send(":build\r", delay=0.1)
    for _ in range(30):
        if "Task build failed" in line(t, 23):
            break
        time.sleep(0.05)
        t.drain(0.05)
    dump = "\n".join(t.screen.lines())
    check("Build task runs in Output panel",
          "broken build" in dump and "Task build failed" in line(t, 23),
          (dump, line(t, 23)))
    t.send(":errors\r", delay=0.1)
    dump = "\n".join(t.screen.lines())
    check("Compiler errors are parsed into errors picker",
          "Task Errors" in dump and "main.c:2:3" in dump, dump)
    t.send("\r", delay=0.15)
    check("Task error Enter jumps to location",
          "Ln 2, Col 3" in line(t, 23), line(t, 23))
    t.send(":run\r", delay=0.1)
    for _ in range(30):
        if ("hello from run" in "\n".join(t.screen.lines()) and
                "Task run finished" in line(t, 23)):
            break
        time.sleep(0.05)
        t.drain(0.05)
    dump = "\n".join(t.screen.lines())
    check("Run task displays output and finishes",
          "hello from run" in dump and "Task run finished" in line(t, 23),
          (dump, line(t, 23)))
    t.send(ESC, delay=0.1)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # Git integration
    if shutil.which("git"):
        gdir = p("git_proj")
        os.makedirs(gdir, exist_ok=True)
        subprocess.run(["git", "init", "-q"], cwd=gdir, check=True)
        subprocess.run(["git", "config", "user.email", "test@example.com"], cwd=gdir, check=True)
        subprocess.run(["git", "config", "user.name", "Test"], cwd=gdir, check=True)
        gfile = os.path.join(gdir, "main.c")
        with open(gfile, "w") as fh:
            fh.write("line1\nline2\n")
        subprocess.run(["git", "add", "main.c"], cwd=gdir, check=True)
        subprocess.run(["git", "commit", "-q", "-m", "initial"], cwd=gdir, check=True)
        branch_now = subprocess.check_output(["git", "rev-parse", "--abbrev-ref", "HEAD"], cwd=gdir, text=True).strip()
        subprocess.run(["git", "branch", "feature"], cwd=gdir, check=True)
        with open(gfile, "w") as fh:
            fh.write("line1\nchanged\nnew\n")
        with open(os.path.join(gdir, "new.txt"), "w") as fh:
            fh.write("untracked\n")
        t = Term([gfile], cwd=gdir, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
        t.send(ESC, delay=0.1)
        check("Git branch indicator appears in status bar",
              f"[{branch_now}]" in line(t, 23), line(t, 23))
        check("Gutter shows modified and added line markers",
              "2~" in line(t, 3) and "3+" in line(t, 4), (line(t, 3), line(t, 4)))
        t.send(CTRL("b"), delay=0.1)
        t.send("2", delay=0.1)
        dump = "\n".join(t.screen.lines())
        check("Git sidebar view lists repository changes",
              f"Git: {branch_now}" in dump and "main.c" in dump and
              "new.txt" in dump, dump)
        t.send(":git stage main.c\r", delay=0.15)
        staged = subprocess.check_output(["git", "status", "--porcelain"], cwd=gdir, text=True)
        check("Git stage command stages file",
              "M  main.c" in staged, staged)
        t.send(":git unstage main.c\r", delay=0.15)
        unstaged = subprocess.check_output(["git", "status", "--porcelain"], cwd=gdir, text=True)
        check("Git unstage command unstages file",
              " M main.c" in unstaged, unstaged)
        t.send(":git diff\r", delay=0.2)
        dump = "\n".join(t.screen.lines())
        check("Git diff displays unified diff in Output",
              "@@" in dump and "+new" in dump, dump)
        t.send(":git stage-all\r", delay=0.15)
        t.send(":git commit test commit\r", delay=0.2)
        log = subprocess.check_output(["git", "log", "--oneline"], cwd=gdir, text=True)
        check("Git commit prompt/command commits changes",
              "test commit" in log, log)
        t.send(":git branches\r", delay=0.1)
        dump = "\n".join(t.screen.lines())
        check("Git branch picker lists branches",
              "Git Branches" in dump and "feature" in dump, dump)
        t.send(ESC, delay=0.1)
        t.send(":git checkout feature\r", delay=0.2)
        t.send(ESC, delay=0.1)
        check("Git checkout updates branch indicator",
              "[feature]" in line(t, 23), line(t, 23))
        t.send(":qa!\r", delay=0.1)
        t.wait()

        # Conflict resolution mode
        conflict_file = os.path.join(gdir, "conflict.txt")
        with open(conflict_file, "w") as fh:
            fh.write("a\n"
                     "<<<<<<< HEAD\nours1\n=======\ntheirs1\n>>>>>>> feature\nb\n"
                     "<<<<<<< HEAD\nours2\n=======\ntheirs2\n>>>>>>> feature\nc\n"
                     "<<<<<<< HEAD\nours3\n=======\ntheirs3\n>>>>>>> feature\nd\n"
                     "<<<<<<< HEAD\nours4\n=======\ntheirs4\n>>>>>>> feature\ne\n")
        t = Term([conflict_file], cwd=gdir, env={"YALTE_LSP": "off", "YALTE_CONFIG": ""})
        t.send(ESC, delay=0.1)
        t.send(":conflicts\r", delay=0.1)
        check("Conflict mode shows conflict count and controls",
              "CONFLICT" in line(t, 23) and "Conflict 1/4" in line(t, 23),
              line(t, 23))
        t.send("o", delay=0.1)
        check("Conflict mode resolves ours",
              "Conflict 1/3" in line(t, 23), line(t, 23))
        t.send("t", delay=0.1)
        t.send("b", delay=0.1)
        check("Conflict mode resolves both",
              "Conflict 1/1" in line(t, 23), line(t, 23))
        t.send("x", delay=0.1)
        t.send(CTRL("s"), delay=0.15)
        check("Conflict mode resolves all conflicts and exits",
              open(conflict_file).read() ==
              "a\nours1\nb\ntheirs2\nc\nours3\ntheirs3\nd\ne\n" and
              "NORMAL" in line(t, 23),
              (repr(open(conflict_file).read()), line(t, 23)))
        t.send(":qa!\r", delay=0.1)
        t.wait()

    # Embedded terminal integration
    term_file = mk("terminal.txt", "echo SEL_RUN\n")
    t = Term([term_file], cwd=base,
             env={"SHELL": "/bin/sh", "TERM": "xterm",
                  "YALTE_LSP": "off", "YALTE_CONFIG": ""})
    t.send(ESC, delay=0.1)
    t.send(":terminal\r", delay=0.35)
    check("Embedded terminal opens in bottom panel",
          "Panel: Terminal 1/1" in line(t, 23) and "sh-" in "\n".join(t.screen.lines()),
          line(t, 23))
    t.send("echo TERM_ONE\r", delay=0.45)
    dump = "\n".join(t.screen.lines())
    check("Embedded terminal accepts input and shows output",
          "TERM_ONE" in dump and "echo TERM_ONE" in dump, dump)
    t.out = b""
    t.send("printf '\\033[31mRED\\033[0m \\033[1;4;38;2;10;20;30mRGB\\033[0m\\n'\r",
           delay=0.5)
    t.drain(0.15)
    dump = "\n".join(t.screen.lines())
    check("Terminal renders SGR colors and attributes",
          b"\x1b[38;5;1m" in t.out and
          b"\x1b[38;2;10;20;30m" in t.out and
          b"\x1b[1m" in t.out and b"\x1b[4m" in t.out and
          "RED RGB" in dump, dump)
    t.send(ESC, delay=0.1)
    t.send(":terminal new\r", delay=0.35)
    t.send("echo TERM_TWO\r", delay=0.45)
    dump = "\n".join(t.screen.lines())
    check("Multiple terminal sessions can be created",
          "TERM_TWO" in dump and "Panel: Terminal 2/2" in line(t, 23),
          (dump, line(t, 23)))
    t.send(ESC, delay=0.1)
    t.send(":terminal next\r", delay=0.35)
    dump = "\n".join(t.screen.lines())
    check("Terminal session switching cycles sessions",
          "TERM_ONE" in dump, dump)
    t.send(ESC, delay=0.1)
    t.send(":terminal run echo TERM_CMD\r", delay=0.45)
    dump = "\n".join(t.screen.lines())
    check("Terminal run command executes in active session",
          "TERM_CMD" in dump, dump)
    t.send(ESC, delay=0.1)
    t.send(CTRL("a"), delay=0.1)
    t.send(":terminal run\r", delay=0.5)
    dump = "\n".join(t.screen.lines())
    check("Terminal run selection sends selected text",
          "SEL_RUN" in dump, dump)
    t.send(":terminal\r", delay=0.25)
    t.send("\x1b[200~echo PASTED_TERM\x1b[201~", delay=0.1)
    t.send("\r", delay=0.45)
    dump = "\n".join(t.screen.lines())
    check("Bracketed paste goes to terminal, not editor buffer",
          "PASTED_TERM" in dump and open(term_file).read() == "echo SEL_RUN\n",
          (dump, repr(open(term_file).read())))
    t.send("seq 1 30\r", delay=0.5)
    t.send("\x1b[5~", delay=0.2)
    dump = "\n".join(t.screen.lines())
    check("Terminal scrollback PgUp shows earlier output",
          "20" in dump and "30" not in dump.split("PANEL")[0], dump)
    t.send("\x1b[6~", delay=0.1)
    t.send(ESC, delay=0.1)
    t.send(":terminal close\r", delay=0.2)
    t.send(":terminal close\r", delay=0.2)
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # Fish shell requires terminal query responses and UTF-8 wide/arrow handling
    if os.path.exists("/bin/fish"):
        t = Term([term_file], cwd=base,
                 env={"SHELL": "/bin/fish", "TERM": "xterm-256color",
                      "YALTE_LSP": "off", "YALTE_CONFIG": ""})
        t.send(ESC, delay=0.1)
        t.send(":terminal\r", delay=0.9)
        dump = "\n".join(t.screen.lines())
        check("Fish shell prompt starts after terminal query responses",
              "echo SEL_RUN" in open(term_file).read() and
              "\u276f" in dump, dump)
        t.send("echo FISH_OK\r", delay=0.6)
        dump = "\n".join(t.screen.lines())
        check("Fish shell input and output render correctly",
              "FISH_OK" in dump and "echo FISH_OK" in dump, dump)
        t.send(ESC, delay=0.1)
        t.send(":qa!\r", delay=0.1)
        t.wait()

    # Command palette
    pal_file = mk("palette.txt", "orig\n")
    t = Term([pal_file], cwd=base)
    t.send(ESC, delay=0.1)
    t.send("iX", delay=0.1)
    t.send(ESC, delay=0.1)
    t.send("\x1b[23~", delay=0.15)
    dump = "\n".join(t.screen.lines())
    check("F11 opens command palette with actions",
          "Commands:" in dump and "Save" in dump and
          "Quick Open" in dump, dump)
    t.send("save", delay=0.15)
    dump = "\n".join(t.screen.lines())
    check("Command palette filters actions while typing",
          "Commands: save" in dump and "Save As" in dump and
          "Quick Open" not in dump, dump)
    t.send("\r", delay=0.15)
    check("Command palette Enter executes selected action",
          open(pal_file).read() == "Xorig\n" and
          "Commands:" not in "\n".join(t.screen.lines()),
          (repr(open(pal_file).read()), t.screen.dump()))
    t.send(":qa!\r", delay=0.1)
    t.wait()

    # UX: locale, bookmarks, jump list, shortcuts, OSC52
    ux_dir = p("ux_fr_proj")
    os.makedirs(os.path.join(ux_dir, ".yalte", "locales"), exist_ok=True)
    fr_src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..",
                          ".yalte", "locales", "fr.locale")
    fr_dst = os.path.join(ux_dir, ".yalte", "locales", "fr.locale")
    if os.path.exists(fr_src):
        shutil.copy(fr_src, fr_dst)
    else:
        with open(fr_dst, "w") as fh:
            fh.write("action.save.label = Enregistrer\n")
    ux_file = os.path.join(ux_dir, "ux.txt")
    with open(ux_file, "w") as fh:
        fh.write("one\ntwo\nthree\n")
    ux_home = p("ux_home"); os.makedirs(ux_home, exist_ok=True)
    ux_xdg = p("ux_xdg"); os.makedirs(ux_xdg, exist_ok=True)
    t = Term([ux_file], cwd=ux_dir,
             env={"HOME": ux_home, "XDG_CONFIG_HOME": ux_xdg,
                  "YALTE_HOME": ux_home, "YALTE_CONFIG": "",
                  "YALTE_LSP": "off"})
    t.send(ESC, delay=0.1)
    t.send(":set locale=fr\r", delay=0.15)
    check("Locale command switches UI locale",
          "fr" in line(t, 23) and ("Locale" in line(t, 23) or "Langue" in line(t, 23)),
          line(t, 23))
    t.send("\x1b[23~", delay=0.15)
    t.send("enregistrer", delay=0.15)
    dump = "\n".join(t.screen.lines())
    check("French locale translates command palette actions",
          "Enregistrer" in dump, dump)
    t.send(ESC, delay=0.1)
    t.send(":2\r", delay=0.1)
    t.send("\x1bb", delay=0.15)
    check("Alt+B toggles bookmark",
          "Signet ajouté" in line(t, 23) or "Bookmark added" in line(t, 23),
          line(t, 23))
    t.send("\x1bk", delay=0.15)
    dump = "\n".join(t.screen.lines())
    check("Bookmark picker lists saved location",
          ("Signets (1)" in dump or "Bookmarks (1)" in dump) and
          "ux.txt:2" in dump, dump)
    t.send("\r", delay=0.15)
    t.send(":1\r", delay=0.1)
    t.send("\x1bj", delay=0.15)
    dump = "\n".join(t.screen.lines())
    check("Jump list records and lists jumps",
          ("Liste des sauts" in dump or "Jump List" in dump) and
          "ux.txt:" in dump, dump)
    t.send("\r", delay=0.15)
    check("Jump list Enter restores location",
          "Ligne 2" in line(t, 23) or "Ln 2" in line(t, 23), line(t, 23))
    t.send(":keys\r", delay=0.15)
    dump = "\n".join(t.screen.lines())
    check("Shortcuts overlay shows bindings",
          ("Raccourcis (" in dump or "Shortcuts (" in dump) and
          "Enregistrer" in dump, dump)
    t.send(ESC, delay=0.1)
    t.send(":set osc52=on\r", delay=0.15)
    t.out = b""
    t.send(CTRL("a"), delay=0.1)
    t.send(CTRL("c"), delay=0.15)
    t.drain(0.1)
    check("OSC52 clipboard copy emits terminal escape",
          b"\x1b]52;c;" in t.out, t.out[-200:])
    t.send(":qa!\r", delay=0.15)
    t.wait()

    # Auto-save, truecolor, Nerd Font, config auto-reload
    ux_cfg = os.path.join(ux_dir, "ux_config.ini")
    with open(ux_cfg, "w") as fh:
        fh.write("theme = forest\ncolors = truecolor\nnerd_font = on\n"
                 "auto_save = after_delay\nauto_save_delay = 1\n")
    ux_file2 = os.path.join(ux_dir, "auto.txt")
    with open(ux_file2, "w") as fh:
        fh.write("orig\n")
    t = Term([ux_file2], cwd=ux_dir,
             env={"HOME": ux_home, "XDG_CONFIG_HOME": ux_xdg,
                  "YALTE_HOME": ux_home, "YALTE_CONFIG": ux_cfg,
                  "YALTE_LSP": "off"})
    t.send(ESC, delay=0.1)
    check("Truecolor color mode emits 24-bit SGR",
          b"\x1b[38;2;" in t.out or b"\x1b[48;2;" in t.out)
    t.send(CTRL("b"), delay=0.15)
    dump = "\n".join(t.screen.lines())
    check("Nerd Font mode renders explorer glyphs",
          "\uf07b" in dump or "\uf07c" in dump or "\uf15b" in dump, dump)
    t.send(ESC, delay=0.1)
    t.send("iX", delay=0.15)
    t.send(ESC, delay=0.1)
    time.sleep(1.5)
    t.drain(0.3)
    check("Auto-save after_delay writes dirty file",
          open(ux_file2).read() == "Xorig\n" and
          "Auto-saved" in line(t, 23),
          (repr(open(ux_file2).read()), line(t, 23)))
    time.sleep(1.1)
    with open(ux_cfg, "w") as fh:
        fh.write("theme = amber\ncolors = truecolor\nauto_save = off\n")
    time.sleep(1.3)
    t.drain(0.25)
    check("Config file watcher auto-reloads changes",
          "Config auto-reloaded" in line(t, 23), line(t, 23))
    t.send(":qa!\r", delay=0.15)
    t.wait()

    # Scale & performance: background index, lazy highlighting, large-file mode
    perf_dir = p("perf_proj")
    os.makedirs(os.path.join(perf_dir, "nested"), exist_ok=True)
    for name in ("alpha.txt", "nested/beta.txt", "nested/gamma.txt"):
        with open(os.path.join(perf_dir, name), "w") as fh:
            fh.write("x\n")
    perf_home = p("perf_home"); os.makedirs(perf_home, exist_ok=True)
    perf_xdg = p("perf_xdg"); os.makedirs(perf_xdg, exist_ok=True)
    big_lines = "".join("int value_%d = %d; // comment\n" % (i, i)
                        for i in range(400))
    big_file = os.path.join(perf_dir, "big.c")
    with open(big_file, "w") as fh:
        fh.write(big_lines)
    perf_cfg = os.path.join(perf_dir, "perf.ini")
    with open(perf_cfg, "w") as fh:
        fh.write("syntax_lazy_lines = 100\nmemory_limit_mb = 16\n"
                 "undo_limit = 50\n")
    t = Term([os.path.join(perf_dir, "alpha.txt")], cwd=perf_dir,
             env={"HOME": perf_home, "XDG_CONFIG_HOME": perf_xdg,
                  "YALTE_HOME": perf_home, "YALTE_CONFIG": perf_cfg,
                  "YALTE_LSP": "off"})
    t.send(ESC, delay=0.1)
    time.sleep(0.35)
    t.send(":index\r", delay=0.15)
    check("Background project index completes with files",
          "Project index:" in line(t, 23) and
          "ready" in line(t, 23) and "files" in line(t, 23),
          line(t, 23))
    t.send(CTRL("p"), delay=0.15)
    t.send("beta", delay=0.15)
    dump = "\n".join(t.screen.lines())
    check("Quick open uses background project index",
          "nested/beta.txt" in dump, dump)
    t.send(ESC, delay=0.1)
    t.send(":e big.c\r", delay=0.5)
    check("Large file opens in lazy viewport highlighting",
          "big.c" in line(t, 0) and
          "int value_" in "\n".join(t.screen.lines()),
          (line(t, 0), t.screen.dump()))
    t.send(":qa!\r", delay=0.15)
    t.wait()

    ro_file = os.path.join(perf_dir, "readonly_big.txt")
    with open(ro_file, "w") as fh:
        fh.write("one\ntwo\nthree\nfour\nfive\n")
    ro_cfg = os.path.join(perf_dir, "ro.ini")
    with open(ro_cfg, "w") as fh:
        fh.write("large_file_mode = readonly\nlarge_file_lines = 3\n")
    t = Term([ro_file], cwd=perf_dir,
             env={"HOME": perf_home, "XDG_CONFIG_HOME": perf_xdg,
                  "YALTE_HOME": perf_home, "YALTE_CONFIG": ro_cfg,
                  "YALTE_LSP": "off"})
    check("Large file read-only mode blocks edits",
          "read-only" in line(t, 23), line(t, 23))
    t.send(ESC, delay=0.1)
    t.send("iX", delay=0.15)
    t.send(ESC, delay=0.1)
    t.send(CTRL("s"), delay=0.15)
    check("Large file read-only mode does not modify file",
          open(ro_file).read() == "one\ntwo\nthree\nfour\nfive\n" and
          "Read-only" in line(t, 23),
          (repr(open(ro_file).read()), line(t, 23)))
    t.send(":qa!\r", delay=0.15)
    t.wait()

    # Resize while pane focus is hidden should restore editor focus
    resize_file = os.path.join(perf_dir, "resize.txt")
    with open(resize_file, "w") as fh:
        fh.write("abc\n")
    t = Term([resize_file], cwd=perf_dir, rows=24, cols=80,
             env={"HOME": perf_home, "XDG_CONFIG_HOME": perf_xdg,
                  "YALTE_HOME": perf_home, "YALTE_CONFIG": "",
                  "YALTE_LSP": "off"})
    t.send(ESC, delay=0.1)
    t.send(CTRL("b"), delay=0.15)
    fcntl.ioctl(t.fd, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 30, 0, 0))
    os.kill(t.pid, signal.SIGWINCH)
    t.screen = Screen(24, 30)
    time.sleep(0.35)
    t.drain(0.2)
    t.send("iX", delay=0.15)
    t.send(ESC, delay=0.1)
    t.send(CTRL("s"), delay=0.15)
    check("Resize hiding focused pane returns focus to editor",
          open(resize_file).read() == "Xabc\n",
          (repr(open(resize_file).read()), t.screen.dump()))
    t.send(":qa!\r", delay=0.15)
    t.wait()

    # Formatter, linter, DAP debugger, plugins
    tool_dir = p("tools_proj"); os.makedirs(tool_dir, exist_ok=True)
    tool_file = os.path.join(tool_dir, "tool.py")
    with open(tool_file, "w") as fh:
        fh.write("x=1\n")
    mock_dap = os.path.join(REPO_DIR, "tests", "mock_dap.py")
    tool_cfg = os.path.join(tool_dir, "tools.ini")
    with open(tool_cfg, "w") as fh:
        fh.write("formatter.python = sed 's/x=1/x = 2/'\n"
                 "linter.python = printf '%%s:1:1: error: bad python\\n'\n"
                 "dap.python = python3 %s\n" % mock_dap)
    t = Term([tool_file], cwd=tool_dir,
             env={"HOME": p("tools_home"), "XDG_CONFIG_HOME": p("tools_xdg"),
                  "YALTE_HOME": p("tools_home"), "YALTE_CONFIG": tool_cfg,
                  "YALTE_LSP": "off"})
    t.send(ESC, delay=0.1)
    t.send(":format\r", delay=0.3)
    t.send(CTRL("s"), delay=0.15)
    check("External formatter command formats document",
          open(tool_file).read() == "x = 2\n", repr(open(tool_file).read()))
    t.send(":lint\r", delay=0.3)
    dump = "\n".join(t.screen.lines())
    check("External linter runs and reports problems",
          "Lint: 1 problem" in line(t, 23) and "bad python" in dump,
          (line(t, 23), dump))
    with open(tool_file, "w") as fh:
        fh.write("x = 1\ny = 2\n")
    t.send(":e!\r", delay=0.15)
    t.send(":2\r", delay=0.1)
    t.send(":debug\r", delay=0.4)
    check("DAP debugger starts with configured adapter",
          "Debugger started" in line(t, 23), line(t, 23))
    t.send(":break\r", delay=0.15)
    check("Breakpoint command toggles breakpoint",
          "Breakpoint added at line 2" in line(t, 23), line(t, 23))
    t.send(":debug continue\r", delay=0.4)
    t.send(":debug next\r", delay=0.3)
    check("DAP stopped event reports paused state",
          "Debugger paused" in line(t, 23), line(t, 23))
    t.send(":debug stack\r", delay=0.3)
    dump = "\n".join(t.screen.lines())
    check("DAP call stack is displayed in Output",
          "Call Stack" in dump and "main" in dump, dump)
    t.send(":debug vars\r", delay=0.3)
    dump = "\n".join(t.screen.lines())
    check("DAP variables are displayed in Output",
          "Variables" in dump and "x = 42" in dump, dump)
    t.send(":debug stop\r", delay=0.2)
    check("DAP debugger stops",
          "Debugger stopped" in line(t, 23), line(t, 23))
    t.send(":qa!\r", delay=0.15)
    t.wait()

    cc = shutil.which("cc") or shutil.which("gcc")
    if cc:
        plug_dir = p("plugin_proj")
        os.makedirs(os.path.join(plug_dir, ".yalte", "extensions"), exist_ok=True)
        plug_src = os.path.join(plug_dir, "hello_plugin.c")
        with open(plug_src, "w") as fh:
            fh.write('#include "plugin.h"\n'
                     'static const yalte_plugin_api_t *g_api;\n'
                     'static void cmd(void *user, const char *arg) {\n'
                     '  (void)user; (void)arg;\n'
                     '  g_api->insert_text(g_api->host, "PLUGIN_OK\\n");\n'
                     '  g_api->set_message(g_api->host, false, "Plugin ran");\n'
                     '}\n'
                     'bool yalte_plugin_init(const yalte_plugin_api_t *api) {\n'
                     '  g_api = api;\n'
                     '  return api->register_command(api->host, "hello", cmd, NULL);\n'
                     '}\n')
        plug_so = os.path.join(plug_dir, ".yalte", "extensions", "hello.so")
        subprocess.run([cc, "-shared", "-fPIC", "-I", os.path.join(REPO_DIR, "src"),
                        plug_src, "-o", plug_so], check=True)
        plug_file = os.path.join(plug_dir, "out.txt")
        with open(plug_file, "w") as fh:
            fh.write("\n")
        t = Term([plug_file], cwd=plug_dir,
                 env={"HOME": p("plug_home"), "XDG_CONFIG_HOME": p("plug_xdg"),
                      "YALTE_HOME": p("plug_home"), "YALTE_CONFIG": "",
                      "YALTE_LSP": "off"})
        t.send(ESC, delay=0.1)
        t.send(":hello\r", delay=0.25)
        ran_msg = "Plugin ran" in line(t, 23)
        t.send(CTRL("s"), delay=0.15)
        check("C shared library plugin registers and runs a command",
              ran_msg and "PLUGIN_OK" in open(plug_file).read(),
              (ran_msg, line(t, 23), repr(open(plug_file).read())))
        t.send(":qa!\r", delay=0.15)
        t.wait()

    # GTK GUI binary and yalte launcher selection
    gui_bin = os.path.join(REPO_DIR, "yalte-gui")
    if os.path.exists(gui_bin):
        gui_ver = subprocess.run([gui_bin, "--version"], capture_output=True,
                                 text=True, timeout=10)
        check("yalte-gui is a GTK build",
              gui_ver.returncode == 0 and "GTK" in gui_ver.stdout,
              gui_ver.stdout + gui_ver.stderr)
    # Launcher chooses sibling GUI for non-tty graphical sessions and falls
    # back to sibling TUI without a display or when GUI binary is missing.
    sel_dir = p("launcher_sel"); os.makedirs(sel_dir, exist_ok=True)
    shutil.copy2(os.path.join(REPO_DIR, "yalte"), os.path.join(sel_dir, "yalte"))
    marker = os.path.join(sel_dir, "chosen.txt")
    for name in ("yalte-gui", "yalte-tui"):
        path = os.path.join(sel_dir, name)
        with open(path, "w") as fh:
            fh.write("#!/bin/sh\necho %s > \"%s\"\n" % (name, marker))
        os.chmod(path, 0o755)
    res = subprocess.run([os.path.join(sel_dir, "yalte")],
                         env={"DISPLAY": ":0", "PATH": "/usr/bin:/bin"},
                         stdin=subprocess.DEVNULL, capture_output=True)
    chosen = open(marker).read().strip() if os.path.exists(marker) else ""
    check("yalte launcher chooses GTK binary in graphical non-tty session",
          res.returncode == 0 and chosen == "yalte-gui", chosen)
    if os.path.exists(marker):
        os.unlink(marker)
    res = subprocess.run([os.path.join(sel_dir, "yalte"), "file.txt"],
                         env={"PATH": "/usr/bin:/bin"},
                         stdin=subprocess.DEVNULL, capture_output=True)
    chosen = open(marker).read().strip() if os.path.exists(marker) else ""
    check("yalte launcher forces TUI when no display is available",
          res.returncode == 0 and chosen == "yalte-tui", chosen)
    if os.path.exists(marker):
        os.unlink(marker)
    os.unlink(os.path.join(sel_dir, "yalte-gui"))
    res = subprocess.run([os.path.join(sel_dir, "yalte")],
                         env={"DISPLAY": ":0", "PATH": "/usr/bin:/bin"},
                         stdin=subprocess.DEVNULL, capture_output=True)
    chosen = open(marker).read().strip() if os.path.exists(marker) else ""
    check("yalte launcher forces TUI when yalte-gui is not installed",
          res.returncode == 0 and chosen == "yalte-tui", chosen)

    rb_ignore = mk("rainbow_ignore.c", "// ([\nconst char *s = \"({\";\n")
    t = Term([rb_ignore], cwd=base)
    check("brackets in comments and strings are not rainbow-colored",
          b"\x1b[38;5;215m" not in t.out and
          b"\x1b[38;5;141m" not in t.out and
          b"\x1b[38;5;80m" not in t.out)
    t.send(CTRL("q"))
    t.wait()

finally:
    shutil.rmtree(base, ignore_errors=True)

print()
if failures:
    print("FAILURES:", failures)
    sys.exit(1)
print("ALL PTY TESTS PASSED")
