#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
check=0
if [[ ${1:-} == --check ]]; then check=1; shift; fi
[[ $# == 1 ]] || { echo "usage: $0 [--check] i1|i2" >&2; exit 2; }
part=$1
# shellcheck source=engine/rust/sv_main_hw/master/tests/host.sh
source "$(dirname "$0")/host.sh"
original=$here/../../tests
fixture=sv_main_hw_$part.c
records=$here/fixtures/$part.txt

# Only the shared MSG, SZ and Info helpers; no sv_main_hw functions or data.
cargo build --release --offline --manifest-path "$rust_root/Cargo.toml" --target-dir "$OUT/helpers" \
	--features info_str,msg_io,sizebuf,strlcpy,strlcat
compile_host generate
reference=(-DSV_FIXTURE="\"$original/$fixture\"" -c "$original/c_ref_$part.c")
if [[ $part == i2 ]]; then
	cc "${flags[@]}" -O2 -DREF_PREFIX=c_ -DSV_FIXTURE="\"$original/sv_main_hw_i1.c\"" \
		-c "$original/c_ref_i1.c" -o "$OUT/initnet.o"
	objects+=("$OUT/initnet.o")
	reference+=(-DSV_InitNet=c_InitNet)
fi
cc "${flags[@]}" -O2 -ffast-math -DREF_PREFIX=f_ "${reference[@]}" -o "$OUT/fast.o"

run() {
	local dir=$OUT/$1; shift
	mkdir -p "$dir"
	cc "${flags[@]}" "$@" -DREF_PREFIX=c_ "${reference[@]}" -o "$dir/original.o"
	cc "$@" "${objects[@]}" "$dir/original.o" "$OUT/fast.o" "$OUT/helpers/release/libengine_rs.a" \
		"${link[@]}" -o "$dir/generate"
	timeout -k 10 "$MASTER_LIMIT" "$dir/generate" >"$dir/records"
}
run opt -O2
if ((check)); then diff -u "$records" "$OUT/opt/records"; fi
rm -f "$OUT/cov/original.gcda" "$OUT/cov/$fixture.gcov"
run cov -O0 -g --coverage
diff -u "$OUT/opt/records" "$OUT/cov/records"
(cd "$OUT/cov" && gcov original.o >/dev/null)
coverage=$OUT/cov/$fixture.gcov
if grep -E '^ *(#####|=====):' "$coverage"; then
	echo "FAIL: lines of $fixture never executed" >&2
	exit 1
fi
lines=$(grep -cE '^ *[0-9]+\*?:' "$coverage")
((lines > 0)) || { echo 'FAIL: no coverage' >&2; exit 1; }
echo "coverage: every executable line of $fixture ran ($lines), no exemptions"
if ((!check)); then
	mkdir -p "$here/fixtures"
	cp "$OUT/opt/records" "$records"
fi
