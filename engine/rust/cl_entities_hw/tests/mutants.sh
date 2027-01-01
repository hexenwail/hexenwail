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
cp "$rust"/src/{lib,brush_types,cl_clock,cl_colors,cl_entities_hw,cl_parse_h2,msg_io,packet_error,sizebuf}.rs src/
cp src/{cl_entities_hw,cl_parse_h2,lib}.rs "$work/"

replay() {
    local args=(--release --offline --manifest-path cl_entities_hw/Cargo.toml --test replay)
    cargo test "${args[@]}" --no-run || return 2
    cargo test "${args[@]}" || { grep -q 'test result: FAILED' "$work/log" && return 1; return 2; }
}
if [[ ${1:-} == -- ]]; then
    shift
    kill_cmd=("$@")
    cp "$rust"/{Cargo.toml,build.rs} .
    ln -s "$rust/../hexenworld" ../hexenworld
else
    kill_cmd=(replay)
    mkdir cl_entities_hw msg_io tests
    cp "$rust/tests/shared_abi.rs" tests/
    cp -R "$rust/cl_entities_hw"/{Cargo.toml,src,tests} cl_entities_hw/
    cp -R "$rust/msg_io"/{Cargo.toml,build.rs,src} msg_io/
fi
"${kill_cmd[@]}" >"$work/log" 2>&1 || { cat "$work/log" >&2; echo 'Unmutated baseline failed' >&2; exit 2; }

# Literal replacements. A missing or ambiguous site is a broken mutant.
mutants=(
    'baseline last slot|index < ENTITIES|index < ENTITIES - 1'
    'baseline model width|let model = self.short();|let model = self.byte();'
    'baseline static|let model = self.short();|self.short(); let model = self.short();'
    'entity layout|pub(crate) alpha: c_int,\n    pub(crate) effects: c_int,|pub(crate) effects: c_int,\n    pub(crate) alpha: c_int,'
    'entity number mask|word & ENTITY_MASK|word & 3'
    'baseline inheritance|*to = baselines[id];|*to = Entity::default();'
    'byte model|{ msg.short() } else { msg.byte() }|{ msg.short() } else { msg.short() }'
    'long model|{ msg.short() } else { msg.byte() }|{ msg.byte() } else { msg.byte() }'
    'effects width|to.effects = msg.long();|to.effects = msg.short();'
    'alpha before sound|to.alpha = msg.byte();|msg.short(); to.alpha = msg.byte();'
    'delta axes|bits & rot != 0|bits & pos != 0'
    'skip sound|if bits & U_SOUND != 0 { msg.short(); }|if false { msg.short(); }'
    'remove|to.active = 0;|to.active = 1;'
    'stale source|source == (*sequence & 255)|true'
    'sequence wrap|source == (*sequence & 255)|source == *sequence'
    'stale stamp|if apply { *sequence = incoming; }|if apply { *sequence = incoming; } else { return false; }'
    'partial packet|delta_fields(msg, to, word);|delta_fields(msg, to, word); if msg.failed() { return true; }'
    'player slot|.get_mut(slot as usize)|.get_mut((slot & 31) as usize)'
    'player flags|let flags = msg.short() & 0xffff;|let flags = msg.short();'
    'player msec|if flags & PF_MSEC != 0|if flags & PF_COMMAND != 0'
    'usercmd light|cmd.as_mut_ptr(), 0|cmd.as_mut_ptr(), 1'
    'velocity reset|state.velocity = [0.0; 3];|'
    'velocity axes|flags & VELOCITY[i] != 0|flags & VELOCITY[0] != 0'
    'model persistence|state.model = msg.short(); }|state.model = msg.short(); } else { state.model = 0; }'
    'skin persistence|state.skin = msg.byte(); }|state.skin = msg.byte(); } else { state.skin = 0; }'
    'effects high|state.effects |= msg.byte() << shift;|state.effects = msg.byte() << shift;'
    'effects high alone|(flags & bit != 0).then_some(shift)|(flags & bit != 0 && flags & PF_EFFECTS != 0).then_some(shift)'
    'effects truncated|msg.byte() << shift;|(msg.byte() & 0xff) << shift;'
    'weapon frame reset|state.weaponframe = if flags & PF_WEAPONFRAME != 0 { msg.byte() } else { 0 }|state.weaponframe = if flags & PF_WEAPONFRAME != 0 { msg.byte() } else { state.weaponframe }'
    'player sound|if flags & PF_SOUND != 0 { msg.short(); }|if false { msg.short(); }'
)
survived=0
for mutant in "${mutants[@]}"; do
    # The effects-high edit includes a literal |, so use the first and last delimiters.
    name=${mutant%%|*}
    edit=${mutant#*|}
    before=${edit%|*}
    after=${edit##*|}
    case "$name" in
        'baseline model width'|'baseline static') source_file=cl_parse_h2.rs ;;
        'delta axes'|'velocity axes'|'effects high alone') source_file=lib.rs ;;
        *) source_file=cl_entities_hw.rs ;;
    esac
    NAME="$name" BEFORE=${before//\\n/$'\n'} AFTER=${after//\\n/$'\n'} perl -0pe \
        's/\Q$ENV{BEFORE}\E/$ENV{AFTER}/g == 1 or die "Missing or ambiguous mutation site: $ENV{NAME}\n"' \
        "$work/$source_file" >"src/$source_file"
    rc=0
    "${kill_cmd[@]}" >"$work/log" 2>&1 || rc=$?
    cp "$work/$source_file" "src/$source_file"
    case $rc in
        0) echo "SURVIVED: $name"; survived=$((survived + 1)) ;;
        1) echo "killed: $name" ;;
        *) cat "$work/log" >&2; echo "BROKEN MUTANT: $name" >&2; exit 2 ;;
    esac
done
((survived == 0)) || { echo "FAIL: $survived mutant(s) survived" >&2; exit 1; }
echo "PASS: all ${#mutants[@]} mutants killed"
