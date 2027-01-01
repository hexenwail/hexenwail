#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the real terminal host routines without linking the rest of the engine.
# The boundary fixture also links the H2 objects and includes host.inc directly.
# stdout is the shared library path consumed by vm_disposition.h.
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
            module=host_recovery ;;
        h2ded) host=engine/hexen2/host_lifecycle.inc; flags=(-DSERVERONLY -Iengine/hexen2/server -Iengine/hexen2)
            module=host_fatal ;;
        hwsv) host=engine/hexenworld/server/sv_main.c; flags=(-DSERVERONLY -DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared) ;;
        *) echo "unknown host $target" >&2; exit 2 ;;
    esac
    if [[ $target != hwsv ]]; then
        objects+=("$out/$target.o")
        # Give the detached host module the same crate root as the Cargo replays.
        {
            sed -n '/^\/\/ BEGIN shared replay ABI$/,/^\/\/ END shared replay ABI$/p' engine/rust/src/lib.rs
            printf '#[path = "engine/rust/src/%s.rs"] mod %s;\n' "$module" "$module"
        } | rustc --edition=2021 --crate-type lib --crate-name "$module" --emit=obj \
            -C panic=abort -C relocation-model=pic -O - -o "$out/$target.o"
    fi
    sed -n '/^void Host_Error (/,/^}/p; /^void SV_Error (/,/^}/p' "$host" > "$out/host.inc"
    cc -std=gnu11 -O2 -fPIC -shared -Wl,-Bsymbolic,-z,defs -Wall -Werror -DGLQUAKE \
        "${flags[@]}" -Iengine/h2shared -Icommon -I"$out" engine/rust/pr_boundary/tests/disposition.c \
        common/qsnprint.c "${objects[@]}" -o "$out/$target.so"
done
printf '%s/%s.so' "$out" "${targets[0]}"
if [[ $2 == both ]]; then printf '\n%s/h2ded.so' "$out"; fi
printf '\n'
