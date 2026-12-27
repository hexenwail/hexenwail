#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
export OUT=${OUT:-$(mktemp -d)}
bash "$here/build.sh" original
mkdir -p "$here/fixtures"
if [[ ${1:-} == --check ]]; then diff -u "$here/fixtures/sound.txt" "$OUT/opt.txt"
else cp "$OUT/opt.txt" "$here/fixtures/sound.txt"; fi
