#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
exec bash "$(dirname "$0")/../../pr_exec/tests/mutants.sh" boundary
