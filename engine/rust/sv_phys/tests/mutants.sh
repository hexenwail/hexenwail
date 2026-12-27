#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# An alternate command after -- must run the supplied RUST_LIB and produce
# MISMATCH on a parity failure. Compilation errors and timeouts are not kills.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/rust"
cp -r "$rust"/{src,Cargo.toml,build.rs} "$tmp/rust/"
ln -s "$rust/mathlib" "$tmp/rust/mathlib"
ln -s "$rust/../hexenworld" "$tmp/hexenworld"
if [[ ${1:-} == -- ]]; then shift; fi
command=("$@")
export VM_CALLBACKS=1 OUT="$tmp/out" RUST_LIB="$tmp/rust/target/release/libengine_rs.a"

run() {
    local name=$1 features=$PORT status=0
    [[ $VARIANT != hw ]] || features+=,world_trace_hw
    cargo build --offline --release --manifest-path "$tmp/rust/Cargo.toml" \
        --target-dir "$tmp/rust/target" --features "$features,vm_callbacks" || exit 2
    if ((${#command[@]})); then
        "${command[@]}" >"$tmp/log" 2>&1 || status=$?
    else
        # The gate separately audits the unmutated C. Invoke the exact replay
        # step here without rebuilding and re-running that unchanged reference.
        bash -c 'source "$1"; replay' _ "$here/replay.sh" >"$tmp/log" 2>&1 || status=$?
    fi
    if [[ $name == baseline && $status == 0 ]] && grep -qx 'RESULT: PASS' "$tmp/log"; then
        echo "$VARIANT $PORT baseline passed"
    elif [[ $name != baseline && $status == 1 ]] && grep -q 'MISMATCH' "$tmp/log"; then
        echo "$VARIANT $PORT $name killed: $(grep -m1 'MISMATCH' "$tmp/log")"
    else
        cat "$tmp/log" >&2
        echo "FAIL: $VARIANT $PORT $name unexpected result (status $status)" >&2
        exit 2
    fi
}

last=
while IFS=';' read -r VARIANT PORT name before after; do
    export VARIANT PORT
    if [[ $last != "$VARIANT/$PORT" ]]; then
        run baseline
        last="$VARIANT/$PORT"
    fi
    src="src/$PORT.rs"
    FROM=$before TO=$after perl -0777 -pe 's/\Q$ENV{FROM}\E/$ENV{TO}/g == 1 or die "mutant anchor changed\n"' \
        "$rust/$src" >"$tmp/rust/$src"
    run "$name"
    cp "$rust/$src" "$tmp/rust/$src"
done <<'MUTANTS'
h2;sv_phys;floor-flag;if *normal.add(2) > 0.0;if *normal.add(2) < 0.0
h2;sv_phys;fatal-message;Sys_Error(c"%s: !trace.ent";Sys_Error(c"%s: no hit"
h2;sv_phys;velocity-limit;if w > Phys_MaxVelocity();if w > 2.0 * Phys_MaxVelocity()
hw;sv_phys;reverse-gravity;*vz as f64 - (scale;*vz as f64 + (scale
hw;sv_phys;late-think;thinktime as f64 > World_SvTime() + Phys_HostFrametime();thinktime as f64 > World_SvTime()
h2;sv_phys_push;blocked-other;*World_GlobalOther() = edict_to_prog(check);*World_GlobalOther() = edict_to_prog(pusher)
h2;sv_phys_push;skip-nudge;elevators >= 2.0;elevators >= 4.0
hw;sv_phys_push;corpse-width;*mins.add(1) = 0.0;*mins.add(1) = 1.0
hw;sv_phys_push;reverse-yaw;*v(check, f.v_angles).add(YAW) += amove[YAW];*v(check, f.v_angles).add(YAW) -= amove[YAW]
MUTANTS
