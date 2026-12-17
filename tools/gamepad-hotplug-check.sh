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
# llvmpipe. Three phases, checked against the log, and a clean quit:
#
#   hotplug    a virtual DualSense (Sony ids, a gyro) is swapped for a
#              virtual Xbox pad (Microsoft ids, no sensors), then detached.
#              Each must arrive with its type; only the DualSense with a
#              gyro.  Master before the fix logged both with neither.
#   joy_device both pads at once: the first stays in use, `joy_device 1`
#              switches, unplugging the pad in use falls back to the other,
#              -1 holds even when a pad is plugged in, and unplugging every
#              pad leaves the choice alone (Ironwail's joy_device, with -1
#              honoured on hotplug).
#   joystick   an unmapped flight stick alongside an Xbox pad, including
#              held buttons on disable/removal and diagonal hat motion.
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
  'echo PADCHECK-DEVICE' \
  'in_virtualpad add ps5' "$W" 'in_virtualpad add xbox' "$W" 'joy_device' \
  'joy_device 1' "$W" 'joy_device' \
  'in_virtualpad remove 1' "$W" 'joy_device' \
  'joy_device -1' "$W" 'in_virtualpad add xbox' "$W" 'joy_device' \
  'joy_device 0' "$W" 'in_virtualpad off' "$W" 'joy_device' \
  'echo PADCHECK-BINDS' '+gyroactive' '-gyroactive' '+gyroaction' '-gyroaction' \
  'echo PADCHECK-RAW' 'bind SPACE +jump' 'bind GP_A "echo EDGE-MAPPED"' \
  'alias +held "echo EDGE-DOWN"' 'alias -held "echo EDGE-UP"' 'bind JOY1 +held' \
  'bind AUX5 "echo EDGE-AUX5"' 'bind AUX29 "echo EDGE-UPHAT"' 'bind AUX30 "echo EDGE-RIGHTHAT"' \
  'in_virtualpad stick' "$W" 'joyadvancedupdate' 'in_virtualpad add xbox' "$W" \
  'joystick 1' "$W" 'in_virtualpad set 1 button 0 1' "$W" 'in_virtualpad set 1 button 0 0' "$W" \
  'in_virtualpad set 0 button 0 1' "$W" 'in_virtualpad set 0 button 4 1' "$W" \
  'in_virtualpad set 0 hat 0 3' "$W" 'in_virtualpad set 0 hat 0 2' "$W" \
  'in_virtualpad set 0 axis 5 -16384' "$W" 'joyadvancedupdate' 'joystick 0' "$W" \
  'in_virtualpad remove 0' "$W" 'joystick 1' "$W" 'in_virtualpad add stick' "$W" \
  'in_virtualpad set 1 button 0 1' "$W" 'in_virtualpad remove 1' "$W" 'joystick 0' 'bind SPACE' \
  'bind GP_A "echo PADCHECK-DONE;quit"' 'in_virtualpad set 0 button 0 1' > "$U/data1/padcheck.cfg"

env -u LD_LIBRARY_PATH __EGL_VENDOR_LIBRARY_FILENAMES="$VENDOR" LIBGL_ALWAYS_SOFTWARE=1 \
  SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS=1 \
  SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy timeout -k 5 120 "$E" \
  -testdata -basedir "$BASE" -userdir "$U" -nosound -window \
  -condebug +map synth1 +exec padcheck.cfg >"$OUT/engine.stdout" 2>&1
rc=$?
LOG=$U/qconsole.log
[ -f "$LOG" ] || LOG=$U/data1/qconsole.log

fail=()
[ "$rc" = 0 ] || fail+=("exit status $rc")
grep -aq '^PADCHECK-DONE' "$LOG" 2>/dev/null || fail+=("never reached quit")
# Pad lines and joy_device readouts, split at the phase marker.  "opened"
# is a pad taken up by fallback or by joy_device, "connected" one taken up
# as it arrived.
pads=$(sed '/^PADCHECK-RAW/,$d' "$LOG" | grep -aE '^Gamepad (connected|opened|disconnected)|^  gyro: |^"joy_device" is |^PADCHECK-DEVICE')
got=$(printf '%s\n' "$pads" | sed '/^PADCHECK-DEVICE/,$d')
want='Gamepad connected: "Virtual DualSense" (PlayStation)
  gyro: enabled
Gamepad disconnected
Gamepad opened: "Virtual Xbox" (Xbox)
Gamepad disconnected'
[ "$got" = "$want" ] || fail+=("hotplug phase was:
$got
want:
$want")
# Both spellings of the gyro button are commands (Ironwail's +gyroaction
# beside our +gyroactive).
binds=$(sed -n '/^PADCHECK-BINDS/,/^PADCHECK-DONE/p' "$LOG" 2>/dev/null)
[ -n "$binds" ] || fail+=("never reached the binds phase")
printf '%s\n' "$binds" | grep -aq 'Unknown command' && fail+=("a gyro button spelling is not a command:
$binds")
got=$(printf '%s\n' "$pads" | sed '1,/^PADCHECK-DEVICE/d')
want='Gamepad connected: "Virtual DualSense" (PlayStation)
  gyro: enabled
"joy_device" is "0"
Gamepad opened: "Virtual Xbox" (Xbox)
"joy_device" is "1"
Gamepad disconnected
Gamepad opened: "Virtual DualSense" (PlayStation)
  gyro: enabled
"joy_device" is "0"
"joy_device" is "-1"
Gamepad opened: "Virtual DualSense" (PlayStation)
  gyro: enabled
Gamepad disconnected
"joy_device" is "0"'
[ "$got" = "$want" ] || fail+=("joy_device phase was:
$got
want:
$want")

# Key_Event appends binds after the cfg. The final GP_A press is what
# quits, so all queued binds (including synthesized -held) run first.
got=$(grep -aE '^Joystick (opened|closed)|^No active unmapped joystick|^  joyadvaxisv:|^"SPACE" = |^EDGE-' "$LOG" | sed 's/ *$//')
want='No active unmapped joystick (joystick 0)
Joystick opened: "Virtual Stick" (6 axes)
  joyadvaxisv: -0.500
Joystick closed
Joystick opened: "Virtual Stick" (6 axes)
Joystick closed
"SPACE" = "+jump"
EDGE-MAPPED
EDGE-DOWN
EDGE-AUX5
EDGE-UPHAT
EDGE-RIGHTHAT
EDGE-UP
EDGE-DOWN
EDGE-UP'
[ "$got" = "$want" ] || fail+=("unmapped joystick phase was:
$got
want:
$want")

if [ ${#fail[@]} -gt 0 ]; then
  printf 'FAIL: %s\n' "${fail[@]}"
  echo "log: $LOG"
  exit 1
fi
echo "PASS: mapped pad hotplug, gyro and joy_device; independent unmapped stick, JOY/AUX, hat and held-button release"
