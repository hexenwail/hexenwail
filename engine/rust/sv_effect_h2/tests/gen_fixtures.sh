#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
if [[ -z ${OUT:-} ]]; then
    OUT=$(mktemp -d)
    trap 'rm -rf "$OUT"' EXIT
fi
export OUT
LIMIT=${HARNESS_TIMEOUT:-$([ -n "${CI:-}" ] && echo 600 || echo 900)}
case ${1:-} in ''|--check) ;; *) echo "usage: $0 [--check]" >&2; exit 2 ;; esac
# Same message encoders as the engine and old control, never Rust effects.
cargo build --quiet --offline --release --manifest-path "$here/../../Cargo.toml" \
    --target-dir "$OUT/support" --features msg_io,sizebuf
run() {
    local kind=$1
    if [[ $kind == cov ]]; then rm -f "$OUT/cov/original.gcda"; fi
    bash "$here/build.sh" "$kind"
    timeout -k 10 "$LIMIT" "$OUT/$kind/effects" | tee "$OUT/$kind.log"
    grep '^block ' "$OUT/$kind.log" > "$OUT/$kind.txt"
}
run opt
if [[ -z ${HARNESS_SKIP_COVERAGE:-} ]]; then
    HARNESS_FASTMATH=0 HARNESS_SKIP_BENCH=1 run cov
    diff -u "$OUT/opt.txt" "$OUT/cov.txt"
    (cd "$OUT/cov" && gcov -o . original.o >/dev/null 2>&1) || true
    gcov_file=$OUT/cov/original.c.gcov
    [ -f "$gcov_file" ] || { echo "FAIL: gcov produced no original.c.gcov" >&2; ls "$OUT/cov" >&2; exit 1; }
    # The one exemption: SV_SendEffect's second `default:` and its PR_RunError,
    # the second of the file's three "bad type" PR_RunErrors.  The first switch
    # accepts exactly the types the second handles, PR_RunError does not return,
    # and the type cannot change between the two, so no input reaches it (dead
    # in the C too; sv_effect_h2.rs keeps the arm).
    dead=$(awk '/PR_RunError \("%s: bad type", __thisfunc__\);/ { if (++n == 2) { print NR; exit } }' "$here/original.c")
    send_end=$(grep -n '^void SV_UpdateEffects (sizebuf_t \*sb)$' "$here/original.c" | cut -d: -f1)
    first_ce=$(awk '/MSG_WriteByte \(sb, sv.Effects\[idx\].type\);/ { print NR; exit }' "$here/original.c")
    if [ -z "$dead" ] || [ -z "$send_end" ] || [ -z "$first_ce" ] ||
    	[ "$dead" -le "$first_ce" ] || [ "$dead" -ge "$send_end" ] ||
    	! sed -n "$((dead - 1))p" "$here/original.c" | grep -qx $'\t\tdefault:'; then
    	echo "FAIL: the exempt lines of original.c moved" >&2
    	exit 1
    fi
    unrun=$(grep -E '^ *(#####|=====):' "$gcov_file" | grep -vE "^ *#####: *($((dead - 1))|$dead):" || true)
    if [ -n "$unrun" ]; then
    	echo "FAIL: lines of original.c the harness never ran:" >&2
    	printf '%s\n' "$unrun" >&2
    	exit 1
    fi
    lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov_file" || true)
    echo "coverage: every executable line of original.c ran ($lines) but the dead lines $((dead - 1))-$dead"
fi
fixture=$here/fixtures/effects.txt
if [[ ${1:-} == --check ]]; then
    diff -u "$fixture" "$OUT/opt.txt"
else
    mkdir -p "$here/fixtures"
    cp "$OUT/opt.txt" "$fixture"
fi
