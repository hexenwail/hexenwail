#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
: "${RUST_LIB:?set RUST_LIB to the release archive built with --features sv_ccmds_hw,server_layout}"
[[ ${VARIANT:-} == hwsv ]] || { echo 'set VARIANT=hwsv' >&2; exit 2; }
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=engine/rust/sv_ccmds_hw/tests/host.sh
source "$here/host.sh"
bash "$here/gen_fixtures.sh" --check
prepare_replay
run_replay "$@"
