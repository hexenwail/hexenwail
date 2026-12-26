#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Hexenwail contributors.
set -euo pipefail
exec bash "$(dirname "$0")/../../pmovetst/tests/native.sh" pmovetst generate "$@"
