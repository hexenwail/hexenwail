#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run the release replay or -- COMMAND... in a private engine/rust tree.
# COMMAND returns 0 for success, 1 for a test failure and 2 for a build error.
set -euo pipefail
rust=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export CARGO_TARGET_DIR="$work/target"
mkdir -p "$work/rust/src"
cd "$work/rust"
cp "$rust"/src/{brush_types,cl_clock,cl_entities_hw,cl_parse_h2,msg_io,sizebuf}.rs src/
source_file=src/cl_entities_hw.rs
cp "$source_file" "$work/orig"

replay() {
    local args=(--release --offline --manifest-path cl_entities_hw/Cargo.toml --test replay)
    cargo test "${args[@]}" --no-run || return 2
    cargo test "${args[@]}" || { grep -q 'test result: FAILED' "$work/log" && return 1; return 2; }
}
if [[ ${1:-} == -- ]]; then
    shift
    kill_cmd=("$@")
    cp "$rust"/{Cargo.toml,build.rs} .
    cp "$rust/src/lib.rs" src/
    ln -s "$rust/../hexenworld" ../hexenworld
else
    kill_cmd=(replay)
    mkdir cl_entities_hw msg_io
    cp -R "$rust/cl_entities_hw"/{Cargo.toml,src,tests} cl_entities_hw/
    cp -R "$rust/msg_io"/{Cargo.toml,src} msg_io/
fi
"${kill_cmd[@]}" >"$work/log" 2>&1 || { cat "$work/log" >&2; echo 'Unmutated baseline failed' >&2; exit 2; }

# Literal replacements. A missing or ambiguous site is a broken mutant.
mutants=(
    'baseline last slot|index < ENTITIES|index < ENTITIES - 1'
    'baseline model width|let model = short();|let model = byte();'
    'baseline static|let model = short();|short(); let model = short();'
    'entity layout|pub(crate) alpha: c_int,\n    pub(crate) effects: c_int,|pub(crate) effects: c_int,\n    pub(crate) alpha: c_int,'
    'entity number mask|word & 511|word & 3'
    'baseline inheritance|*to = (*baselines)[id];|*to = Entity::default();'
    'byte model|{ short() } else { byte() }|{ short() } else { short() }'
    'long model|{ short() } else { byte() }|{ byte() } else { byte() }'
    'effects width|to.effects = MSG_ReadLong();|to.effects = short();'
    'alpha before sound|to.alpha = byte();|short(); to.alpha = byte();'
    'delta axes|[0, 12, 1]|[0, 12, 8]'
    'skip sound|if bits & (1 << 17) != 0 { short(); }|if false { short(); }'
    'remove|to.active = 0;|to.active = 1;'
    'stale source|source == (*sequence & 255)|true'
    'sequence wrap|source == (*sequence & 255)|source == *sequence'
    'stale stamp|if apply { *sequence = incoming; }|if apply { *sequence = incoming; } else { return 0; }'
    'partial packet|delta_fields(to, word);|delta_fields(to, word); if msg_badread != 0 { return 1; }'
    'player slot|.get_mut(slot as usize)|.get_mut((slot & 31) as usize)'
    'player flags|let flags = short() & 0xffff;|let flags = short();'
    'player msec|if flags & 1 != 0|if flags & 2 != 0'
    'usercmd light|cmd.as_mut_ptr(), 0|cmd.as_mut_ptr(), 1'
    'velocity reset|short() as f32 } else { 0.0 }|short() as f32 } else { *value }'
    'model persistence|state.model = short(); }|state.model = short(); } else { state.model = 0; }'
    'skin persistence|state.skin = byte(); }|state.skin = byte(); } else { state.skin = 0; }'
    'effects high|state.effects |= byte() << 8;|state.effects = byte() << 8;'
    'weapon frame reset|state.weaponframe = if flags & (1 << 8) != 0 { byte() } else { 0 }|state.weaponframe = if flags & (1 << 8) != 0 { byte() } else { state.weaponframe }'
    'player sound|if flags & (1 << 15) != 0 { short(); }|if false { short(); }'
)
survived=0
for mutant in "${mutants[@]}"; do
    # The effects-high edit includes a literal |, so use the first and last delimiters.
    name=${mutant%%|*}
    edit=${mutant#*|}
    before=${edit%|*}
    after=${edit##*|}
    NAME="$name" BEFORE=${before//\\n/$'\n'} AFTER=${after//\\n/$'\n'} perl -0pe \
        's/\Q$ENV{BEFORE}\E/$ENV{AFTER}/g == 1 or die "Missing or ambiguous mutation site: $ENV{NAME}\n"' \
        "$work/orig" >"$source_file"
    rc=0
    "${kill_cmd[@]}" >"$work/log" 2>&1 || rc=$?
    case $rc in
        0) echo "SURVIVED: $name"; survived=$((survived + 1)) ;;
        1) echo "killed: $name" ;;
        *) cat "$work/log" >&2; echo "BROKEN MUTANT: $name" >&2; exit 2 ;;
    esac
done
((survived == 0)) || { echo "FAIL: $survived mutant(s) survived" >&2; exit 1; }
echo "PASS: all ${#mutants[@]} mutants killed"
