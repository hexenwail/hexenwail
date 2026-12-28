#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-host-save.sh
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
port=engine/rust/host_save
bash "$port/tests/gen_fixtures.sh" --check

# A shortened scenario must fail even if the generated text is updated too.
for target in listen h2ded; do
    awk -v target="$target" '
        { n[$1]++ }
        END {
            listen = target == "listen"
            errors = listen ? 16 : 19
            if (n["fatal"] < errors || n["recovered"] != n["fatal"] ||
                n["failure"] != n["fatal"] || n["ClientReEnter"] < 4 ||
                n["state"] < (listen ? 25 : 28) || n["token"] < (listen ? 150 : 168) ||
                n["edict"] < (listen ? 98 : 110) || n["globals"] < (listen ? 24 : 27) ||
                n["dir"] < (listen ? 6 : 2) || n["file"] < (listen ? 11 : 7)) {
                print FILENAME ": incomplete host_save fixture" > "/dev/stderr"
                exit 1
            }
        }
    ' "$port/tests/$target.txt"
done

cargo test --release --offline --manifest-path "$port/Cargo.toml" \
    --target-dir "$work/replay" | tee "$work/results"
for test in slot_snapshots legacy_slot_prefixes hub_stream_boundaries vm_block_limits \
            menu_title_and_comment_widths slot_admission_and_web_commit hub_client_selection hub_resume_modes dedicated_inventory_prefix; do
    grep -Fxq "test $test ... ok" "$work/results"
done

# Exercise the production archive, both host adapters, the VM and the real
# synchronous web submitter separately from the original-C fixture audit.
bash "$port/tests/host.sh" "$work"
