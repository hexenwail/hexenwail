#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$2
# Both use the original gate's engine helpers. Only production may link a
# VM implementation: the generator uses pr_cmds.c without PR_EXEC_LIVE.
features=mathlib,strlcpy,strlcat,msg_io,sizebuf
live=()
case $1 in
    original) ;;
    production) features+=,pr_exec_live; live=(-DPR_EXEC_LIVE) ;;
    *) exit 2 ;;
esac
cargo build --offline --quiet --release --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features "$features"
for host in listen h2ded hwsv; do
    case $host in
        listen) flags=(-DGLQUAKE -Iengine/hexen2) ;;
        h2ded) flags=(-DSERVERONLY -Iengine/hexen2/server -Iengine/hexen2) ;;
        hwsv) flags=(-DSERVERONLY -DH2W -Iengine/hexenworld/server -Iengine/hexenworld/shared) ;;
    esac
    "${CC:-cc}" -std=gnu11 -O2 -fno-strict-aliasing -ffunction-sections -fdata-sections \
        -Wall -Werror "${flags[@]}" "${live[@]}" -Iengine/h2shared -Iengine/rust -Icommon \
        engine/rust/pr_builtins/tests/cases.c "$work/target/release/libengine_rs.a" \
        -Wl,--gc-sections -lm -o "$work/$host"
done
