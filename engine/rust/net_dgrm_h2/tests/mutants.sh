#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Optional -- COMMAND receives the same archive and variant as the replay.
# Exit 1 means an observed mismatch; compilation/setup errors must return 2.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
crate=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/rust/src/net_dgrm_control"
ln -s "$crate/../hexenworld" "$work/hexenworld"
cp "$crate/"{Cargo.toml,build.rs} "$work/rust/"
for file in "$crate"/src/*.rs; do
    case ${file##*/} in
        net_dgrm_control.rs|net_dgrm_h2.rs) cp "$file" "$work/rust/src/" ;;
        *) ln -s "$file" "$work/rust/src/" ;;
    esac
done
cp "$crate/src/net_dgrm_control/client.rs" "$work/rust/src/net_dgrm_control/"
export OUT=$work/out VM_CALLBACKS=0 DGRAM_MUTANT=1
mkdir "$OUT"
if [[ $# != 0 ]]; then
    [[ $1 == -- && $# -gt 1 ]] || exit 2
    shift
fi
run() {
    local features=$PORT runner=replay.sh
    if [[ $PORT == net_dgrm_control ]]; then runner=replay_control.sh; fi
    if [[ $VARIANT == h2ded ]]; then features+=,h2ded_target; fi
    cargo build --release --offline --manifest-path "$work/rust/Cargo.toml" \
        --target-dir "$work/target-$features" --features "$features" || return 2
    export RUST_LIB=$work/target-$features/release/libengine_rs.a
    if [[ $# == 0 ]]; then bash "$here/$runner"; else "$@"; fi
}
export PORT VARIANT
for PORT in net_dgrm_h2 net_dgrm_control; do
    for VARIANT in client h2ded; do
        run "$@" >"$work/log" 2>&1 || { cat "$work/log"; exit 2; }
    done
done
count=0
survived=0
while IFS='@' read -r file VARIANT name before after; do
    PORT=${file%%/*}
    src=src/$file.rs
    BEFORE=$before AFTER=$after perl -0pe '
        s/\Q$ENV{BEFORE}\E/$ENV{AFTER}/g == 1 or die "mutant anchor not unique\n";
    ' "$crate/$src" >"$work/rust/$src"
    status=0
    run "$@" >"$work/log" 2>&1 || status=$?
    cp "$crate/$src" "$work/rust/$src"
    case $status in
        0) echo "SURVIVED: $name"; survived=$((survived+1)) ;;
        1) echo "killed: $name ($(grep -m1 -E 'datagram step|control [[:alnum:]_]+:|FAILED|^@@' "$work/log" || true))" ;;
        *) cat "$work/log"; echo "BROKEN: $name" >&2; exit 2 ;;
    esac
    count=$((count+1))
done <<'MUTANTS'
net_dgrm_h2@client@JS width@{ MAX_DATAGRAM_OLD } else@{ MAX_DATAGRAM_OLD + 1 } else
net_dgrm_h2@h2ded@EOM boundary@if len == remaining@if len < remaining
net_dgrm_h2@client@timeout equality@last_send_time > 1.0@last_send_time >= 1.0
net_dgrm_h2@h2ded@resend sequence@seq = seq.wrapping_sub(1)@seq = seq.wrapping_sub(2)
net_dgrm_h2@client@pending continuation@sock.send_next = 1;@sock.send_next = 0;
net_dgrm_h2@h2ded@ACK shift@width..width + remaining@width - 1..width - 1 + remaining
net_dgrm_h2@client@stale ACK log@Stale ACK received@Old ACK received
net_dgrm_h2@h2ded@ACK destination@HEADER as c_int, &raw mut from.0@HEADER as c_int, &raw mut (*sock).addr
net_dgrm_h2@client@duplicate count@duplicates.wrapping_add(1)@duplicates.wrapping_add(2)
net_dgrm_h2@h2ded@drop count@dropped.wrapping_add(count)@dropped.wrapping_add(1)
net_dgrm_h2@client@sequence wrap@unreliable_send_sequence = seq.wrapping_add(1)@unreliable_send_sequence = seq.saturating_add(1)
net_dgrm_h2@h2ded@debug fatal@zero length message@empty message
net_dgrm_h2@client@malformed length@total > n as usize@total > n as usize + 1
net_dgrm_h2@h2ded@padded data@total > n as usize@total != n as usize
net_dgrm_h2@client@ACK header@wire::pack_header(ACK, HEADER)@wire::pack_header(DATA, HEADER)
net_dgrm_h2@h2ded@header byte order@u32::from_be(header)@u32::from_le(header)
net_dgrm_control@client@extra control flags@flags == CTL@flags & CTL != 0
net_dgrm_control@h2ded@padded control@total == len as usize@total <= len as usize
net_dgrm_control@client@listen state@listen.unwrap()(state)@listen.unwrap()(1 - state)
net_dgrm_control@h2ded@stats counter@h2_dgram.packets_resent as c_int@h2_dgram.packets_sent as c_int
net_dgrm_control@client@ban mask@ip & mask == banned@ip == banned
net_dgrm_control@h2ded@player ordinal@if active == number@if i == number
net_dgrm_control@client@reply version@MSG_WriteByte(msg(), VERSION)@MSG_WriteByte(msg(), VERSION + 1)
net_dgrm_control@h2ded@reconnect boundary@connecttime < 2.0@connecttime <= 2.0
net_dgrm_control/client@client@handshake retries@for retry in 0..3@for retry in 0..2
net_dgrm_control/client@client@poll interval@        unsafe { SchedulePollProcedure(&raw mut RULE_POLL, 0.05); }@        unsafe { SchedulePollProcedure(&raw mut RULE_POLL, 0.1); }
MUTANTS
(( survived == 0 )) || { echo "FAIL: $survived of $count survived"; exit 1; }
echo "PASS: all $count killed"
