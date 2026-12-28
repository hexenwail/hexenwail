#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Share the parser, host callbacks and string routines. Only the generator
# links cmd.c; both variants use the production allocator for each arm.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../.." && pwd)
root=$(cd "$engine/.." && pwd)
OUT=$1
mkdir -p "$OUT"
rustc --edition=2021 --crate-type lib --emit=obj -C panic=abort -O \
    "$engine/rust/src/host_kill.rs" -o "$OUT/kill.o"

{
	sed -n '/^static void Host_Spawn_f (/,/^}/p' "$engine/hexen2/host_signon.inc"
	echo '#include "host_restore.inc"'
	sed -n '/^static void Host_Restart (/,/^}/p' "$engine/hexen2/host_map.inc"
	echo '#ifdef SERVERONLY'
	sed -n '/^static void Host_Restart_f (/,/^}/p' "$engine/hexen2/server/host_cmd.c"
	echo '#else'
	sed -n '/^static void Host_Restart_f (/,/^}/p' "$engine/hexen2/host_cmd.c"
	echo '#endif'
	echo '#ifndef SERVERONLY'
	sed -n '/^static int strdiff (/,/^}/p; /^static void Host_Create_f (/,/^}/p' "$engine/hexen2/host_cmd.c"
	echo '#endif'
} > "$OUT/vm_host_commands.inc"

build() {
    local arm=$1 host=$2
    shift 2
    local flags=(-O2 -DVM_CALLBACKS -Wall -Wno-unused-function -Wno-unused-variable -ffunction-sections
        -fdata-sections -I"$engine/h2shared" -I"$root/common" -I"$engine/rust" -I"$OUT" "$@")
    if [[ $arm == hwsv ]]; then
        flags+=(-I"$engine/hexenworld/server" -I"$engine/hexenworld/shared")
    else
        flags+=(-I"$engine/hexen2")
    fi
    if [[ -n ${GENERATE:-} ]]; then
        flags+=(-DGENERATE)
    elif [[ $arm != nosound ]]; then
        # Both client variants use the listen host.
        bash "$root/scripts/build-vm-disposition.sh" "$OUT" "$host" >/dev/null
    fi
    cc "${flags[@]}" -c "$here/native.c" -o "$OUT/native.o"
    cc "${flags[@]}" -c "$engine/h2shared/common.c" -o "$OUT/common.o"
    if [[ -n ${GENERATE:-} ]]; then
        local target=zone,sizebuf,msg_io,host_save,strlcpy,strlcat
        case $arm in
            h2ded) target+=,h2ded_target ;;
            hwsv) target+=,hwsv_target ;;
        esac
        cargo build --release --offline --manifest-path "$engine/rust/Cargo.toml" \
            --target-dir "$OUT/deps" --features "$target"
        cc "${flags[@]}" -Wl,--gc-sections "$here/gen_fixtures.c" "$OUT"/{native,common,kill}.o \
            "$OUT/deps/release/libengine_rs.a" -lm -o "$OUT/generate"
        timeout 60 "$OUT/generate" >"$OUT/$arm.txt"
    else
        ar rcs "$OUT/lib$arm.a" "$OUT"/{native,common,kill}.o
    fi
}
build client listen -DGLQUAKE
build nosound listen -DGLQUAKE -D_NO_SOUND
build h2ded h2ded -DSERVERONLY
build hwsv hwsv -DSERVERONLY -DH2W
