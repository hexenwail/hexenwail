#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
exec bash "$here/../../world_link/tests/native.sh" "$here" generate "$@"
