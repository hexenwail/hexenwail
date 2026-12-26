#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# shellcheck source-path=SCRIPTDIR
source "$(dirname "$0")/../../net_dispatch_h2/tests/network.sh"
replay "${1:-}" lifecycle_trace driver_availability
