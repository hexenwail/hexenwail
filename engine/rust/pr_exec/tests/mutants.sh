#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# The two VM fixture suites share a loaded-image host. Never mutate the checkout.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
root=$PWD
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
suite=${1:-exec}
case $suite in exec|boundary) ;; *) exit 2 ;; esac
mkdir -p "$work/engine/rust"
ln -s "$root"/{scripts,common} "$work/"
ln -s "$root"/engine/{hexen2,h2shared,hexenworld,tests} "$work/engine/"
cp -r engine/rust/{Cargo.toml,build.rs,src,pr_exec,pr_boundary} "$work/engine/rust/"
ln -s "$root"/engine/rust/*.{h,c,inc} "$root"/engine/rust/{pr_client,sv_main,sv_spawn_hw,sv_phys,host_tick,mathlib,hashindex} "$work/engine/rust/"
# The runner locates the source tree relative to itself, not through a symlink.
mkdir "$work/gates"
cp "scripts/check-rust-pr-$suite.sh" "$work/gates/run.sh"
cd "$work"
export VM_MUTATION=1
ulimit -c 0
run() { bash gates/run.sh; }
run
bad=0
mutant() {
    local name=$1 file=engine/rust/$2 status=0
    sed "$3" "$root/$file" >"$file"
    if cmp -s "$root/$file" "$file"; then echo "no change: $name"; exit 2; fi
    run >log 2>&1 || status=$?
    cp "$root/$file" "$file"
    if (( ! status )); then echo "survived: $name"; bad=1
    elif ! grep -Eq '^test (frozen|host_dispositions|branch_tests_bits_not_float_equality) \.\.\. FAILED$' log; then
        tail -18 log >&2; echo "invalid: $name" >&2; exit 2
    else echo "killed: $name"; fi
}
f=src/pr_exec/frames.rs
mutant profile "$f" 's/wrapping_add(steps - invocation.steps)/wrapping_add(steps - invocation.steps + 1)/'
mutant charge "$f" 's/self.statement = pc;/self.statement = pc + 1;/'
mutant bad-call "$f" 's/return Err((BAD_CALL, n));/return Err((BAD_CALL, n + 1));/'
mutant builtin-entry "$f" 's/fail(BUILTIN_ENTRY, first.wrapping_neg())/fail(BUILTIN_ENTRY, first.wrapping_neg() + 1)/'
if [[ $suite == boundary ]]; then
    mutant enter pr_boundary/tests/protocol.rs 's/frame(1)/frame(2)/'
    mutant drop pr_boundary/tests/protocol.rs 's/frame(-1)/frame(0)/'
    mutant think src/sv_phys.rs 's/thinktime <= 0.0/thinktime >= 0.0/'
    mutant cancel pr_boundary/tests/protocol.rs 's/^    Phys_TryRunThink(entity, alive)$/    1 - Phys_TryRunThink(entity, alive)/'
    exit "$bad"
fi
v=src/pr_exec.rs
mutant limit "$v" 's/STEP_LIMIT: i32 = 100_000/STEP_LIMIT: i32 = 99_999/'
mutant add "$v" 's/OP_ADD_F => arithmetic!(+)/OP_ADD_F => arithmetic!(-)/'
mutant sign "$v" 's/word!(a).to_bits() != 0/word!(a) != 0.0/'
mutant fused-jump "$v" 's/offset(next.b)/next.b as isize/'
mutant equal "$v" 's/OP_EQ_F => compare!(==)/OP_EQ_F => compare!(!=)/'
mutant vector "$v" 's/g\[b + i\] = g\[a + i\];/g[b + i] = g[a];/'
mutant handles "$v" 's/OP_EQ_E | OP_EQ_FNC => g\[c\] = truth(g\[a\].to_bits() ==/OP_EQ_E | OP_EQ_FNC => g[c] = truth(g[a].to_bits() !=/'
mutant logical "$v" 's/OP_AND => g\[c\] = truth(g\[a\] != 0.0/OP_AND => g[c] = truth(g[a] == 0.0/'
mutant depth "$f" 's/self.depth >= 64/self.depth >= 63/'
mutant locals "$f" 's/f.locals > 2048/f.locals >= 2048/'
mutant arg "$f" 's/self.argc >= 2/self.argc > 2/'
mutant random src/pr_exec/random.rs 's/OP_RANDV0 => unit()/OP_RANDV0 => -unit()/'
mutant array src/pr_exec/arrays.rs 's/index > max/index >= max/'
mutant bits src/pr_exec/arrays.rs 's/cvt_c(g\[a\]) \& cvt_c(g\[b\])/cvt_c(g[a]) | cvt_c(g[b])/'
mutant frame src/pr_exec/entities.rs 's/if up { 1.0 }/if up { 2.0 }/'
exit "$bad"
