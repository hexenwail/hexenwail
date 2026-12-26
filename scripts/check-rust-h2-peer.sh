#!/usr/bin/env bash
# check-rust-h2-peer.sh [18|19|20|21|100|19js ...] — optional native Linux UDP
# gate (#294). No args runs all dialects. 19js is candidate-only: the last
# switchable C tree predates -jsprotocol19. H2 100 is NOT HexenWorld 100.
#
# From the repository root, build the all-C reference from the last switchable
# revision, “feat(rust): port wad through the consolidated static library (#247)”.
# Its defaults already linked Rust. See scripts/lib/rust-gate.sh.
#   c=$(mktemp -d)
#   git archive cc86c3ea92422b38f4488065bcb581b886ec6743 | tar -x -C "$c"
#   nix develop --command cmake -S "$c/engine" -B "$c/build" -DBUILD_DEDICATED=ON \
#     -DUSE_RUST_HASHINDEX=OFF -DUSE_{MATHLIB,SIZEBUF,CRC,LINK_OPS,MSG_IO,INFO_STR,STRLCPY,STRLCAT,HUFFMAN,WAD}_RS=OFF
#   nix develop --command cmake --build "$c/build" --parallel --target glhexen2 h2ded
#   C_CLIENT="$c/build/bin/glhexen2" C_SERVER="$c/build/bin/h2ded" \
#   RUST_CLIENT="$(nix build .#nixos --no-link --print-out-paths)/bin/hexenwail" \
#   RUST_SERVER="$(nix build .#h2ded --no-link --print-out-paths)/bin/h2ded" \
#   BASEDIR="$(nix build .#demodata --no-link --print-out-paths)/share/hexenwail" \
#   nix shell nixpkgs#python3 --command scripts/check-rust-h2-peer.sh
#
# BASEDIR must contain playable demo1 data including gamecode for both builds.
# Both processes get isolated userdirs. Uses SDL offscreen, no X or root.
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
if [[ ${1:-} == --help || ${1:-} == -h ]]; then
    sed -n '2,/^# SPDX/p' "$0"
    exit 0
fi
: "${BASEDIR:?set BASEDIR to the game data directory}"
: "${C_CLIENT:?set C_CLIENT to the C-only client}" "${C_SERVER:?set C_SERVER to the C-only h2ded}"
: "${RUST_CLIENT:?set RUST_CLIENT to the candidate client}" "${RUST_SERVER:?set RUST_SERVER to the candidate h2ded}"
tools=$(cd "$(dirname "$0")/../tools" && pwd)
export PYTHONPATH=$tools LIBGL_ALWAYS_SOFTWARE=1
exec python3 -B - "$@" <<'PY'
import os
from pathlib import Path
import platform
import re
import socket
import sys
import tempfile

from test_h2_signon import BASEDIR, VIDEO, ports, run


def discover(port, log):
    # The engine substitutes the machine's local IP for 127.0.0.1. Build
    # the entire expected control reply independently of either wire codec.
    ip = re.search(r'UDP,? local address: ([0-9.]+)', log, re.I).group(1)
    body = b'\x83' + f'{ip}:{port}'.encode() + b'\0peer-server\0demo1\0\0\x02\x05'
    expected = (0x80000000 | (len(body) + 4)).to_bytes(4, 'big') + body
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.settimeout(3)
        sock.connect(('127.0.0.1', int(port)))
        sock.send(b'\x80\0\0\x0e\x02HEXENII\0\x05')
        actual = sock.recv(65535)
    if actual != expected:
        raise RuntimeError(f'discovery: expected {expected!r}, got {actual!r}')


def check(client, server, protocol):
    version = '19 (jsHexen2)' if protocol == '19js' else protocol
    # The C client's local server prints a protocol too, but with a suffix.
    if not re.search(r'^Server (?:using protocol |protocol: )' + re.escape(version) + '$', client, re.M):
        raise RuntimeError(f'client did not negotiate {version}')
    if re.findall(r'CL_SignonReply: (\d+)', client) != ['1', '2', '3', '4']:
        raise RuntimeError('incomplete or out-of-order signon')
    if ('Sending clc_disconnect' not in client or
            not re.search(r'Client 127\.0\.0\.1:\d+ connected.*peertest entered the game.*'
                          r'(?:Client peertest removed|peertest disconnected)', server, re.S)):
        raise RuntimeError('missing UDP join or disconnect')
    samples = [tuple(map(int, p)) for p in re.findall(r'Viewpos: \((-?\d+) (-?\d+) (-?\d+)\)', client)]
    if len(samples) != 14 or samples[-2][:2] == samples[-1][:2]:
        raise RuntimeError(f'no horizontal movement: {samples}')
    ground = samples[0][2]
    peak = max(z for _, _, z in samples[1:-1])
    if peak <= ground or samples[-2][2] != ground:
        raise RuntimeError(f'jump or landing not observed: {samples}')
    versions = [re.search(r'^Hexenwail (\S+)', log, re.M).group(1) for log in (client, server)]
    print(f'PASS {versions[0]} -> {versions[1]}: discovery, signon, jump z={peak}, '
          f'landed {samples[-2]} -> {samples[-1]}, disconnected', flush=True)


def play(protocol, client, server):
    print(f'H2 {protocol} {client} -> {server}: ', end='', flush=True)
    js = ['-jsprotocol19'] if protocol == '19js' else []
    port, hwport, cport, chwport = ports()
    args = ['-dedicated', '2', '-protocol', '19' if js else protocol, *js,
            '+coop', '1', '+deathmatch', '0', '+hostname', 'peer-server',
            '+sys_ticrate', '0.013888889', '+map', 'demo1']
    clargs = [*VIDEO, *js, '+vid_vsync', '0', '+host_maxfps', '72', '+name', 'peertest',
              '+connect', '127.0.0.1:' + port, '+exec', 'peer.cfg']
    with tempfile.TemporaryDirectory() as tmp:
        sv, cl = Path(tmp) / 'server', Path(tmp) / 'client'
        (cl / 'data1').mkdir(parents=True)
        # The historical wait verb takes no count. Jump in place before
        # walking: a slow frame can carry a moving player onto a slope.
        w = 'wait\n'
        (cl / 'data1/peer.cfg').write_text(
            w*120 + 'viewpos\n+jump\n' + w*10 + '-jump\n' + ('viewpos\n' + w*5)*12 +
            '+forward\n' + w*15 + '-forward\n' + w*15 + 'viewpos\n' +
            'disconnect\n' + w*12 + 'cl_confirmquit 0\nquit\n')
        with run(binaries[server], sv, port, hwport, args, 'Server spawned.') as startup:
            discover(port, startup)
            with run(binaries[client], cl, cport, chwport, clargs, None) as log:
                server_log = (sv / 'qconsole.log').read_text(errors='replace')
                try:
                    check(log, server_log, protocol)
                except RuntimeError:
                    print(log[-1500:], server_log[-1000:], file=sys.stderr)
                    raise


supported = ('18', '19', '20', '21', '100', '19js')
protocols = sys.argv[1:] or supported
if not set(protocols) <= set(supported):
    sys.exit(f'expected H2 protocols from {supported}')
binaries = {name: Path(os.environ[name]).absolute() for name in
            ('C_CLIENT', 'C_SERVER', 'RUST_CLIENT', 'RUST_SERVER')}
for kind in ('CLIENT', 'SERVER'):
    if binaries['C_' + kind].samefile(binaries['RUST_' + kind]):
        sys.exit(f'C and Rust {kind} must be distinct binaries')
print(f'{platform.system()} {platform.machine()} UDP demo1: {BASEDIR}')
for protocol in protocols:
    if protocol == '19js':
        print('19js: candidate-only control, not mixed C evidence')
        play(protocol, 'RUST_CLIENT', 'RUST_SERVER')
    else:
        play(protocol, 'C_CLIENT', 'RUST_SERVER')
        play(protocol, 'RUST_CLIENT', 'C_SERVER')
PY
