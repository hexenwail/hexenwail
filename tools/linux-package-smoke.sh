#!/usr/bin/env bash
# Boot both Linux downloads with Debian 13's loader, libc and Mesa (#920).
# No Nix store, display, FUSE mount or Raven data inside the container.
set -euo pipefail
[[ $# == 3 ]] || { echo "usage: $0 UTILS_BIN LINUX_ZIP APPIMAGE" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
python3 "$here/mk-synth-testgame.py" "$work/game" --utils "$1"

docker run --rm -i \
  -v "$work/game:/game:ro" -v "$here/gl-synth-smoke.sh:/smoke:ro" \
  -v "$(realpath "$2"):/linux.zip:ro" -v "$(realpath "$3"):/game.AppImage:ro" \
  -e SYNTH_BASE=/game -e MESA=/usr -w /tmp \
  docker.io/library/debian:trixie-slim bash -eu <<'DEBIAN'
apt-get -qq update
apt-get -qq install -y --no-install-recommends unzip libopengl0 libgl1 libegl1 libegl-mesa0 libgl1-mesa-dri
getconf GNU_LIBC_VERSION
unzip -q /linux.zip
bash /smoke /tmp/linux-x86_64/bin/hexenwail /tmp/zip-smoke
/game.AppImage --appimage-extract >/dev/null
bash /smoke /tmp/squashfs-root/AppRun /tmp/appimage-smoke
DEBIAN
