#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# shellcheck source-path=SCRIPTDIR
source "$(dirname "$0")/network.sh"
replay "${1:-}" dispatch_trace broadcast_recipients
