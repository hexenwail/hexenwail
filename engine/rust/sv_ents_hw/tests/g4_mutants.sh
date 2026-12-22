#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Proves the sv_ents_hw slice G4 differential harness can fail (#469).
# Applies each mutant to sv_ents_hw.rs or sv_fat_pvs.rs, rebuilds the
# archive with sv_ents_hw,world_trace_hw, runs run_g4_harness.sh without the
# coverage pass, and requires a MISMATCH -- a difference between the Rust and
# the C -- for every mutant except the CONTROL, which only edits a comment
# and must survive. Host mutations must stay within the G4 section. Both
# sources are restored on exit.
#
#   bash engine/rust/sv_ents_hw/tests/g4_mutants.sh            # all mutants
#   bash engine/rust/sv_ents_hw/tests/g4_mutants.sh 12 30      # mutants 12 and 30
#
# Not part of check-rust-sv-main.sh (it rewrites tracked sources); run it
# when G4, the shared visibility test or g4_harness.c changes. HARNESS_CASES
# sets the case count per run (default 50000).  Needs perl, cargo, cc -- run
# inside `nix develop`.  g1_mutants.sh, g2_mutants.sh and g3_mutants.sh cover
# the rest of the module.
#
# Not listed, because they are equivalent by construction rather than
# untested (each is the mutation one would try first):
#   * Reading cl->spectator before the EF_NODRAW test rather than in its
#     else-if: a plain load, no side effect, and the value is the same.
#   * The six sv_playermodel comparisons as an iterator's all() rather than
#     an && chain: both stop at the first match and neither has a side effect.
#   * siege() evaluated twice per client rather than once: dmMode.integer and
#     sv_globals.defLosses do not change during the call.
#   * The entity loop's body as a function with early returns rather than
#     continue: the edict number and pointer advance after it either way.
#   * A wrong NEXT_EDICT stride (sizeof (edict_t) without the progs fields,
#     or rounded): it reads misaligned edicts, whose garbage leaf counts and
#     string indices crash the harness (SIGSEGV) before any comparison, which
#     catches it but not as a MISMATCH.  Listed instead: EDICT_NUM per step,
#     the same edicts with extra calls.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
crate="$(cd "$here/../.." && pwd)"
host="$crate/src/sv_ents_hw.rs"
visibility="$crate/src/sv_fat_pvs.rs"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
sources=("$host" "$visibility")
for file in "${sources[@]}"; do cp "$file" "$work/"; done
restore() {
	for file in "${sources[@]}"; do cp "$work/${file##*/}" "$file"; done
}
trap restore EXIT
export HARNESS_CASES="${HARNESS_CASES:-50000}"
export HARNESS_FAIL_FAST=1
g4_start=$(grep -n -- '^// --- the players and the entity frame (slice G4)' "$host" | cut -d: -f1)
[ -n "$g4_start" ] || { echo "error: no G4 section marker in $host" >&2; exit 2; }

# kind|name|perl -0 substitution. KILL and PVS must mismatch; CONTROL survives.
# shellcheck disable=SC2016  # perl code, not shell: nothing should expand
mutants=(
	'CONTROL|a comment changes|s/\/\/ ZOID visibility tracking/\/\/ visibility tracking, after ZOID/'
	# the players: who is seen
	'KILL|unspawned clients sent|s/!= h\.cs_spawned \{/== h.cs_spawned {/'
	'KILL|spec_track ignored|s/ && !\(spec_track != 0 && spec_track\.wrapping_sub\(1\) == j\)//'
	'KILL|spec_track off by one|s/spec_track\.wrapping_sub\(1\) == j/spec_track == j/'
	'KILL|EF_NODRAW players treated as drawn|s/if cvt_c\(vf\(ent, h\.v_effects\)\) & h\.ef_nodraw != 0 \{\n                if siege/if false {\n                if siege/'
	'KILL|any class sees EF_NODRAW in siege|s/vf\(clent, h\.v_playerclass\) == h\.class_dwarf as f32/true/'
	'KILL|the seen player.s class, not the viewer.s|s/vf\(clent, h\.v_playerclass\)/vf(ent, h.v_playerclass)/'
	'KILL|siege without the progs test|s/SvEntsHw_DmMode\(\) == hf\(\)\.dm_siege && SvEntsHw_ProgsHaveSiege\(\) != 0/SvEntsHw_DmMode() == hf().dm_siege/'
	'KILL|spectators tested against the PVS|s/\} else if spectator \{\n                invis_level = 2; \/\/ no vis or weaponsound\n            \} else if/} else if/'
	'KILL|PVS test inverted for players|s/\} else if !touches_pvs\(ent, pvs\) \{/} else if touches_pvs(ent, pvs) {/'
	'KILL|weapon sound for the unseen too|s/if invis_level == 1 \{/if invis_level >= 1 {/'
	'KILL|weapon sound as a byte|s/MSG_WriteShort\(msg, cvt_c\(wpn_sound\)\);\n            \}\n        \}/MSG_WriteByte(msg, cvt_c(wpn_sound));\n            }\n        }/'
	'KILL|heard players also sent|s/if invis_level > 0 \{\n            continue;/if invis_level > 1 {\n            continue;/'
	# the players: pflags
	'KILL|sv_playermodel[5] not compared|s/pm\.iter\(\)\.all\(/pm[..5].iter().all(/'
	'KILL|sv_playermodel[5] assumed 0|s/pm\.iter\(\)\.all\(\|&m\| modelindex != m as f32\)/pm[..5].iter().all(|\&m| modelindex != m as f32) \&\& modelindex != 0.0/'
	'KILL|playermodel reset per client|s/(        let mut pflags = h\.pf_msec \| h\.pf_command;\n)/$1        playermodel = false;\n/'
	'KILL|one velocity bit for all axes|s/pflags \|= h\.pf_velocity1 << i;/pflags |= h.pf_velocity1;/'
	'KILL|effects through a 32-bit int|s/let effects = cvt_c_long\(vf\(ent, h\.v_effects\)\);/let effects = cvt_c(vf(ent, h.v_effects)) as c_long;/'
	'KILL|PF_EFFECTS2 on seven bits|s/if effects & 0xff00 != 0 \{/if effects \& 0x7f00 != 0 {/'
	'KILL|siege skin 2 suppressed|s/siege\(\) && playermodel && skin == 1\.0/siege() \&\& playermodel \&\& skin == 2.0/'
	'KILL|siege skin without the player model|s/siege\(\) && playermodel && skin == 1\.0/siege() \&\& skin == 1.0/'
	'KILL|PF_DEAD at below 0|s/if health <= 0\.0 \{\n            pflags \|= h\.pf_dead;/if health < 0.0 {\n            pflags |= h.pf_dead;/'
	'KILL|PF_CROUCH inverted|s/if vf\(ent, w\.v_hull\) == h\.hull_crouch as f32/if vf(ent, w.v_hull) != h.hull_crouch as f32/'
	'KILL|spectators lose PF_VELOCITY3|s/pflags &= h\.pf_velocity1 \| h\.pf_velocity2 \| h\.pf_velocity3;/pflags \&= h.pf_velocity1 | h.pf_velocity2;/'
	'KILL|self keeps PF_MSEC|s/pflags &= !\(h\.pf_msec \| h\.pf_command\);/pflags \&= !h.pf_command;/'
	'KILL|the self test inverted|s/\} else if ent == clent \{/} else if ent != clent {/'
	'KILL|PF_SCALE at scale 1|s/if scale != 0\.0 && scale as f64 != 1\.0 \{/if scale != 0.0 {/'
	# the players: the record
	'KILL|pflags before the player number|s/MSG_WriteByte\(msg, h\.msg_playerinfo\);\n        MSG_WriteByte\(msg, j\);\n        MSG_WriteShort\(msg, pflags\);/MSG_WriteByte(msg, h.msg_playerinfo);\n        MSG_WriteShort(msg, pflags);\n        MSG_WriteByte(msg, j);/'
	'KILL|the frame as a short|s/MSG_WriteByte\(msg, cvt_c\(vf\(ent, h\.v_frame\)\)\);/MSG_WriteShort(msg, cvt_c(vf(ent, h.v_frame)));/'
	'KILL|msec clamped at 256|s/if msec > 255 \{\n                msec = 255;/if msec > 256 {\n                msec = 256;/'
	'KILL|msec in float|s/cvt_c_f64\(1000\.0 \* \(World_SvTime\(\) - localtime\)\)/cvt_c((1000.0 * (World_SvTime() - localtime)) as f32)/'
	'KILL|the corpse keeps its yaw|s/\n                cmd\.angles\[1\] = vf3\(ent, w\.v_angles, 1\);\n/\n/'
	'KILL|the corpse loses its roll too|s/(                cmd\.angles\[0\] = 0\.0;\n)/$1                cmd.angles[2] = 0.0;\n/'
	'KILL|buttons sent|s/\n            cmd\.buttons = 0; \/\/ never send buttons\n/\n/'
	'KILL|the long usercmd|s/MSG_WriteUsercmd\(msg, &cmd, 0\);/MSG_WriteUsercmd(msg, \&cmd, 1);/'
	'KILL|velocity as a coord|s/MSG_WriteShort\(msg, cvt_c\(vf3\(ent, h\.v_velocity, i\)\)\);/MSG_WriteCoord(msg, vf3(ent, h.v_velocity, i));/'
	'KILL|modelindex as a byte|s/MSG_WriteShort\(msg, cvt_c\(modelindex\)\);/MSG_WriteByte(msg, cvt_c(modelindex));/'
	'KILL|effects2 unshifted|s/\(\(effects & 0xff00\) >> 8\) as c_int/(effects \& 0xff00) as c_int/'
	'KILL|player abslight by 255|s/MSG_WriteByte\(msg, cvt_c_f64\(abslight as f64 \* 100\.0\) & 255\);/MSG_WriteByte(msg, cvt_c_f64(abslight as f64 * 255.0) \& 255);/'
	'KILL|player scale in float|s/MSG_WriteByte\(msg, cvt_c_f64\(scale as f64 \* 100\.0\) & 255\);/MSG_WriteByte(msg, cvt_c(scale * 100.0) \& 255);/'
	'KILL|sound before abslight|s/(        if pflags & h\.pf_abslight != 0 \{\n.*?\n        \}\n)(        if pflags & h\.pf_sound != 0 \{\n.*?\n        \}\n)/$2$1/s'
	# the entity frame
	'KILL|the frame of the delta sequence|s/let sequence = \*client\.add\(h\.client_incoming_sequence\)/let sequence = *client.add(h.client_delta_sequence)/'
	'KILL|the eye without view_ofs|s/vf3\(clent, w\.v_origin, i\) \+ vf3\(clent, w\.v_view_ofs, i\)/vf3(clent, w.v_origin, i)/'
	'KILL|players after the entities|s/\n    \/\/ send over the players in the PVS\n    write_players_to_client\(client, clent, pvs, msg\);\n/\n/; s/(\n    \/\/ now add the specialized nail update\n)/\n    write_players_to_client(client, clent, pvs, msg);$1/'
	'KILL|num_entities not reset|s/\n    \(\*pack\)\.num_entities = 0;\n/\n/'
	'KILL|packed lists not cleared|s/\n    SV_ClearPackedEntities\(\);\n/\n/'
	'KILL|the loop from MAX_CLIENTS|s/let mut e = h\.max_clients \+ 1;/let mut e = h.max_clients;/'
	'KILL|EDICT_NUM only when the loop runs|s/let mut ent = EDICT_NUM\(e\);/let mut ent = if e < SvEntsHw_NumEdicts() { EDICT_NUM(e) } else { core::ptr::null_mut() };/'
	'KILL|EDICT_NUM per step, not NEXT_EDICT|s/ent = ent\.wrapping_offset\(edict_size\);/ent = EDICT_NUM(e);/'
	'KILL|modelindex 0 kept|s/if modelindex == 0\.0 \|\| \*PR_GetString/if *PR_GetString/'
	'KILL|empty model names kept|s/ \|\| \*PR_GetString\(\*ent\.add\(w\.edict_v \+ h\.v_model\)\.cast::<c_int>\(\)\) == 0//'
	'KILL|EF_NODRAW entities kept|s/if cvt_c\(vf\(ent, h\.v_effects\)\) & h\.ef_nodraw != 0 \{\n        return;/if false {\n        return;/'
	'KILL|entities outside the PVS kept|s/if !touches_pvs\(ent, pvs\) \{\n        return; \/\/ not visible/if false {\n        return; \/\/ not visible/'
	'KILL|packed models also in the frame|s/add_packed\(model, ent\);\n        return; \/\/ added to the special update list/add_packed(model, ent);\n        if n == h.max_packet_entities { return; }/'
	'KILL|the frame full at 63|s/if n == h\.max_packet_entities && packed/if n == h.max_packet_entities - 1 \&\& packed/'
	'KILL|state.number one up|s/state\.number = e;/state.number = e + 1;/'
	'KILL|state.flags not cleared|s/\n    state\.flags = 0;\n/\n/'
	'KILL|origin from angles|s/state\.origin\[i\] = vf3\(ent, w\.v_origin, i\);/state.origin[i] = vf3(ent, w.v_angles, i);/'
	'KILL|colormap from skin|s/state\.colormap = cvt_c\(vf\(ent, h\.v_colormap\)\);/state.colormap = cvt_c(vf(ent, h.v_skin));/'
	'KILL|entity scale in float|s/state\.scale = cvt_c_f64\(vf\(ent, h\.v_scale\) as f64 \* 100\.0\) & 255;/state.scale = cvt_c(vf(ent, h.v_scale) * 100.0) \& 255;/'
	'KILL|entity abslight by 100|s/state\.abslight = cvt_c_f64\(vf\(ent, h\.v_abslight\) as f64 \* 255\.0\) & 255;/state.abslight = cvt_c_f64(vf(ent, h.v_abslight) as f64 * 100.0) \& 255;/'
	'KILL|alpha field 0 ignored|s/state\.alpha = if ofs >= 0 \{/state.alpha = if ofs > 0 {/'
	'KILL|alpha offset in bytes|s/wrapping_offset\(ofs\.wrapping_mul\(4\) as isize\)/wrapping_offset(ofs as isize)/'
	'KILL|alpha rounded down|s/cvt_c_f64\(c as f64 \+ 0\.5\)/cvt_c_f64(c as f64)/'
	'KILL|alpha clamped at 254|s/\} else if x > 255\.0 \{\n        255\.0/} else if x > 254.0 {\n        254.0/'
	'KILL|alpha -0.0 encoded|s/fn entalpha_encode\(default: c_int, a: f32\) -> u8 \{\n    if a == 0\.0 \{/fn entalpha_encode(default: c_int, a: f32) -> u8 {\n    if a.to_bits() == 0 {/'
	'KILL|entity sound cleared|s/state\.wpn_sound = cvt_c\(vf\(ent, h\.v_wpn_sound\)\);/state.wpn_sound = 0;/'
	'KILL|packed before the packet entities|s/    SV_EmitPacketEntities\(client, pack, msg\);\n(.*?)    SV_EmitPackedEntities\(msg\);\n/    SV_EmitPackedEntities(msg);\n$1    SV_EmitPacketEntities(client, pack, msg);\n/s'
	# the PVS test
	'PVS|leaf bits high first|s/& \(1 << \(l & 7\)\) != 0/\& (0x80 >> (l \& 7)) != 0/'
	'PVS|a negative leaf count invisible|s/    i != n\n\}/    i < n\n}/'
)

# select by 1-based index, or all
if [ $# -gt 0 ]; then
	sel=("$@")
else
	sel=()
	for i in "${!mutants[@]}"; do sel+=("$((i + 1))"); done
fi

lib="$work/target/release/libengine_rs.a"
killed=0 bad=0
for n in "${sel[@]}"; do
	m="${mutants[$((n - 1))]}"
	kind="${m%%|*}"; rest="${m#*|}"
	name="${rest%%|*}"; sub="${rest#*|}"
	restore
	src=$host
	if [ "$kind" = PVS ]; then src=$visibility; kind=KILL; fi
	orig="$work/${src##*/}"
	perl -0pe "$sub" "$orig" >"$src"
	if cmp -s "$src" "$orig"; then
		echo "BROKEN MUTANT #$n (no change): $name" >&2
		exit 2
	fi
	first=$(cmp "$src" "$orig" | sed -n 's/.* line \([0-9]*\)$/\1/p' || true)
	if [ "$src" = "$host" ] && [ -n "$first" ] && [ "$first" -lt "$g4_start" ]; then
		echo "BROKEN MUTANT #$n (changes line $first, before the G4 section at $g4_start): $name" >&2
		exit 2
	fi
	if ! cargo build --release --offline --manifest-path "$crate/Cargo.toml" \
		--target-dir "$work/target" --features sv_ents_hw,world_trace_hw >"$work/build.log" 2>&1; then
		cat "$work/build.log" >&2
		echo "BROKEN MUTANT #$n (does not compile): $name" >&2
		exit 2
	fi
	rc=0
	HARNESS_SKIP_COVERAGE=1 RUST_LIB="$lib" OUT="$work/run" \
		bash "$here/run_g4_harness.sh" >"$work/run.log" 2>&1 || rc=$?
	if grep -q '^MISMATCH' "$work/run.log"; then
		verdict=killed
		why=$(grep -m1 '^MISMATCH' "$work/run.log")
	elif [ "$rc" -ne 0 ]; then
		verdict=other
		why=$(grep -m1 -E 'FAIL|error|harness bug' "$work/run.log" || tail -1 "$work/run.log")
	else
		verdict=survived
		why=""
	fi
	case "$kind:$verdict" in
	KILL:killed) killed=$((killed + 1)); echo "killed     #$n: $name -- $why" ;;
	CONTROL:survived) echo "control    #$n: $name (survives)" ;;
	*) bad=$((bad + 1)); echo "UNEXPECTED #$n [$kind]: $name -- $verdict ${why}" ;;
	esac
done
echo "mutants: ${#sel[@]} run, $killed killed, $bad unexpected"
[ "$bad" -eq 0 ] || { echo "FAIL: $bad mutant(s) did not behave as declared" >&2; exit 1; }
echo "PASS"
