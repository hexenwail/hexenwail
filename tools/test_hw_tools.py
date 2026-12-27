#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Loopback-only HexenWorld wire checks. Pass the installed bin directory."""
from contextlib import contextmanager
import os
from pathlib import Path
import socket
import subprocess as sp
import sys
from tempfile import TemporaryDirectory

BIN = Path(sys.argv[1]).resolve()
HOST = '127.0.0.1'
LIST = b'\xff' * 5 + b'd\n'
PRINT = b'\xff' * 5 + b'n'
QUERY = b'\xffc\0'


@contextmanager
def process(tool, *args, **kwargs):
    with sp.Popen([BIN / tool, *args], stdout=sp.PIPE, stdin=sp.PIPE, **kwargs) as p:
        try:
            yield p
        finally:
            if p.poll() is None:
                p.kill()


def endpoint():
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((HOST, 0))
    sock.settimeout(5)
    return sock


def query(sock, address):
    entry = bytes([127, 0, 0, 1, 0x69, 0x46])
    for response, expected, code in [
        (LIST, b' NONE\n', 0),
        (LIST + entry, b'1 entries\n127.0.0.1:26950\n', 0),
        (LIST + entry + b'x', b'not counting truncated last entry\n127.0.0.1:26950\n', 0),
        (LIST[:-1], b'Invalid response received', 1),
        (bytes(2048), b'Received oversized packet!', 1),
    ]:
        with process('hwmquery', address) as p:
            request, peer = sock.recvfrom(512)
            assert request == QUERY, request
            sock.sendto(response, peer)
            out, _ = p.communicate(timeout=8)
            assert p.returncode == code and expected in out, out


def console(sock, address):
    packet = b'\xff' * 5 + b'rcon fixture status\0'
    with process('hwrcon', address, 'fixture', 'status') as p:
        assert sock.recv(512) == packet
        assert p.wait(timeout=5) == 0
    with process('hwrcon', address, 'fixture', 'x' * 240) as p:
        out, _ = p.communicate(timeout=5)
        assert p.returncode == 1 and b'Command too long' in out, out
    with process('hwterm', address, 'fixture') as p:
        p.stdin.write(b'\nstatus\n')
        p.stdin.flush()
        request, peer = sock.recvfrom(512)
        assert request == packet, request
        for line in (b'first', b'second'):
            sock.sendto(PRINT + line + b'\0', peer)
        out, _ = p.communicate(timeout=8)
        assert p.returncode == 0 and b'RCON> first\nsecond\nRCON> ' in out, out


def master(sock, root):
    with endpoint() as reserve:
        server = reserve.getsockname()
    with process('hwmaster', '-ip', HOST, '-port', str(server[1]), cwd=root,
                 env=dict(os.environ, HOME=root, XDG_CONFIG_HOME=root)) as p:
        sock.settimeout(0.2)
        for _ in range(25):
            sock.sendto(QUERY, server)
            try:
                assert sock.recv(2048) == LIST
                break
            except socket.timeout:
                assert p.poll() is None, p.stdout.read()
        else:
            raise AssertionError('no master reply')
        sock.settimeout(5)
        for event in (b'k', b'a', b'C'):
            sock.sendto(b'\xff' + event, server)
            sock.sendto(b'\0y', server)
            result = sock.recv(2048)
            if event == b'C':
                assert result == LIST, result
            else:
                assert len(result) == len(LIST) + 6 and result.startswith(LIST), result
                assert int.from_bytes(result[-2:], 'big') == sock.getsockname()[1]
        p.stdin.write(b'quit\n')
        p.stdin.flush()
        p.wait(timeout=5)
        out = p.stdout.read()
        assert p.returncode == 0 and b'Shutting down.' in out, out


with endpoint() as client, TemporaryDirectory() as directory:
    addr = f'{HOST}:{client.getsockname()[1]}'
    query(client, addr)
    console(client, addr)
    master(client, directory)
print('PASS: HexenWorld query, console, terminal and master loopback')
