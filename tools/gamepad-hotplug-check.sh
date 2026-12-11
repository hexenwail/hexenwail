#!/usr/bin/env bash
#
# gamepad-hotplug-check.sh -- a gamepad connected after launch is set up like
# one present at launch, and a swap leaves nothing of the old pad behind.
#
#   tools/gamepad-hotplug-check.sh <hexenwail> [outdir]
#
# WHY.  The hotplug path used to open a pad with SDL_OpenGamepad alone: no
# type (button names stayed generic), no LED, no gyro; and its removal left
# gp_type and gp_has_gyro set, for the next pad to inherit.  in_sdl.c now has
# one IN_OpenGamepad / IN_CloseGamepad for startup and hotplug alike.  No
# hardware is needed to check it: `in_virtualpad` attaches an SDL virtual
# gamepad, which arrives through the real SDL_EVENT_GAMEPAD_ADDED path.
#
# Runs offscreen on tools/mk-synth-testgame.py's install through Mesa's
# llvmpipe, as gl-synth-smoke.sh does, and attaches a virtual DualSense
# (Sony ids, a gyro), swaps it for a virtual Xbox pad (Microsoft ids, no
# sensors), then detaches.  PASS needs, in order:
#   Gamepad connected: "Virtual DualSense" (PlayStation)
#     gyro: enabled
#   Gamepad disconnected
#   Gamepad connected: "Virtual Xbox" (Xbox)        -- and no gyro line for it
#   Gamepad disconnected
# and a clean quit.  Master before the fix logged both connections with no
# type and no gyro.
#
# Environment: UTILS_BIN (default: nix build .#utils), MESA (default: nix
# build --inputs-from . nixpkgs#mesa).  Requires python3 for the generator.
set -u

[ $# -ge 1 ] || { sed -n '3,6p' "$0" >&2; exit 2; }
E=$(readlink -f "$1")
[ -x "$E" ] || { echo "gamepad-hotplug-check: $1 is not an executable" >&2; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${2:-$(mktemp -d "${TMPDIR:-/tmp}/gamepad-hotplug.XXXXXX")}
mkdir -p "$OUT"; OUT=$(readlink -f "$OUT")

UTILS_BIN=${UTILS_BIN:-$(nix build "$HERE/..#utils" --no-link --print-out-paths 2>/dev/null | head -1)/bin}
MESA=${MESA:-$(cd "$HERE/.." && nix build --inputs-from . nixpkgs#mesa --no-link --print-out-paths 2>/dev/null | head -1)}
VENDOR=$MESA/share/glvnd/egl_vendor.d/50_mesa.json
[ -f "$VENDOR" ] || { echo "gamepad-hotplug-check: no Mesa EGL vendor file at $VENDOR (set MESA=)" >&2; exit 2; }

BASE=$OUT/synth-base
python3 "$HERE/mk-synth-testgame.py" "$BASE" --utils "$UTILS_BIN" >"$OUT/synth-build.log" 2>&1 \
  || { echo "gamepad-hotplug-check: mk-synth-testgame.py failed; see $OUT/synth-build.log" >&2; exit 2; }

U=$OUT/userdir
mkdir -p "$U/data1"
W='wait;wait;wait;wait;wait'
printf '%s\n' "$W" 'in_virtualpad ps5' "$W" 'in_virtualpad xbox' "$W" 'in_virtualpad off' "$W" \
  'echo PADCHECK-DONE' quit > "$U/data1/padcheck.cfg"

env -u LD_LIBRARY_PATH __EGL_VENDOR_LIBRARY_FILENAMES="$VENDOR" LIBGL_ALWAYS_SOFTWARE=1 \
  SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy timeout -k 5 120 "$E" \
  -testdata -basedir "$BASE" -userdir "$U" -nosound -window \
  -condebug +exec padcheck.cfg >"$OUT/engine.stdout" 2>&1
rc=$?
LOG=$U/qconsole.log
[ -f "$LOG" ] || LOG=$U/data1/qconsole.log

fail=()
[ "$rc" = 0 ] || fail+=("exit status $rc")
grep -aq '^PADCHECK-DONE' "$LOG" 2>/dev/null || fail+=("never reached quit")
got=$(grep -aE '^Gamepad (connected|disconnected)|^  gyro: ' "$LOG" 2>/dev/null)
want='Gamepad connected: "Virtual DualSense" (PlayStation)
  gyro: enabled
Gamepad disconnected
Gamepad connected: "Virtual Xbox" (Xbox)
Gamepad disconnected'
[ "$got" = "$want" ] || fail+=("hotplug log was:
$got
want:
$want")

if [ ${#fail[@]} -gt 0 ]; then
  printf 'FAIL: %s\n' "${fail[@]}"
  echo "log: $LOG"
  exit 1
fi
echo "PASS: a gamepad connected after launch is classified and gets its gyro; a swap carries nothing over"
