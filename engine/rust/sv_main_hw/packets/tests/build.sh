#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build a process-isolated driver. Only an audit links either copy of the C.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
refs=$here/../../tests
rust=$(cd "$here/../../.." && pwd)
engine=$(dirname "$rust")
common=$engine/../common
part=${1:?expected h1, h2 or h3}
mode=${2:?expected opt, cov or replay}
out=${OUT:?}/$mode
mkdir -p "$out"
flags=(-I"$engine/hexenworld/server" -I"$engine/hexenworld/shared" -I"$engine/h2shared"
       -I"$common" -I"$rust" -DH2W -DSERVERONLY -Wall -Wno-unused-function -Wno-comment)
objects=()
link=(-lm '-Wl,--gc-sections')
case $part in
	h1|h3)
		if [[ ${3:-} != relink ]]; then
			cc -I"$common" -O2 -g -c "$common/qsnprint.c" -o "$out/qsnprint.o"
		fi
		objects+=("$out/qsnprint.o")
		link+=('-Wl,--wrap=q_snprintf') ;;
	h2) link+=('-Wl,--wrap=fclose') ;;
	*) exit 2 ;;
esac
case $mode in
	opt|cov)
		flags+=(-DORACLE)
		for prefix in c_ f_; do
			name=$out/${prefix}ref_$part.o
			defs=(-DREF_PREFIX="$prefix")
			if [[ $part == h1 ]]; then
				defs=()
				for sym in SV_CalcPing SV_FullClientUpdate SV_ExtractFromUserinfo; do
					defs+=("-D$sym=$prefix$sym")
				done
			fi
			opt=(-O2 -g)
			if [[ $prefix == f_ ]]; then
				opt=(-O2 -ffast-math)
			elif [[ $mode == cov ]]; then
				opt=(-O0 -g --coverage)
				link+=(--coverage)
			fi
			cc "${flags[@]}" "${opt[@]}" "${defs[@]}" -DSV_FIXTURE="\"$refs/sv_main_hw_$part.c\"" \
				-c "$refs/c_ref_$part.c" -o "$name"
			objects+=("$name")
		done ;;
	replay)
		if [[ $part == h3 && ${VM_CALLBACKS:-0} == 1 ]]; then flags+=(-DVM_CALLBACKS); fi ;;
	*) exit 2 ;;
esac
if [[ ${3:-} != relink ]]; then
	cc "${flags[@]}" -O2 -fdata-sections -g -c "$rust/sv_main_hw_target.c" -o "$out/target.o"
	cc "${flags[@]}" -O2 -g -c "$here/$part.c" -o "$out/driver.o"
fi
cc -o "$out/driver" "$out/driver.o" "$out/target.o" "${objects[@]}" "${RUST_LIB:?}" "${link[@]}"
