#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build only the six original_*.inc drivers, without Rust or engine headers.
set -euo pipefail
cd "$(dirname "$0")/../../../.."
src=engine/rust/render_frame/tests
source engine/rust/render_frame/tests/targets.sh
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
record_targets "$work" -DFREEZE
for file in "$work"/{gl,gles,software}-{view,screen}.txt; do
    case ${1:-} in
        --check) diff -u "$src/${file##*/}" "$file" ;;
        '') cp "$file" "$src/" ;;
        *) echo 'usage: gen_fixtures.sh [--check]' >&2; exit 2 ;;
    esac
done
