#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
bash "$here/gen_fixtures.sh" --check "$1"
bash "$here/target.sh" "$1"
echo 'RESULT: PASS'
