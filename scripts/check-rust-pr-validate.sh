#!/usr/bin/env bash
# nix develop .#rust-harness -c bash scripts/check-rust-pr-validate.sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Compile the original validators and production wrappers in the same fixture.
sed -n '/^static int[[:space:]]*type_size\[8\] = {/,/^};/p' engine/h2shared/pr_edict.c > "$work/widths.inc"
sed -n '/^#ifndef PR_EXEC_LIVE .*C validation oracle/,/^#endif .*PR_EXEC_LIVE validation/p' \
    engine/h2shared/pr_edict.c > "$work/validation.inc"
sed -n '/^static int PR_CrossOperands (/,/^}/p' engine/h2shared/pr_cross_globals.h > "$work/cross.inc"
cargo build --release --offline --manifest-path engine/rust/Cargo.toml \
    --target-dir "$work/target" --features pr_exec_live

# -fwrapv defines the int-valued diagnostic for overflowing jump destinations.
cc -std=gnu11 -O2 -fno-strict-aliasing -fwrapv -ffunction-sections -fdata-sections \
    -Wall -Wextra -Werror -DSERVERONLY -DGLQUAKE -Iengine/hexen2/server -Iengine/hexen2 \
    -Iengine/h2shared -Icommon -I"$work" engine/rust/pr_exec/tests/validate.c \
    common/qsnprint.c "$work/target/release/libengine_rs.a" -Wl,--gc-sections -lm -o "$work/validate"
"$work/validate"
