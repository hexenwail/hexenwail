#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop -c scripts/rust-unsafe-inventory.sh /tmp/rust-inventory
set -euo pipefail
cd "$(dirname "$0")/.."
exec nix shell --impure --file scripts/rust-unsafe.nix -c python3 scripts/rust-unsafe-inventory.py "$@"
