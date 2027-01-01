#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# -- COMMAND runs the old gate in the private tree (1 = mismatch, 2 = broken).
# --finale keeps the original gate's wrong-gamecode negative control.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export CARGO_TARGET_DIR="$work/target"
mkdir -p "$work/engine/rust/"{src,tests}
cp tests/shared_abi.rs "$work/engine/rust/tests/"
ln -s "$PWD/../../common" "$work/common"
for dir in h2shared hexen2; do ln -s "$PWD/../$dir" "$work/engine/$dir"; done
cp src/{lib,brush_types,cl_clock,cl_colors,cl_parse_h2,cl_tent,msg_io,packet_error,sizebuf,stream_kind,strlcpy}.rs "$work/engine/rust/src/"
src=$PWD/src
mkdir "$work/engine/rust/cl_parse_h2"
cp -R cl_parse_h2/tests "$work/engine/rust/cl_parse_h2/"
replay() {
    cargo test --release --offline --manifest-path cl_parse_h2/Cargo.toml --no-run || return 2
    local name bin
    for name in gl web; do
        for bin in "$CARGO_TARGET_DIR"/release/deps/"$name"-*; do
            [[ -x $bin ]] || continue
            "$bin" || return 1
            break
        done
        [[ -x $bin ]] || return 2
    done
}
finale=false
case ${1:-} in
    --) shift; kill_cmd=("$@") ;;
    --finale|'')
        if [[ ${1:-} == --finale ]]; then finale=true; fi
        cp cl_parse_h2/{Cargo.toml,build.rs} "$work/engine/rust/cl_parse_h2/"
        kill_cmd=(replay) ;;
    *) echo "usage: $0 [--finale | -- COMMAND ...]" >&2; exit 2 ;;
esac
cd "$work/engine/rust"
"${kill_cmd[@]}" >"$work/log" 2>&1 || { cat "$work/log"; exit 2; }
count=0
survived=0
while IFS='@' read -r name before after module; do
    file=${module:-cl_parse_h2}.rs
    BEFORE=$before AFTER=$after perl -0pe '
        s/\Q$ENV{BEFORE}\E/$ENV{AFTER}/g == 1 or die "mutant anchor not unique\n";
    ' "$src/$file" >"src/$file"
    status=0
    "${kill_cmd[@]}" >"$work/log" 2>&1 || status=$?
    cp "$src/$file" "src/$file"
    case $status in
        0) echo "SURVIVED: $name"; survived=$((survived+1)) ;;
        1)
            if $finale && ! grep -q 'packet trace mismatch' "$work/log"; then
                cat "$work/log"; echo 'Expected a trace difference, not a crash or timeout' >&2; exit 2
            fi
            echo "killed: $name ($(grep -m1 -E 'packet trace mismatch|Assertion|divergence' "$work/log" || true))" ;;
        *) cat "$work/log"; echo "BROKEN: $name" >&2; exit 2 ;;
    esac
    count=$((count+1))
    if $finale; then break; fi
done <<'MUTANTS'
wrong-gamecode Quake finale@unsafe { FS_QuakeMode() } != QUAKEMAPS@unsafe { FS_QuakeMode() } == -QUAKEMAPS
old inventory tail@protocol >= PROTOCOL_UH2_114 && !old@protocol >= PROTOCOL_UH2_114
page count high bit@count & ITEM_COUNT_MASK@count & 255
page capacity@index + 1..pages.len()@index + 1..pages.len() - 1
inventory callback order@return Some((artifact_id(i), value));@return Some((16 - artifact_id(i), value));
model glow@H2_ParseRenderer.glow).cast::<[f32; 4]>() = rgba;@H2_ParseRenderer.glow).cast::<[f32; 4]>() = rgba.map(|v| v + 1.0);
keepalive interval@time - (unsafe { LAST_NOP }) < 5.0@time - (unsafe { LAST_NOP }) < 50.0
packed sound channel@unpack_channel(key)@unpack_channel(key & !4)
js angle wrapping@angle % 360.0@angle % 180.0@msg_io
static alpha@field!(e, alpha, u8) = b.alpha;@field!(e, alpha, u8) = b.alpha ^ 1;
entity extension bit@self.bits & BIT20 != 0 && protocol@self.bits & BIT20 == 0 && protocol
clientdata water flag@bits & SU_INWATER@bits & SU_ONGROUND
clientdata weapon slot@stats[STAT_WEAPON] = wire.short()@stats[STAT_WEAPON + 1] = wire.short()
puzzle name bound@puzzle, 10);@puzzle, 9);
seek suppression@if unsafe { *F.seeking } == 0 { return Stuff; }@if unsafe { *F.seeking } != 0 { return Stuff; }
peak packet size@LastServerMessageSize.max(size)@size
MUTANTS
(( survived == 0 )) || { echo "FAIL: $survived of $count survived"; exit 1; }
echo "PASS: all $count killed"
