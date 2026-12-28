#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the real terminal host routines independently of the port's own
# engine symbols and layout. stdout is the path consumed by vm_disposition.h.
set -euo pipefail
out=$(realpath -m "$1/host-$2")
mkdir -p "$out"
cd "$(dirname "$0")/.."
targets=("$2")
if [[ $2 == both ]]; then targets=(listen h2ded); fi
for target in "${targets[@]}"; do
    objects=()
    case $target in
        listen|client) host=engine/hexen2/host.c; flags=(-Iengine/hexen2)
            objects+=("$out/recovery.o")
            rustc --edition=2021 --crate-type lib --emit=obj -C panic=abort -C relocation-model=pic \
                -O engine/rust/src/host_recovery.rs -o "$out/recovery.o" ;;
        h2ded) host=engine/hexen2/host_lifecycle.inc; flags=(-DSERVERONLY -Iengine/hexen2/server -Iengine/hexen2)
            objects+=("$out/fatal.o")
            rustc --edition=2021 --crate-type lib --emit=obj -C panic=abort -C relocation-model=pic \
                -O engine/rust/src/host_fatal.rs -o "$out/fatal.o" ;;
        hwsv) host=engine/hexenworld/server/sv_main.c; flags=(-DSERVERONLY -DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared) ;;
        *) echo "unknown host $target" >&2; exit 2 ;;
    esac
    sed -n '/^void Host_Error (/,/^}/p; /^void SV_Error (/,/^}/p' "$host" > "$out/host.inc"
    cc -std=gnu11 -O2 -fPIC -shared -Wl,-Bsymbolic,-z,defs -Wall -Werror -DGLQUAKE \
        "${flags[@]}" -Iengine/h2shared -Icommon -I"$out" engine/rust/pr_boundary/tests/disposition.c \
        common/qsnprint.c "${objects[@]}" -o "$out/$target.so"
done
printf '%s/%s.so' "$out" "${targets[0]}"
if [[ $2 == both ]]; then printf '\n%s/h2ded.so' "$out"; fi
printf '\n'
