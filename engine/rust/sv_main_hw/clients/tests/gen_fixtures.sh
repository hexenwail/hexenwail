#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# gen_fixtures.sh [--check] h4a|h4b|h4c
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
check=0
if [[ ${1:-} == --check ]]; then check=1; shift; fi
part=$1
case $part in
    h4a) callbacks=0 ;;
    h4b|h4c) callbacks=1 ;;
    *) exit 2 ;;
esac
export VM_CALLBACKS=${VM_CALLBACKS:-$callbacks}
records=$here/fixtures/$part.txt
if [[ -n ${OUT:-} ]]; then mkdir -p "$OUT"; fi
OUT=$(mktemp -d "${OUT:-${TMPDIR:-/tmp}}/hw-oracle.XXXXXXXX")
export OUT
trap 'rm -rf "$OUT"' EXIT
if [[ -z ${RUST_LIB:-} ]]; then
    features=sv_main_hw
    if [[ $VM_CALLBACKS == 1 ]]; then features+=,vm_callbacks; fi
    cargo build --release --offline --manifest-path "$here/../../../Cargo.toml" \
        --target-dir "$OUT/target" --features "$features"
    export RUST_LIB=$OUT/target/release/libengine_rs.a
fi
for mode in opt cov; do
    bash "$here/build.sh" "$part" "$mode"
    dir=$OUT/$part-$mode
    timeout -k 10 "${HARNESS_TIMEOUT:-$([[ -n ${CI:-} ]] && echo 600 || echo 1200)}" \
        "$dir/probe" >"$OUT/$mode.txt"
    if [[ $(wc -l <"$OUT/$mode.txt") != 800 ]] || ! grep -Eq '^batch 200000 [0-9a-f]{16}$' "$OUT/$mode.txt"; then
        echo "FAIL: incomplete $part oracle" >&2
        exit 1
    fi
done
diff -u "$OUT/opt.txt" "$OUT/cov.txt"
(cd "$dir" && gcov -o . "c_ref_$part.o" >/dev/null)
fixture=sv_main_hw_$part.c
gcov=$dir/$fixture.gcov
if grep -E '^ *(#####|=====):' "$gcov"; then
    echo "FAIL: unexecuted lines in $fixture" >&2
    exit 1
fi
lines=$(grep -cE '^ *[0-9]+\*?:' "$gcov")
echo "coverage: every executable line of $fixture ran ($lines), no exemptions"
if ((check)); then
    diff -u "$records" "$OUT/opt.txt"
else
    mkdir -p "$here/fixtures"
    cp "$OUT/opt.txt" "$records"
fi
