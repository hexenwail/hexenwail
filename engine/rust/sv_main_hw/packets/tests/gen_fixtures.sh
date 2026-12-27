#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Re-derive each batch exclusively from the original IEEE C. The second
# engine-flag C copy and the coverage run never supply expected values.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../../.." && pwd)
check=0
if [[ ${1:-} == --check ]]; then check=1; shift; fi
part=${1:?expected h1, h2 or h3}
case $part in
	h1) features=info_str,msg_io,sizebuf,strlcpy ;;
	h2) features=strlcpy ;;
	# This slice calls SV_CalcPing and SVC_DirectConnect, just as hwsv does.
	h3) features=sv_main_hw ;;
	*) exit 2 ;;
esac
[[ ${VARIANT:-hw} == hw ]] || exit 2
OUT=$(mktemp -d)
export OUT
trap 'rm -rf "$OUT"' EXIT
fixture=$here/fixtures/$part.txt
limit=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 1200)}
if [[ -z ${RUST_LIB:-} ]]; then
	cargo build --release --offline --manifest-path "$rust/Cargo.toml" \
		--target-dir "$OUT/target" --features "$features"
	export RUST_LIB=$OUT/target/release/libengine_rs.a
fi
for mode in opt cov; do
	bash "$here/build.sh" "$part" "$mode"
	log=$OUT/$mode.log
	timeout -k 10 "$limit" "$OUT/$mode/driver" >"$log"
	grep '^engine flags:' "$log"
	case $part in
		h2) grep -q '^engine flags: .* in 0 of 200000 cases;' "$log" ;;
		h3) grep -q '^engine flags: .* of 200000 cases, 0 of them with every time finite and in range' "$log" ;;
	esac
	grep -q '^outcomes: cases=200000 ' "$log"
	grep -E '^(batch |outcomes:|whole svs |long groups:)' "$log" >"$OUT/$mode.txt"
done
diff -u "$OUT/opt.txt" "$OUT/cov.txt"
(cd "$OUT/cov" && gcov -o . "c_ref_$part.o" >/dev/null)
coverage=$OUT/cov/sv_main_hw_$part.c.gcov
lines=$(grep -cE '^ *[0-9]+\*?:' "$coverage")
if grep -E '^ *(#####|=====):' "$coverage"; then
	echo "FAIL: unexecuted lines in sv_main_hw_$part.c" >&2
	exit 1
fi
echo "coverage: every executable line of sv_main_hw_$part.c ran ($lines), no exemptions"
if ((check)); then
	diff -u "$fixture" "$OUT/opt.txt"
else
	mkdir -p "$here/fixtures"
	cp "$OUT/opt.txt" "$fixture"
fi
