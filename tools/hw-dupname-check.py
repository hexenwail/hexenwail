#!/usr/bin/env python3
#
# hw-dupname-check.py -- live check that a second HexenWorld client joining
# under a spawned client's name cannot hang hwsv (#679).
#
#   nix develop .#default -c ./tools/hw-dupname-check.py [basedir]
#   SERVER= the hwsv binary (default ./result-hwsv/bin/hwsv)
#
# WHY THIS EXISTS.  SV_ExtractFromUserinfo renames a duplicate name to
# "(1)name", "(2)name" ... and retried until no spawned client had it.  When
# the userinfo refused the rename the retry never ended and hwsv stopped
# serving everyone.  Two ways in, both from an unauthenticated UDP sender:
#
#   quote  the name holds a `"'.  Info_SetValueForKey refuses any value with
#          one, so "(1)a\"b" is never stored and the name stays a duplicate.
#          A real client cannot send it (its setinfo refuses the quote too),
#          but the connect packet's userinfo is an unquoted COM_Parse word,
#          and that keeps a `"'.
#   longquote  the same with a name of 64 bytes once the `"' is gone: too
#          long to store trimmed, so the userinfo keeps the quoted name (the
#          review of the first #679 fix found this one).
#   prespawn  an ordinary name, the second client connecting before the
#          first has spawned: the check looked at spawned clients only, so
#          both kept the name (#688).
#   full   the userinfo is nearly full and the name empty: "unnamed" does not
#          fit, so the first client spawns with an empty name, and the second
#          one's "(1)" does not fit either, so its name stays empty, a
#          duplicate of the first's.
#   highbyte  a name with a byte of 128 or more, which sv_highchars 1 (the
#          default) keeps.  Not a hang: it pins that the fix keeps the byte in
#          both names.  The first version of the fix read the byte signed and
#          dropped it, so the names came out "bb" and "(1)bb", unique but
#          wrong; this scenario wants the exact names.  Its userinfo is
#          quoted, as a real client's is: unquoted, COM_Parse ends the word
#          at the high byte (it reads a signed char), and the name is "b".
#
# Each scenario starts its own hwsv, spawns client A with a raw netchan (the
# server's own `cmd ...' stufftexts drive the signon), then connects client B
# under the same userinfo, spawns it too, and asks the server for `status'.
# PASS needs: B accepted and spawned, `status' answered within REPLY seconds,
# and A's and B's names in that status different (and, where a scenario
# names them, exactly those).  Before the fix the
# `status' never comes back.  Spawning B matters: the gamecode sets the
# class on spawn, and PF_setclass copied the userinfo's name over the
# deduplicated one, so a name the userinfo could not hold came back.
#
# The server's packets are Huffman coded.  The tool compiles the engine's own
# engine/hexenworld/shared/huffman.c into a scratch libhuff.so and decodes with
# it; what it sends starts with 0xff, which HuffDecode passes through raw.
#
# Requires cc, script (util-linux) and retail Hexen II and HexenWorld archives
# (PAK or PK3): hwsv refuses the demo. The server is killed by process group.
#
# SPDX-License-Identifier: GPL-2.0-or-later

import ctypes
import os
import re
import shlex
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
basedir = os.path.expanduser(sys.argv[1] if len(sys.argv) > 1 else "~/hexen2")
server = os.path.realpath(os.environ.get("SERVER", os.path.join(ROOT, "result-hwsv/bin/hwsv")))
REPLY = float(os.environ.get("REPLY", "5"))
MAP = os.environ.get("MAP", "demo1")

OOB = b"\xff\xff\xff\xff"
CLC_NOP, CLC_STRINGCMD = 1, 4
SVC_SERVERDATA = 11
PROTOCOLS = (25, 26, 100)

# --- Huffman, the engine's own -------------------------------------------------

def load_huff(tmp):
    so = os.path.join(tmp, "libhuff.so")
    stub = os.path.join(tmp, "stub.c")
    with open(stub, "w") as f:
        f.write("#include <stdio.h>\n#include <stdlib.h>\n#include <stdarg.h>\n"
                "void Sys_Error (const char *e, ...) { va_list a; va_start (a, e);"
                " vfprintf (stderr, e, a); va_end (a); abort (); }\n")
    eng = os.path.join(ROOT, "engine")
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-DH2W", "-DH2W_INTEGRATED",
                    "-I" + os.path.join(eng, "hexenworld/shared"),
                    "-I" + os.path.join(eng, "h2shared"),
                    "-I" + os.path.join(ROOT, "common"),
                    os.path.join(eng, "hexenworld/shared/huffman.c"), stub, "-o", so],
                   check=True)
    lib = ctypes.CDLL(so)
    lib.HuffInit()
    return lib

HUFF = None

def decode(pkt):
    out = ctypes.create_string_buffer(8192)
    n = ctypes.c_int(0)
    HUFF.HuffDecode(pkt, out, len(pkt), ctypes.byref(n), 8192)
    return out.raw[:n.value]

# --- a raw client --------------------------------------------------------------

class Client:
    def __init__(self, label, port):
        self.label = label
        self.addr = ("127.0.0.1", port)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.settimeout(0.05)
        self.out_seq = 1
        self.in_seq = 0
        self.in_rel = 0
        self.spawncount = None
        self.sent = set()
        self.queue = []
        self.spawned = False

    def send_raw(self, payload):
        self.sock.sendto(b"\xff" + payload, self.addr)

    def oob(self, text):
        self.send_raw(OOB + text.encode("latin-1"))

    def recv(self):
        try:
            pkt, _ = self.sock.recvfrom(8192)
        except socket.timeout:
            return None
        return decode(pkt)

    def wait_oob(self, first, limit):
        """The next connectionless reply whose first byte is in `first'."""
        end = time.time() + limit
        while time.time() < end:
            m = self.recv()
            if m and m[:4] == OOB and m[4:5] and m[4:5] in first:
                return m[4:]
        return None

    def cmd(self, s):
        if s not in self.sent:
            self.sent.add(s)
            self.queue.append(s)

    def tick(self):
        if self.queue:
            s = self.queue.pop(0)
            data = bytes([CLC_STRINGCMD]) + s.encode("latin-1") + b"\0"
        else:
            data = bytes([CLC_NOP])
        w1 = self.out_seq
        w2 = self.in_seq | (self.in_rel << 31)
        self.out_seq += 1
        self.send_raw(struct.pack("<II", w1, w2) + data)

    def take(self, m):
        if m[:4] == OOB or len(m) < 8:
            return
        w1, _ = struct.unpack("<II", m[:8])
        seq, rel = w1 & 0x7fffffff, w1 >> 31
        if seq <= self.in_seq:
            return
        self.in_seq = seq
        if rel:
            self.in_rel ^= 1
        body = m[8:]
        if self.spawncount is None:
            for i in range(len(body) - 8):
                if body[i] == SVC_SERVERDATA:
                    proto, count = struct.unpack("<ii", body[i + 1:i + 9])
                    if proto in PROTOCOLS:
                        self.spawncount = count
                        self.cmd("prespawn %d 0" % count)
                        break
        for c in re.findall(rb"cmd ([^\n\0]*)\n", body):
            self.cmd(c.decode("latin-1"))
        if b"skins\n" in body and self.spawncount is not None:
            self.cmd("begin %d" % self.spawncount)
            self.spawned = True

    def signon(self, limit=20):
        self.cmd("new")
        end = time.time() + limit
        while time.time() < end:
            self.tick()
            m = self.recv()
            while m is not None:
                self.take(m)
                m = self.recv()
            if self.spawned and not self.queue:
                for _ in range(10):  # let `begin' land and be acked
                    self.tick()
                    while self.recv() is not None:
                        pass
                return True
        return False

def keepalive(c, stop):
    while not stop.is_set():
        c.tick()
        while c.recv() is not None:
            pass

# --- one scenario per hwsv -------------------------------------------------------

def free_port():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p

def start_server(out, port):
    log = os.path.join(out, "server.log")
    cmd = " ".join(shlex.quote(a) for a in
                   [server, "-basedir", basedir, "-userdir", os.path.join(out, "srv"),
                    "-port", str(port), "+deathmatch", "1", "+map", MAP])
    env = dict(os.environ)
    env.pop("LD_LIBRARY_PATH", None)
    p = subprocess.Popen(["setsid", "timeout", "-k", "5", "300", "script", "-qfc", cmd, log],
                         stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT, env=env)
    end = time.time() + 40
    while time.time() < end:
        if p.poll() is not None:
            if os.path.isfile(log):
                with open(log, "rb") as f:
                    sys.stderr.buffer.write(f.read())
            raise SystemExit("hwsv exited early with basedir %s; see %s" % (basedir, log))
        try:
            if b"Building PHS" in open(log, "rb").read():
                time.sleep(2)
                return p, log
        except FileNotFoundError:
            pass
        time.sleep(0.5)
    raise SystemExit("hwsv did not spawn %s; see %s" % (MAP, log))

def stop_server(p):
    try:
        os.killpg(p.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    p.wait()

def trim_log(log, limit=1 << 20):
    """A hung hwsv prints a refusal per spin, ~30 MB in five seconds; /tmp may
    be RAM.  Keep the head and the tail."""
    try:
        if os.path.getsize(log) <= limit:
            return
        with open(log, "rb") as f:
            data = f.read()
    except FileNotFoundError:
        return
    lines = data.splitlines(keepends=True)
    cut = b"[... %d bytes cut by hw-dupname-check ...]\n" % (len(data) - len(b"".join(lines[:60] + lines[-20:])))
    with open(log, "wb") as f:
        f.write(b"".join(lines[:60]) + cut + b"".join(lines[-20:]))

def status_names(port):
    """`status' from a socket of its own: the clients' sockets have readers."""
    c = Client("probe", port)
    c.oob("status")
    m = c.wait_oob(b"n", REPLY)
    if m is None:
        return None
    return re.findall(r'^\d+ -?\d+ -?\d+ -?\d+ "(.*)" "', m[1:].decode("latin-1"), re.M)

def judge(names, want):
    if len(names) != 2 or names[0].lower() == names[1].lower():
        return False, "names not unique: %r" % names
    if want is not None and names != want:
        return False, "names %r, want %r" % (names, want)
    return True, "names %r" % names

def scenario(label, userinfo, tmp, prespawn=False, want=None):
    out = os.path.join(tmp, label)
    os.makedirs(out)
    port = free_port()
    p, log = start_server(out, port)
    stop = threading.Event()
    try:
        a = Client("A", port)
        a.oob("connect 1 %s" % userinfo)
        if a.wait_oob(b"j", REPLY) is None:
            return False, "client A was not accepted; see " + log
        if prespawn:
            # #688: B connects while A is still connecting, then both spawn
            b = Client("B", port)
            b.oob("connect 2 %s" % userinfo)
            if b.wait_oob(b"j", REPLY) is None:
                return False, "client B was not accepted; see " + log
            if not a.signon() or not b.signon():
                return False, "a client did not spawn; see " + log
            for c in (a, b):
                threading.Thread(target=keepalive, args=(c, stop), daemon=True).start()
            names = status_names(port)
            if names is None:
                return False, "no status after both spawned; see " + log
            return judge(names, want)
        if not a.signon():
            return False, "client A did not spawn; see " + log
        t = threading.Thread(target=keepalive, args=(a, stop), daemon=True)
        t.start()
        names = status_names(port)
        if names is None:
            return False, "no status after A spawned; see " + log

        b = Client("B", port)
        b.oob("connect 2 %s" % userinfo)
        accepted = b.wait_oob(b"j", REPLY) is not None
        names = status_names(port)
        if names is not None and accepted:
            # spawn B too: the gamecode sets its class on spawn, and
            # PF_setclass used to copy the userinfo's name back over the
            # deduplicated one
            if not b.signon():
                return False, "client B did not spawn; see " + log
            threading.Thread(target=keepalive, args=(b, stop), daemon=True).start()
            names = status_names(port)
        if names is None:
            data = open(log, "rb").read()
            spam = data.count(b"Can't use keys") + data.count(b"Info string length exceeded")
            return False, ("hwsv stopped answering after B connected (HANG: %d refusal lines in %s)"
                           % (spam, log))
        if not accepted:
            return False, "B was not accepted, status %r" % names
        return judge(names, want)
    finally:
        stop.set()
        stop_server(p)
        trim_log(log)

def main():
    global HUFF
    if not os.access(server, os.X_OK):
        raise SystemExit("no hwsv at %s (set SERVER=)" % server)
    if not basedir or not all(os.path.isdir(os.path.join(basedir, d)) for d in ("data1", "hw")):
        raise SystemExit("hwsv needs retail data in data1/ and hw/ under %r" % basedir)
    tmp = tempfile.mkdtemp(prefix="hw-dupname.")
    HUFF = load_huff(tmp)
    pad = "\\pad\\" + "x" * 63
    scenarios = [
        ("quote", '\\name\\dup"name\\rate\\2500'),
        # a `"' in a name too long to store trimmed (64 bytes once the quote
        # goes): the userinfo keeps the quoted name, and the check must not
        ("longquote", '\\name\\"' + "a" * 64),
        # an ordinary name, B connecting before A has spawned (#688)
        ("prespawn", "\\name\\bob"),
        # 189+ bytes with the empty name: "unnamed" (13 bytes with its key)
        # does not fit once `\name\' is gone, and neither does "(1)".
        ("full", "\\name\\" + pad + pad.replace("pad", "pae") + "\\pq\\" + "y" * 47),
        # a high byte, kept by the default sv_highchars 1, in both names.
        # Quoted, as a real client sends it: COM_Parse reads a signed char,
        # so an unquoted word ends at the first byte of 128 or more
        ("highbyte", '"\\name\\b\xe9b"'),
    ]
    want = {"highbyte": ["b\xe9b", "(1)b\xe9b"]}
    failed = 0
    for label, ui in scenarios:
        ok, what = scenario(label, ui, tmp, prespawn=label == "prespawn", want=want.get(label))
        print("%s %s: %s" % ("PASS" if ok else "FAIL", label, what))
        failed += not ok
    print("output in", tmp)
    sys.exit(1 if failed else 0)

if __name__ == "__main__":
    main()
