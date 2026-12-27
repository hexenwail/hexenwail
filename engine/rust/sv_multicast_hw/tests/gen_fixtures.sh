#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
exec bash "$(dirname "$0")/../../sv_user_hw/tests/native.sh" sv_multicast_hw generate "$@"
