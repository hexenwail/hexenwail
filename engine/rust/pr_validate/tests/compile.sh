#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# With no archive, compile just the C originals. With one, exercise the actual
# PR_EXEC_LIVE wrappers and the engine's exported Rust ABI instead.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
work=$1
flags=()
if (( $# == 2 )); then flags=(-DPR_EXEC_LIVE "$2"); fi
sed -n '/^static int[[:space:]]*type_size\[8\] = {/,/^};/p' engine/h2shared/pr_edict.c > "$work/widths.inc"
sed -n '/^#ifndef PR_EXEC_LIVE .*C validation oracle/,/^#endif .*PR_EXEC_LIVE validation/p' \
    engine/h2shared/pr_edict.c > "$work/validation.inc"
sed -n '/^static int PR_CrossOperands (/,/^}/p' engine/h2shared/pr_cross_globals.h > "$work/cross.inc"
# -fwrapv defines the int-valued diagnostic for overflowing jump destinations.
"${CC:-cc}" -std=gnu11 -O2 -fno-strict-aliasing -fwrapv -ffunction-sections -fdata-sections \
    -Wall -Wextra -Werror -DSERVERONLY -DGLQUAKE -Iengine/hexen2/server -Iengine/hexen2 \
    -Iengine/h2shared -Icommon -I"$work" engine/rust/pr_validate/tests/gen_fixtures.c \
    common/qsnprint.c "${flags[@]}" -Wl,--gc-sections -lm -o "$work/validate"
"$work/validate"
