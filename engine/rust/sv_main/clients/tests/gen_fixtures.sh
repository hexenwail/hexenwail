#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

check=0
if [[ $1 == --check ]]; then check=1; shift; fi
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
# shellcheck source=engine/rust/sv_main/clients/tests/target.sh
. "$(dirname "${BASH_SOURCE[0]}")/target.sh"

# Match the original callers, not the implementation being recorded.
dependency=sv_main_sound
if [[ $part == datagram ]]; then dependency=sv_main_ents; fi
cargo build --release --offline --manifest-path "$rust/Cargo.toml" \
	--target-dir "$dir/deps" --features "$dependency"
archive="$dir/deps/release/libengine_rs.a"
flags+=(-DORACLE)
cc "${flags[@]}" -O2 -g -c "$here/$part.c" -o "$dir/cases.o"
original="$legacy/$fixture"
rename=()
case $part in
	ents) names=(SV_AddToFatPVS SV_FatPVS SV_EntityUpdateSize SV_EntityPriority
		SV_PrepareClientEntities SV_CleanupEnts fatbytes fatpvs) ;;
	connect) names=(SV_ProtocolName SV_SendServerinfo SV_ConnectClient SV_CheckForNewClients
		SV_ModelIndex SV_SignonBufferCount SV_SignonBufferSize SV_ReserveSignonSpace
		SV_SendSignonBuffer SV_CreateBaseline SV_SendReconnect) ;;
	datagram) names=() ;; # preserve the two function-local statics
esac
if [[ $part != datagram ]]; then
	rename+=("-DSV_FIXTURE=\"$original\"")
	original="$legacy/c_ref_$part.c"
	for name in "${names[@]}"; do rename+=("-D$name=c_$name"); done
fi

capture() {
	local mode=$1; shift
	cc "${flags[@]}" "${rename[@]}" "$@" -g -c "$original" -o "$dir/$mode.o"
	cc "$@" -o "$dir/$mode" "$dir/cases.o" "$dir/$mode.o" "$dir/world.o" "$dir/main.o" \
		"$archive" -lm -Wl,--gc-sections
	timeout -k 10 "$limit" "$dir/$mode" >"$dir/$mode.txt"
}

capture opt -O2
capture cov -O0 --coverage
diff -u "$dir/opt.txt" "$dir/cov.txt"
(cd "$dir" && gcov -o . cov.o >/dev/null)
gcov_file="$dir/$fixture.gcov"
[[ -s $gcov_file ]] || { echo "FAIL: missing $gcov_file" >&2; exit 1; }
case $part in
ents)
	# One line no input reaches, exempt by position: the clamp
	# `NumToRemove = MAX_CLEAR_EDICTS_PER_MSG;' after the entity loop.  From
	# `restart:', which sets NumToRemove to 0, to the clamp, the only write to it
	# is the `NumToRemove++' inside `if (NumToRemove < MAX_CLEAR_EDICTS_PER_MSG)',
	# so it never exceeds 255 and the clamp's test is never true.  The C's own
	# comment calls the clamp a guard "so the two writes can never disagree".
	#
	# The proof is about exact text, so the text is pinned: the span from
	# `restart:' to the clamp, hashed.  An edit anywhere in it fails here until
	# someone re-reads the proof and re-pins the hash.
	anchor='		NumToRemove = MAX_CLEAR_EDICTS_PER_MSG;'
	mapfile -t at < <(grep -nxF -- "$anchor" "$legacy/$fixture" | cut -d: -f1)
	mapfile -t start_at < <(grep -nxF -- 'restart:' "$legacy/$fixture" | cut -d: -f1)
	if [ "${#at[@]}" -ne 1 ] || [ "${#start_at[@]}" -ne 1 ]; then
		echo "FAIL: the exemption anchors occur ${#at[@]}/${#start_at[@]} times in $fixture; expected 1/1" >&2
		exit 1
	fi
	span_sha=$(sed -n "${start_at[0]},${at[0]}p" "$legacy/$fixture" | sha256sum | cut -d' ' -f1)
	if [ "$span_sha" != 2493ea2e3bc595de1c52daa373a0a00dea6c751360dcaa1573de7937f37d9d36 ]; then
		echo "FAIL: the text between $fixture's restart: and the NumToRemove clamp changed (sha256 $span_sha); re-check the proof above and re-pin" >&2
		exit 1
	fi
	exempt=${at[0]}
	grep -qE "^ *#####: *${exempt}:" "$gcov_file" || {
		echo "FAIL: the exempt line $exempt of $fixture ran; the proof is wrong, drop the exemption" >&2
		exit 1
	}
	unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" | awk -F: -v a="$exempt" '{ if ($2 + 0 != a) print }' || true)
	if [ -n "$unrun" ]; then
		echo "FAIL: lines of $fixture the generator never ran:" >&2
		printf '%s\n' "$unrun" >&2
		exit 1
	fi
	lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
	echo "coverage: every executable line of $fixture ran ($lines), except the unreachable NumToRemove clamp"
	;;
datagram)
	# Exemptions: lines no input reaches, each proven and pinned.
	#
	# 1. INV_UpdateExItem's `if (inc)' true arms (two sites): the slice calls it
	#    only as INV_UpdateExItem(page, id, (int)cnt, false) -- fifteen call
	#    sites in SV_WriteClientdataToMessage, all with a literal false
	#    (verified by inspection; if the fixture gains a call site, re-check).
	# 2. SV_ClientInventoryPage's out-of-pages `return NULL': the backing is 32
	#    pages and the slice's ids are 1..15, so one page holds every id the
	#    slice ever creates; allocation from the backing cannot exhaust it.
	#    (The generator's own randomized pages are not the backing.)
	# 3. SV_ModelIndex's trailing `return i;': dead code.  The for loop exits
	#    iff i == MAX_MODELS or !sv.model_precache[i], which is exactly the
	#    `if' guarding the `return 0' above it, so the trailing return is
	#    unreachable.
	#
	# The pins are line numbers in $fixture; the anchor patterns are chosen to be
	# unique (indentation-sensitive), so an edit that moves them fails the count
	# check below until someone re-reads the proof and re-pins.
	exempt_lines=""
	mapfile -t at < <(grep -nF -- 'page->item_cnt[i] += inv_cnt;' "$legacy/$fixture" | cut -d: -f1)
	for ln in "${at[@]}"; do
		exempt_lines="$exempt_lines $ln"
	done
	# SV_ClientInventoryPage's out-of-pages `return NULL': the one at function
	# scope (a single tab); the `!sv.ex_inventory_pages' early return is
	# indented one more and does run, so it is not exempt.
	mapfile -t at < <(grep -n $'^\treturn NULL;$' "$legacy/$fixture" | cut -d: -f1)
	for ln in "${at[@]}"; do
		exempt_lines="$exempt_lines $ln"
	done
	# SV_ModelIndex's dead trailing `return i;': function scope, a single tab;
	# the found-match `return i' inside the loop is indented one more and runs.
	mapfile -t at < <(grep -n $'^\treturn i;$' "$legacy/$fixture" | cut -d: -f1)
	for ln in "${at[@]}"; do
		exempt_lines="$exempt_lines $ln"
	done
	# The += line occurs twice (found-slot and new-slot arms); each return once.
	[ "$(echo "$exempt_lines" | wc -w)" -eq 4 ] || {
		echo "FAIL: exemption anchors moved in $fixture (found:$exempt_lines); re-check the proofs" >&2
		exit 1
	}
	for ln in $exempt_lines; do
		grep -qE "^ *#####: *${ln}:" "$gcov_file" || {
			echo "FAIL: exempt line $ln of $fixture ran; the proof is wrong, drop the exemption" >&2
			exit 1
		}
	done
	unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" | awk -F: '{ print $2 + 0 }' | while read -r ln; do
		case " $exempt_lines " in *" $ln "*) ;; *) echo "$ln" ;; esac
	done || true)
	if [ -n "$unrun" ]; then
		echo "FAIL: lines of $fixture the generator never ran:" >&2
		printf '%s\n' "$unrun" >&2
		exit 1
	fi
	lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
	echo "coverage: every executable line of $fixture ran ($lines), except the 4 pinned exemptions"
	;;
connect)
	unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" || true)
	# Exemption, proven and pinned: SV_ModelIndex's trailing `return i;` is
	# unreachable dead code. The `for (i = 0; i < MAX_MODELS &&
	# sv.model_precache[i]; i++)` loop exits only with i == MAX_MODELS or
	# sv.model_precache[i] == NULL, and the `if (i == MAX_MODELS ||
	# !sv.model_precache[i])` immediately after catches both arms (Con_Printf,
	# return 0).
	#
	# The pin is the line number of the second `return i;` in $fixture; the
	# anchor count is checked so an edit fails here until the proof is re-read.
	mapfile -t _ri < <(grep -nF 'return i;' "$legacy/$fixture" | cut -d: -f1)
	[ "${#_ri[@]}" -eq 2 ] && [ "${_ri[1]}" = "310" ] || {
		echo "FAIL: exemption anchor moved in $fixture (found:${_ri[*]}); re-check the proof" >&2
		exit 1
	}
	grep -qE '^ *#####: *310:' "$gcov_file" || { echo "FAIL: exempt line 310 ran" >&2; exit 1; }
	unrun=$(printf '%s\n' "$unrun" | grep -vE '^ *#####: *310:' || true)
	if [ -n "$unrun" ]; then
		echo "FAIL: lines of $fixture the generator never ran:" >&2
		printf '%s\n' "$unrun" >&2
		exit 1
	fi
	lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
	echo "coverage: every executable line of $fixture ran ($lines), except the unreachable trailing return"
	;;
esac

file="$here/fixtures/$part.txt"
if ((check)); then
	diff -u "$file" "$dir/opt.txt"
else
	mkdir -p "$here/fixtures"
	cp "$dir/opt.txt" "$file"
fi
