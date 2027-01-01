#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run from a private tree. -- COMMAND selects another runner; it must return
# 1 for a behavioral failure and 2 for a broken build/harness.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
root=$PWD
port=engine/rust/pr_validate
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
validate@short header@filelen < HEADER_SIZE@filelen <= HEADER_SIZE
validate@v6 width@6 => (8, 8)@6 => (16, 12)
validate@string EOF@ || strings.end == len@
validate@termination@bytes[strings.end as usize - 1] != 0@bytes[strings.end as usize - 1] == 0
validate@alignment@lump.start & 3@lump.start & 1
validate@touching lumps@other.start < lump.end@other.start <= lump.end
validate@save flag@d.kind & !DEF_SAVEGLOBAL@d.kind
validate@def limit@i64::from(width) > i64::from(limit)@i64::from(width) >= i64::from(limit)
validate@builtin minimum@ || f.first == i32::MIN@
validate@parameter width@if width > 3@if width >= 3
validate@local span@f.locals.max(words)@f.locals.min(words)
exec@v6 jump@operand as i16 as i32@operand
validate@array header@if ofs < 1 || ofs >= globals@if ofs < 0 || ofs >= globals
validate@vector slack@tail_slack.min(2)@tail_slack.min(1)
validate@copy request@*needs_copy_tail = 1;@*needs_copy_tail = 0;
validate@copy reset@*needs_copy_tail = 0;@*needs_copy_tail = 1;
validate@fallthrough@last, DONE | RETURN | GOTO@last, DONE | RETURN | GOTO | 1
validate@switch role@[G, J, U], // SWITCH_F@[G, G, U], // SWITCH_F
validate@implicit CALL@CALL0..=CALL8) { 1 }@CALL0..=CALL8) { 3 }
validate@relocation span@dst <= base + words - width@dst < base + words - width
validate@bad offset@*invalid = ofs;@*invalid = i;
MUTANTS
(( survived == 0 )) || { echo "FAIL: $survived of $count survived"; exit 1; }
echo "PASS: all $count mutants killed"
