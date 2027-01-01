#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# -- COMMAND runs in an isolated engine/rust with the mutated module. Return
# 0 on success, 1 on test failure, 2 on a compile, link or setup error.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
QF_DEMO="${QF_DEMO:-$(nix build ../..#demodata --no-link --print-out-paths)/share/hexenwail}"
export QF_DEMO
export CARGO_TARGET_DIR="$work/target"
mkdir -p "$work/engine/rust"
cp -R src Cargo.toml build.rs "$work/engine/rust/"
ln -s "$PWD/hashindex" "$PWD"/*.c "$PWD"/*.h "$work/engine/rust/"
ln -s "$PWD/../../common" "$work/"
ln -s "$PWD"/../{h2shared,hexen2,hexenworld} "$work/engine/"
cp src/quakefs.rs "$work/original"

replay() {
    local arm bin
    for arm in client serveronly h2w; do
        cargo test --offline --release --manifest-path quakefs/Cargo.toml --features "$arm" \
            --no-run --message-format=json >"$work/build" || { cat "$work/build"; return 2; }
        bin=$(python3 -c 'import json,sys
for record in map(json.loads, sys.stdin):
    if record.get("executable") and record["profile"]["test"]:
        print(record["executable"])' <"$work/build") || return 2
        [[ -x $bin ]] || return 2
        timeout 45 "$bin" || return 1
    done
}
if [[ ${1:-} == -- && $# -gt 1 ]]; then
    shift
    kill_cmd=("$@")
else
    mkdir "$work/engine/rust/"{quakefs,tests}
    cp tests/shared_abi.rs "$work/engine/rust/tests/"
    cp -R quakefs/{Cargo.toml,build.rs,tests} "$work/engine/rust/quakefs/"
    kill_cmd=(replay)
fi
cd "$work/engine/rust"
"${kill_cmd[@]}" >"$work/log" 2>&1 || { cat "$work/log"; exit 2; }
count=0
survived=0
while IFS='@' read -r name before after; do
    BEFORE=$before AFTER=$after perl -0pe '
        s/\Q$ENV{BEFORE}\E/$ENV{AFTER}/g == 1 or die "mutant anchor not unique\n";
    ' "$work/original" >src/quakefs.rs
    status=0
    "${kill_cmd[@]}" >"$work/log" 2>&1 || status=$?
    case $status in
        0) echo "SURVIVED: $name"; survived=$((survived+1)) ;;
        1) echo "killed: $name ($(grep -m1 -E 'panicked at|FAIL:' "$work/log" || true))" ;;
        *) cat "$work/log"; echo "BROKEN: $name" >&2; exit 2 ;;
    esac
    count=$((count+1))
done <<'MUTANTS'
client map registration@Cmd_AddCommand(c"maplist"@Cmd_AddCommand(c"maplists"
base path id@path_id = 1;@path_id = 2;
path separator@if !base.is_empty() {@if base.is_empty() {
miss length@fs_filesize = -1;@fs_filesize = 0;
archive directory boundary@name.get(len) == Some(&b'/')@name.get(len).is_some()
reject valid pak entries@filepos as i64 + filelen as i64 > paksize as i64@filepos as i64 + filelen as i64 > 0
pak payload offset@PakFilesC { name: [0; MAX_QPATH], filepos, filelen }@PakFilesC { name: [0; MAX_QPATH], filepos: filepos + 1, filelen }
demo installation CRC@crc == DEMO_PAKDATA[0].crc as u16@crc != DEMO_PAKDATA[0].crc as u16
pk3 size marks@filelen != mark.filelen@filelen == mark.filelen
pk3 member count@numfiles == cd.numfiles@numfiles != cd.numfiles
hw data requirement@if (gameflags & GAME_HEXENWORLD) == 0@if (gameflags & GAME_HEXENWORLD) != 0
testdata opt-in@COM_CheckParm(c"-testdata".as_ptr()) == 0@COM_CheckParm(c"-testdata".as_ptr()) != 0
testdata magic@got == head.len() && head == *MAGIC@got == head.len()
portal path id@FS_PORTALS_PATH_ID = path_id;@FS_PORTALS_PATH_ID = 0;
max edicts reset@Cvar_FindVar(c"max_edicts"@Cvar_FindVar(c"no_edicts"
MUTANTS
(( survived == 0 )) || { echo "FAIL: $survived of $count survived"; exit 1; }
echo "PASS: all $count killed"
