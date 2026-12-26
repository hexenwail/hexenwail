#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Optional -- COMMAND runs in a private copy of engine/rust. Return 1 for
# failed assertions and 2 for a build error. Never edit a production source.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export CARGO_TARGET_DIR="$work/target"
mkdir -p "$work/engine/rust/src" "$work/engine/h2shared"
perl -0pe 's/\nconst _: \(\) = \{.*?\n\};\n//s' src/zone.rs >"$work/original"

replay() {
    cargo test --offline --release --manifest-path zone/Cargo.toml \
        --no-run --message-format=json >"$work/tests.json" || return 2
    local binaries=() binary
    mapfile -t binaries < <(sed -n 's/.*"executable":"\([^"]*\)".*/\1/p' "$work/tests.json")
    [[ ${#binaries[@]} == 2 ]] || return 2
    for binary in "${binaries[@]}"; do
        [[ -x $binary ]] || return 2
        timeout -k 5 30 "$binary" || return 1
    done
}

if [[ $# -gt 0 ]]; then
    [[ $1 == -- && $# -gt 1 ]] || { echo "usage: $0 [-- command ...]" >&2; exit 2; }
    shift
    mkdir -p "$work/engine/hexenworld/shared"
    cp ../hexenworld/shared/hufffreq.h "$work/engine/hexenworld/shared/"
    cp -R Cargo.toml build.rs src "$work/engine/rust/"
    kill_cmd=("$@")
else
    dest="$work/engine/rust/zone"
    mkdir -p "$dest/tests"
    cp -R zone/{Cargo.toml,build.rs,src} "$dest/"
    cp -R zone/tests/{fixtures,replay.rs,client.rs,serveronly.rs,native.c} "$dest/tests/"
    cp src/strlcpy.rs "$work/engine/rust/src/"
    cp zone_target.c "$work/engine/rust/"
    cp ../h2shared/zone_target.h "$work/engine/h2shared/"
    kill_cmd=(replay)
fi
cd "$work/engine/rust"
cp "$work/original" src/zone.rs
"${kill_cmd[@]}" >"$work/log" 2>&1 || { cat "$work/log"; echo 'baseline failed' >&2; exit 2; }

survived=0
count=0
while IFS='|' read -r name before after; do
    BEFORE=$before AFTER=$after perl -0pe '
        s/\Q$ENV{BEFORE}\E/$ENV{AFTER}/g == 1 or die "mutant anchor not unique\n";
    ' "$work/original" >src/zone.rs
    status=0
    "${kill_cmd[@]}" >"$work/log" 2>&1 || status=$?
    case $status in
        0) echo "SURVIVED: $name"; survived=$((survived + 1)) ;;
        1) echo "killed: $name ($(grep -m1 -E 'panicked at|FAIL:' "$work/log" || true))" ;;
        *) cat "$work/log"; echo "BROKEN: $name" >&2; exit 2 ;;
    esac
    count=$((count + 1))
done <<'MUTANTS'
wrong default|let mut zonesize = Zone_TargetDefSize();|let mut zonesize = Zone_TargetDefSize() / 2;
wrong override units|isize + 1)) * 1024;|isize + 1)) * 512;
ignore dedicated flag|if Zone_TargetDedicated() == 0|if true
wrong secondary size|zonesize += secsize;|zonesize += secsize / 2;
register flush on server|if Zone_TargetHasCache() != 0|if true
wrong command|c"flush"|c"purge"
wrong zone rounding|size = (size + 7) & !7;|size = (size + 15) & !15;
no split|if extra > MINFRAGMENT|if extra > 1000000
skip previous coalescing|let mut other = (*block).prev;|let mut other = &raw mut (*(*z).zone).blocklist;
wrong rover|(*(*z).zone).rover = (*base).next;|(*(*z).zone).rover = base;
miss payload zero fill|memset(buf, 0, size as usize);|memset(buf, 1, size as usize);
truncate hunk names|const HUNKNAME_LEN: usize = 24;|const HUNKNAME_LEN: usize = 23;
null free message|%s: NULL pointer|%s: null pointer
double free message|freed a freed pointer|freed twice
bad zone id|Bad zone id %i|Bad zone %i
wrong allocation diagnostic|failed on allocation of %i bytes|allocation failed: %i
wrong zone string|Z_Malloc(sz as c_int, Z_MAINZONE)|Z_Malloc(sz as c_int + 16, Z_MAINZONE)
wrong hunk alignment|HUNK_LOW_USED += size;|HUNK_LOW_USED += size + 16;
wrong high mark|HUNK_HIGH_USED += size;|HUNK_HIGH_USED += size + 16;
keep stale low bytes|(HUNK_LOW_USED - mark) as usize,|0,
low mark not restored|HUNK_LOW_USED = mark;|HUNK_LOW_USED = mark + 16;
high mark not restored|HUNK_HIGH_USED = mark;|HUNK_HIGH_USED = mark + 16;
wrong heap hint|(HUNK_SIZE / 1024) * 2|(HUNK_SIZE / 1024) * 3
change high failure flag|const PRINT_NORMAL: c_uint = 0;|const PRINT_NORMAL: c_uint = 2;
forget temp|HUNK_TEMPACTIVE = 1;|HUNK_TEMPACTIVE = 0;
cache size rounding|size_of::<CacheSystemC>() as c_int + 15) & !15|size_of::<CacheSystemC>() as c_int + 31) & !31
cache hit loses LRU|/* move to head of LRU */|return (*c).data;
forget to free handle|(*c).data = core::ptr::null_mut();|(*c).data = (*c).data;
wrong report units|((1024 * 1024) as f64)|((1024 * 512) as f64)
forget relocation|cache_free_low(HUNK_LOW_USED);|cache_free_low(0);
cache duplicate message|%s is already allocated|%s already allocated
zero cache size accepted|if size <= 0 {|if size < 0 {
MUTANTS
(( survived == 0 )) || { echo "FAIL: $survived of $count survived"; exit 1; }
echo "PASS: all $count killed"
