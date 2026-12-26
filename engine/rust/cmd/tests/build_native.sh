#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Share the parser, host callbacks and string routines. Only the generator
# links cmd.c; the Rust host uses the engine's target predicates instead.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../.." && pwd)
root=$(cd "$engine/.." && pwd)
OUT=$1
mkdir -p "$OUT"

{
	sed -n '/^static void Host_Spawn_f (/,/^}/p' "$engine/hexen2/host_signon.inc"
	sed -n '/^static void Host_Kill_f (/,/^}/p' "$engine/hexen2/host_admin.inc"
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
    if [[ -n ${GEN_LIB:-} ]]; then
        flags+=(-DGENERATE)
    elif [[ $arm != nosound ]]; then
        # Both client variants use the listen host.
        bash "$root/scripts/build-vm-disposition.sh" "$OUT" "$host" >/dev/null
    fi
    cc "${flags[@]}" -c "$here/native.c" -o "$OUT/native.o"
    cc "${flags[@]}" -c "$engine/h2shared/common.c" -o "$OUT/common.o"
    if [[ -n ${GEN_LIB:-} ]]; then
        cc "${flags[@]}" -Wl,--gc-sections "$here/gen_fixtures.c" "$OUT"/{native,common}.o \
            "$GEN_LIB" -lm -o "$OUT/generate"
        timeout 60 "$OUT/generate" >"$OUT/$arm.txt"
    else
        cc "${flags[@]}" -c "$engine/rust/cmd_target.c" -o "$OUT/target.o"
        ar rcs "$OUT/lib$arm.a" "$OUT"/{native,common,target}.o
    fi
}
build client listen -DGLQUAKE
build nosound listen -DGLQUAKE -D_NO_SOUND
build h2ded h2ded -DSERVERONLY
build hwsv hwsv -DSERVERONLY -DH2W
