#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
for feature in platform_loader platform_vulkan; do
    bash native.sh generate "$feature" "$work"
done
# The GPU build adds the fallback probes; all other GL records must coincide.
grep -v '^probe ' "$work/platform_vulkan.txt" > "$work/desktop.txt"
diff -u "$work/platform_loader.txt" "$work/desktop.txt"
for file in platform_vulkan.txt vk.txt; do
    case ${1:-} in
        --check) diff -u "fixtures/$file" "$work/$file" ;;
        '') mkdir -p fixtures; cp "$work/$file" "fixtures/$file" ;;
        *) echo "usage: $0 [--check]" >&2; exit 2 ;;
    esac
done
