#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
here=$(cd "$here/../../tests" && pwd)
rust_root=$(cd "$here/../.." && pwd)
engine=$(cd "$rust_root/.." && pwd)
root=$(cd "$engine/.." && pwd)
mode=$1
shift
mkdir -p "$OUT"
VARIANT=${VARIANT:-h2}
[[ $VARIANT == h2 ]]
libs=()
original=()
if [[ $mode == original ]]; then original=(-DORIGINAL); fi
if [[ $mode == replay ]]; then libs+=("${RUST_LIB:?}"); fi
CASES=${HARNESS_CASES:-}
INCS=(-I"$engine/hexen2" -I"$engine/h2shared" -I"$root/common" -I"$rust_root")
CDEFS=(-DSERVERONLY)
fixture=sv_main_init_h2.c

rename() { # prefix
	local s
	for s in SV_Init SV_Edicts SV_Protocol_f Sv_Edicts_f Max_Edicts_f; do
		printf -- '-D%s=%s%s ' "$s" "$1" "$s"
	done
}
# -Wno-comment: quakefs.h:175's "gfx/env/*_rt" inside a comment.
WARN=(-ffunction-sections -fdata-sections -Wall -Wno-unused-function -Wno-comment)
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 300 || echo 900)}

# COM_CheckParm, verbatim from common.c: from its signature to the end of the
# function.  The anchors are checked, so a move in common.c fails here rather
# than testing something else.
checkparm="$OUT/com_checkparm.c"
{
	echo '#include "quakedef.h"'
	awk '/^int COM_CheckParm \(const char \*parm\)$/ {p = 1} p {print} p && /^}$/ {exit}' \
		"$engine/h2shared/common.c"
} >"$checkparm"
grep -q '^int COM_CheckParm (const char \*parm)$' "$checkparm" &&
	[ "$(grep -c '^}$' "$checkparm")" -eq 1 ] || {
	echo "FAIL: could not extract COM_CheckParm from engine/h2shared/common.c" >&2
	exit 1
}

build() { # name cflags...
	local name=$1; shift
	mkdir -p "$OUT/$name"
	local ref=()
	if [[ $mode == original ]]; then ref=("$OUT/$name/c_ref.o"); fi
	if [[ $mode == original ]]; then
		# shellcheck disable=SC2046  # rename's words are meant to split
		cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "${original[@]}" "$@" $(rename c_) \
			-DSV_FIXTURE="\"$here/$fixture\"" \
			-c "$here/c_ref_init.c" -o "$OUT/$name/c_ref.o"
	fi
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "${original[@]}" -O2 -g -DCOM_CheckParm=real_COM_CheckParm \
		-c "$checkparm" -o "$OUT/$name/com_checkparm.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "${original[@]}" -O2 -g \
		-ffunction-sections -fdata-sections -c "$rust_root/sv_main_target.c" -o "$OUT/$name/sv_main_target.o"
	cc "${INCS[@]}" "${CDEFS[@]}" "${WARN[@]}" "${original[@]}" -O2 -g \
		-c "$here/init_harness.c" -o "$OUT/$name/init_harness.o"
	cc "$@" -o "$OUT/$name/init_harness" "$OUT/$name/init_harness.o" \
		"${ref[@]}" "$OUT/$name/com_checkparm.o" \
		"$OUT/$name/sv_main_target.o" \
		"${libs[@]}" -lm -Wl,--gc-sections
}

run() { # dir
	local status=0
	# shellcheck disable=SC2086  # CASES is one word or none
	(cd "$1" && TMPDIR="$1" timeout -k 10 "$LIMIT" ./init_harness $CASES) || status=$?
	if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
		echo "FAIL: the harness did not finish within ${LIMIT}s" >&2
	fi
	return "$status"
}

build opt -O2 -g
if [[ $mode == replay ]]; then exit 0; fi
run "$OUT/opt" >"$OUT/opt.log" 2>&1 || {
    tail -15 "$OUT/opt.log" >&2
    exit 1
}
grep '^record ' "$OUT/opt.log" >"$OUT/init.txt"
# Each way a call can end must have been compared, not merely be possible.
floor() { # kind column minimum
	local n
	n=$(awk -v k="$1" -v c="$2" '$1 == "outcomes:" && $2 == k {print $(c + 3)}' "$OUT/opt.log")
	[ -n "$n" ] && [ "$n" -ge "$3" ] || {
		echo "FAIL: outcome floor: $1 column $2 is ${n:-missing}, need >= $3" >&2
		exit 1
	}
}
for kind in init protocol maxedicts edicts_f edicts; do
	floor "$kind" 0 1000
done
floor init 1 100	# Sys_Error: a bad -protocol, or a bad default
floor init 2 100	# -protocol taken from the next word
floor init 3 100	# -protocol present but last, so ignored
floor init 4 100	# started normally
floor protocol 1 100	# shown
floor protocol 2 100	# set
floor protocol 3 100	# refused
floor protocol 4 100	# usage
floor maxedicts 1 100	# announced (a map is up)
floor maxedicts 2 100	# silent
floor edicts_f 1 100	# no map
floor edicts_f 2 100	# could not open
floor edicts_f 3 100	# written, with edicts
floor edicts_f 4 100	# written, world only (or fewer)
floor edicts 1 100	# EDICT_NUM's Host_Error past sv_max_edicts
floor edicts 2 100
floor edicts 3 100
floor edicts 4 100
build cov -O0 -g --coverage
run "$OUT/cov" >"$OUT/cov.log" 2>&1 || { tail -15 "$OUT/cov.log"; exit 1; }
grep '^record ' "$OUT/cov.log" >"$OUT/cov.txt"
cmp "$OUT/cov.txt" "$OUT/init.txt"
(cd "$OUT/cov" && gcov -o . c_ref.o >/dev/null 2>&1) || true
gcov_file="$OUT/cov/$fixture.gcov"
[ -f "$gcov_file" ] || { echo "FAIL: gcov produced no $fixture.gcov" >&2; ls "$OUT/cov" >&2; exit 1; }
unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" || true)
if [ -n "$unrun" ]; then
	echo "FAIL: lines of $fixture the harness never ran:" >&2
	printf '%s\n' "$unrun" >&2
	exit 1
fi
lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
echo "coverage: every executable line of $fixture ran ($lines)"
