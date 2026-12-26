#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Iengine/h2shared \
    engine/rust/cl_content/tests/texture.c engine/h2shared/bspx.c \
    "$1" -Wl,--gc-sections -lm -o "$out/texture"
"$out/texture"
