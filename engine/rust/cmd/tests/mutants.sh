#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# An optional -- command ... runs in the private engine/rust tree instead.
# It must return 2 on build/link failure. Never time-limit compilation.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
rust=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/engine/rust/cmd/tests"
ln -s "$rust"/../../{common,scripts} "$work/"
ln -s "$rust"/../{hexen2,hexenworld,h2shared} "$work/engine/"
cd "$work/engine/rust"
ln -s "$rust"/{vm_disposition.h,pr_boundary} .
cp -R "$rust"/{src,Cargo.toml,build.rs} .
cp -R "$here"/. cmd/tests/
export CARGO_TARGET_DIR="$work/target"
perl -0pe 's/\nconst _: \(\) = \{.*?\n\};\n//s' src/cmd.rs > original
cp original src/cmd.rs

replay() {
    cargo test --manifest-path cmd/Cargo.toml --release --offline --no-run || return 2
    local arm binary
    for arm in client nosound h2ded hwsv; do
        for binary in "$CARGO_TARGET_DIR"/release/deps/"$arm"-*; do
            [[ -x $binary ]] || continue
            timeout 60 "$binary" || return $?
            continue 2
        done
        return 2
    done
}

if [[ $# == 0 ]]; then
    cp -R "$here"/../{Cargo.toml,build.rs} cmd/
    run=(replay)
else
    [[ $1 == -- && $# -gt 1 ]] || { echo "usage: $0 [-- command ...]" >&2; exit 2; }
    shift
    run=("$@")
fi
"${run[@]}" >log 2>&1 || { cat log >&2; echo 'baseline failed' >&2; exit 2; }

mutants=(
    'wrong alias value offset|s/offset_of!\(CmdAliasC, value\)\n/offset_of!(CmdAliasC, value) + 1\n/'
    'short command buffer|s/64 \* 1024/16 * 1024/'
    'split quoted semicolon|s/ && !quoted//'
    'drop inserted text|s/    Cbuf_AddText\(text\);/    Cbuf_AddText(c"".as_ptr());/'
    'token clamp off by one|s/CMD_ARGC < MAX_ARGS as c_int/CMD_ARGC < MAX_ARGS as c_int - 1/'
    'wrong borrowed args|s/CMD_ARGS = t;/CMD_ARGS = text;/'
    'wrong parameter index|s/return i;\n        \}\n        i \+= 1;\n    \}\n\n    0/return i + 1;\n        }\n        i += 1;\n    }\n\n    0/'
    'allow registration after init|s/if host_initialized != 0/if false/'
    'wrong duplicate diagnostic|s/%s already defined\\n/%s exists\\n/'
    'ignore cvar collision|s/if \*Cvar_VariableString\(cmd_name\) != 0/if false/'
    'case sensitive dispatch|s/q_strcasecmp\(CMD_ARGV\[0\], \(\*cmd\).name\)/strcmp(CMD_ARGV[0], (*cmd).name)/'
    'wrong source|s/cmd_source = src;/cmd_source = SRC_CLIENT;/'
    'drop legacy entry|s/gl_ztrick/gl_unused/'
    'alias query diagnostic|s/No alias named/No such alias/'
    'wrong alias value|s/let mut i: c_int = 2;/let mut i: c_int = 3;/'
    'client lists on servers|s/if crate::CLIENT \{\n        Cmd_AddCommand/if true {\n        Cmd_AddCommand/'
    'HW null callback diagnostic|s/has NULL handler function/has no handler/'
    'forget built-in startup|s/if crate::CLIENT\n        && FS_FileExists/if false\n        && FS_FileExists/'
    'wrong retail view|s/viewsize 110/viewsize 100/'
    'wrong config migration version|s/bgm_cfgversion 0/bgm_cfgversion 1/'
    'ignore callback cancellation|s/crate::vm_callback::status\(Cmd_TryInvoke\(f\)\)\?;/let _ = Cmd_TryInvoke(f);/'
    'continue buffer after failure|s/unsafe \{ execute_string\(line.as_ptr\(\).cast\(\), SRC_COMMAND\) \}\?;/let _ = unsafe { execute_string(line.as_ptr().cast(), SRC_COMMAND) };/'
)
survived=0
for mutant in "${mutants[@]}"; do
    name=${mutant%%|*}
    perl -0pe "${mutant#*|}" original >src/cmd.rs
    if cmp -s original src/cmd.rs; then echo "BROKEN MUTANT (no change): $name" >&2; exit 2; fi
    rc=0
    "${run[@]}" >log 2>&1 || rc=$?
    case $rc in
        0) echo "SURVIVED: $name"; survived=$((survived + 1)) ;;
        1|101|124|134|139) echo "killed: $name (exit $rc)" ;;
        *) cat log >&2; echo "BROKEN MUTANT ($rc): $name" >&2; exit 2 ;;
    esac
done
[[ $survived == 0 ]] || { echo "FAIL: $survived mutant(s) survived" >&2; exit 1; }
echo "PASS: all ${#mutants[@]} mutants killed"
