#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
exec bash "$(dirname "$0")/native.sh" sv_user_hw generate "$@"
