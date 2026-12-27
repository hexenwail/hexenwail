#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
# shellcheck source=engine/rust/sv_ents_hw/tests/driver.sh
source "$(dirname "${BASH_SOURCE[0]}")/driver.sh"
select_slice "$@"
bash "$here/gen_fixtures.sh" --check "$part"
prepare_replay
rust_replay
echo 'RESULT: PASS'
