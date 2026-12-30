#!/usr/bin/env bash
set -eu
: "${1:?usage: with-scratch.sh command [args...]}"
TMPDIR=$(realpath "${TMPDIR:-/tmp}")
scratch=$(mktemp -d "$TMPDIR/hexenwail-$UID.XXXXXXXX")
trap 'rm -rf -- "$scratch"' EXIT
export TMPDIR=$scratch
flock "$scratch/.lease" "$@"
