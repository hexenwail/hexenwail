#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
args=(--offline --release --manifest-path "$here/../Cargo.toml" --features c-oracle --test replay)
export HW_CHANNEL_RECORD=$work/records
cargo test "${args[@]}" --no-run
timeout -k 5 "${HARNESS_TIMEOUT:-60}" cargo test "${args[@]}"
file=$here/fixtures/net_chan.txt
case ${1:-} in
    --check) diff -u "$file" "$HW_CHANNEL_RECORD" ;;
    '') mkdir -p "$here/fixtures"; cp "$HW_CHANNEL_RECORD" "$file" ;;
    *) echo "usage: $0 [--check]" >&2; exit 2 ;;
esac
