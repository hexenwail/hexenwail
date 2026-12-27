#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${RUST_LIB:?set RUST_LIB to the net_main_h2 release archive}"
if [[ -z ${OUT:-} ]]; then
    OUT=$(mktemp -d)
    trap 'rm -rf "$OUT"' EXIT
fi
args=(--release --offline --manifest-path "$here/../Cargo.toml" --test replay --target-dir "$OUT/target")
case ${VARIANT:-} in
    client) ;;
    h2ded) args+=(--features h2ded_target) ;;
    *) echo 'set VARIANT=client or h2ded' >&2; exit 2 ;;
esac
export OUT VARIANT RUST_LIB
bash "$here/gen_fixtures.sh" --check
bin=$OUT/$VARIANT
bash "$here/driver.sh" archive "$VARIANT" "$bin" >"$bin/actual.txt"
diff -u "$here/fixtures/$VARIANT.txt" "$bin/actual.txt"

# Only CPU ticks cross providers. No live C results are inputs to the replay.
c=$(timeout 30 "$bin/generate" --timed)
rust=$(timeout 30 "$bin/archive" --timed)
awk -v r="$rust" -v c="$c" 'BEGIN { printf "H2 socket/poll CPU: %.2fx C (limit 2x)\n", r/c }'
(( c > 0 && rust > 0 && rust <= 2*c ))

cargo test "${args[@]}" | tee "$bin/tests.log"
for test in socket_and_poll_records live_connection_limits deadline_grid; do
    grep -Fxq "test $test ... ok" "$bin/tests.log"
done
