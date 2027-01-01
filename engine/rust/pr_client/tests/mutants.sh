#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Before retirement: mutants.sh -- bash scripts/check-rust-pr-client.sh
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
ulimit -c 0
rust=$work/engine/rust
mkdir -p "$rust/src" "$rust/pr_client" "$work/scripts"
ln -s "$PWD/common" "$work/"
ln -s "$PWD"/engine/{h2shared,hexen2,hexenworld} "$work/engine/"
ln -s "$PWD"/engine/rust/*.h "$rust/"
cp engine/rust/{Cargo.toml,build.rs} "$rust/"
cp -r engine/rust/src/{lib.rs,c_cast.rs,cvar.rs,orientation.rs,packet_error.rs,pr_*,msg_io.rs,sizebuf.rs} "$rust/src/"
cp scripts/check-rust-pr-client.sh "$work/scripts/"
cp -r engine/rust/pr_client/tests "$rust/pr_client/"
orig=$PWD/engine/rust/src/pr_client.rs
if [[ ${1:-} == -- ]]; then
    shift
    run=("$@")
    failure='^(--- |.*(Aborted|Segmentation fault) .*[$]work/live)'
else
    cp engine/rust/pr_client/{Cargo.toml,build.rs} "$rust/pr_client/"
    run=(cargo test --offline --release --manifest-path engine/rust/pr_client/Cargo.toml)
    failure='^test (client_replay|entry_matrix) \.\.\. FAILED$'
fi
cd "$work"
"${run[@]}"
bad=0
mutant() {
    local status=0 copy=$rust/src/pr_client.rs
    sed "$2" "$orig" > "$copy"
    if cmp -s "$orig" "$copy"; then echo "invalid: $1" >&2; exit 2; fi
    "${run[@]}" > "$work/log" 2>&1 || status=$?
    if ((status == 0)); then
        echo "survived: $1"; bad=1
    elif ! grep -Eq "$failure" "$work/log"; then
        cat "$work/log" >&2; exit 2
    else
        echo "killed: $1"
    fi
}
mutant version 's/p.version, 6 | 7/p.version, 7/'
mutant fields 's/p.entity_fields < 0/p.entity_fields < -1/'
mutant globals 's/p.globals < reserved/p.globals < reserved - 1/'
mutant stride 's/p.entity_fields \* 4/p.entity_fields * 8/'
mutant builtin-entry 's/if f.first < 0/if f.first < -26/'
mutant duplicate 's/\*slot = i;/if *slot == 0 { *slot = i; }/'
mutant prefix 's/target.to_bytes_with_nul()/target.to_bytes()/'
mutant restore 's/function != 0 || (abort \&\& in_client != 0)/function != 0 || (abort \&\& in_client == 0)/'
mutant shutdown 's/event == SHUTDOWN/event == SCORES/'
mutant version-word 's/p\[6\] = version;/p[6] = version + 1.0;/'
mutant hud-size 's/p\[1\] = height/p[1] = width/'
mutant print-order 's/word(step as usize)/word((argc - step - 1) as usize)/'
mutant extension 's/pr_checkextension\.value } !=/pr_checkextension.value } ==/'
mutant substring 's/(length as usize)/(length.max(0) as usize)/'
mutant text-width 's/wrapping_mul(8)/wrapping_mul(7)/'
mutant subpic 's/args\[10\] \* h/args[10] * w/'
mutant alpha 's/args\[12\] >= 1.0/args[12] > 1.0/'
mutant palette 's/args\[6\] > 0.5/args[6] >= 0.5/'
mutant scissor 's/height as f32 - args\[3\]/height as f32 + args[3]/'
mutant raw-stat 's/if id == 330/if id == 331/'
mutant player 's/(), frags);/(), colors);/'
exit "$bad"
