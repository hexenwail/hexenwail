#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# nix develop .#rust-harness -c bash scripts/check-rust-cl-demo.sh
set -euo pipefail
cd "$(dirname "$0")/.."
exec python3 -B tools/test_demo_rewind.py
