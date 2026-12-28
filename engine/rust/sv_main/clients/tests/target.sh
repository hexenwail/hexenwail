#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Common h2ded target for the private oracle and production replay binaries.
set -euo pipefail
if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
	: "${RUST_LIB:?expected production archive}"
	mkdir -p "${OUT:?expected private output directory}"
	dir=$(mktemp -d "$OUT/clients.XXXXXXXX")
	trap 'rm -rf "$dir"' EXIT
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
legacy="$here/../../tests"
rust=$(cd "$here/../../.." && pwd)
part=${1:?expected ents, datagram or connect}
case $part in
	ents|connect) limit=${HARNESS_TIMEOUT:-600} ;;
	datagram) limit=${HARNESS_TIMEOUT:-900} ;;
	*) echo "invalid part: $part" >&2; exit 2 ;;
esac
[[ ${VARIANT:-h2} == h2 && ${VM_CALLBACKS:-0} == 0 ]] || exit 2
fixture=sv_main_${part}_h2.c
flags=(-DSERVERONLY -I"$rust/../hexen2" -I"$rust/../h2shared" -I"$rust/../../common"
	-I"$rust" -Wall -Wno-unused-function -ffunction-sections -fdata-sections)
cc "${flags[@]}" -O2 -g -c "$rust/world_target.c" -o "$dir/world.o"
cc "${flags[@]}" -O2 -g -c "$legacy/sv_main_target.c" -o "$dir/main.o"

# Sourced by gen_fixtures.sh for just the common target objects.
if [[ ${BASH_SOURCE[0]} != "$0" ]]; then return; fi

# Compile only the original shared callees. In particular, do not put
# SV_WriteClientdataToMessage's statics or any ported C body in the replay.
case $part in
datagram)
	awk '/^SV_ClearDatagram$/ { skip=1 }
	     /^SV_ModelIndex$/ { skip=0 }
	     !skip' "$legacy/$fixture" >"$dir/support.c" ;;
connect)
	{ echo '#include "quakedef.h"'; sed -n '/^const char \*SV_GetLevelname (/,$p' "$legacy/$fixture"; } >"$dir/support.c"
	cc "${flags[@]}" -O2 -g "$legacy/test_listen_branch.c" "$dir/main.o" \
		"$RUST_LIB" -lm -Wl,--gc-sections -o "$dir/listen"
	timeout -k 10 "$limit" "$dir/listen" ;;
esac
support=()
if [[ -f $dir/support.c ]]; then support=("$dir/support.c"); fi
cc "${flags[@]}" -O2 -g "$here/$part.c" "${support[@]}" "$dir/world.o" "$dir/main.o" \
	"$RUST_LIB" -lm -Wl,--gc-sections -o "$dir/driver"

# A private crate and target isolate simultaneous gate shards and mutations.
mkdir "$dir/tests"
cp "$here/../Cargo.toml" "$dir/"
cp "$here/replay.rs" "$dir/tests/"
export CLIENT_PART="$part" CLIENT_DRIVER="$dir/driver" LIMIT="$limit"
export CLIENT_FIXTURE="$here/fixtures/$part.txt"
cargo test --release --offline --manifest-path "$dir/Cargo.toml" --target-dir "$dir/target" \
	--test replay -- --show-output | tee "$dir/results"
for test in frozen_clients client_properties; do
	grep -Fxq "test $test ... ok" "$dir/results"
done
grep -Eq "^sv_main_$part replay: PASS \([0-9]+ cases\)$" "$dir/results"
