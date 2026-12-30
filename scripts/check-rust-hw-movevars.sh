#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-hw-movevars.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
case $(uname -s) in
    Darwin) gc=-Wl,-dead_strip ;;
    *) gc=-Wl,--gc-sections ;;
esac
tests=engine/rust/pmove/tests
fixture=$tests/fixtures/serverdata.txt
client=(-std=gnu11 -O2 -Wall -Werror -DGLQUAKE -DH2W_INTEGRATED -Iengine/hexen2 -Iengine/h2shared -Icommon)
archive=$work/target/release/libengine_rs.a
build() {
    cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
        --target-dir "$work/target" --features "$1"
}
build msg_io,strlcpy
cc "${client[@]}" -DORIGINAL "$tests/serverdata.c" "$archive" "$gc" -lm -o "$work/original"
"$work/original" >"$work/records"
if [[ ${1:-} == --generate ]]; then cp "$work/records" "$fixture"; exit 0; fi
diff -u "$fixture" "$work/records"
build sv_user_hw,cl_hw_serverdata,sv_phys,world_trace_hw,engine_storage
cc -std=gnu11 -O2 -Wall -Werror -DH2W -DSERVERONLY \
    -Iengine/hexenworld/server -Iengine/hexenworld/shared -Iengine/h2shared -Icommon \
    "$tests/movevars.c" "$archive" "$gc" -lm -o "$work/snapshot"
cc "${client[@]}" "$tests/serverdata.c" "$archive" "$gc" -lm -o "$work/serverdata"
cc -std=gnu11 -O2 -Wall -Wextra -Werror scripts/hw_download_test.c \
    "$archive" "$gc" -lm -o "$work/download"
"$work/download"
rustc --edition 2021 --test -O "$tests/movevars.rs" -o "$work/check"
OUT="$work" "$work/check"
