#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run from a private tree. -- COMMAND selects another runner; it must return
# 1 for a behavioral failure and 2 for a broken build/harness.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
root=$PWD
port=engine/rust/pr_image
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
ulimit -c 0
export CARGO_TARGET_DIR="$work/target"
mkdir -p "$work/$port"
cp -R engine/rust/{Cargo.toml,build.rs,src} "$work/engine/rust/"
ln -s "$root/common" "$work/common"
for dir in h2shared hexen2 hexenworld; do ln -s "$root/engine/$dir" "$work/engine/$dir"; done
replay() {
    cargo test --offline --release --manifest-path "$port/Cargo.toml" --test replay --no-run || return 2
    local bin
    for bin in "$CARGO_TARGET_DIR"/release/deps/replay-*; do
        [[ -x $bin ]] || continue
        timeout 30 "$bin" || return 1
        return 0
    done
    return 2
}
if [[ ${1:-} == -- ]]; then
    shift
    ln -s "$root/engine/rust/pr_exec" "$work/engine/rust/pr_exec"
    ln -s "$root/scripts" "$work/scripts"
    run=("$@")
else
    cp -R "$port/tests" "$port/Cargo.toml" "$port/build.rs" "$work/$port/"
    mkdir -p "$work/engine/rust/tests"
    cp engine/rust/tests/shared_abi.rs "$work/engine/rust/tests/"
    run=(replay)
fi
cd "$work"
"${run[@]}" >log 2>&1 || { cat log; exit 2; }
count=0
survived=0
while IFS='@' read -r component name before after; do
    file=engine/rust/src/pr_$component.rs
    BEFORE=$before AFTER=$after perl -0pe '
        s/\Q$ENV{BEFORE}\E/$ENV{AFTER}/g == 1 or die "mutant anchor not unique\n";
    ' "$root/$file" >"$file"
    status=0
    "${run[@]}" >log 2>&1 || status=$?
    cp "$root/$file" "$file"
    case $status in
        0) echo "SURVIVED: $name"; survived=$((survived+1)) ;;
        1) echo "killed: $name ($(grep -m1 -E 'panicked at|validation case|crossover mismatch|^[0-9]+: ' log | cut -c1-140 || true))" ;;
        *) cat log; echo "BROKEN: $name" >&2; exit 2 ;;
    esac
    count=$((count+1))
done <<'MUTANTS'
image@definition sign@ofs: u16::from_le(p.add(2).cast::<u16>().read_unaligned()).into()@ofs: u16::from_le(p.add(2).cast::<u16>().read_unaligned()) as i16 as i32
image@name truncation@name: i32::from_le(p.add(4).cast::<i32>().read_unaligned())@name: i32::from_le(p.add(4).cast::<i32>().read_unaligned()) & 65535
image@statement sign@a: a.into(), b: b.into()@a: a as i16 as i32, b: b.into()
image@statement order@b: b.into(), c: c.into()@b: c.into(), c: b.into()
image@save short@field.live, saved, field.bytes@field.live, saved, field.bytes - 1
image@restore omission@saved, field.live, field.bytes@saved, field.live, 0
image@precache ceiling@first > -builtins@first >= -builtins
image@precache store@OP_STORE_S | OP_STORE_V@OP_STORE_S
animation@degrees rounding@crate::angles::radians(angle)@angle as f64 * core::f64::consts::PI * 2.0 / 360.0
animation@HW direction@if hw != 0 && !back@if hw == 0 && !back
animation@last status@if *frame == end { 2.0 }@if *frame == end { 1.0 }
animation@weapon wrap@return 2.0; // wrapped@return 1.0; // wrapped
animation@negative clamp@if *v > r { *v = r; }@else if *v > r { *v = r; }
animation@draw order@random[i]@random[2-i]
animation@basis axis@up[i]], scale)@up[i]], [scale[0], scale[1], scale[1]])
animation@slope sign@dot(new, right) < 0.0@dot(new, right) > 0.0
animation@sample slash@ | b'/'@
animation@entry case@name.eq_ignore_ascii_case(binding)@name == binding
MUTANTS
(( survived == 0 )) || { echo "FAIL: $survived of $count survived"; exit 1; }
echo "PASS: all $count mutants killed"
