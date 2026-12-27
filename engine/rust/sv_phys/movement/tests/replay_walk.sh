#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
export PORT=walk VM_CALLBACKS="${VM_CALLBACKS:-1}"
"${here}/gen_fixtures.sh" --check
exec "$here/run.sh" "$PORT"
