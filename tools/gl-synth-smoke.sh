#!/usr/bin/env bash
#
# gl-synth-smoke.sh -- the default GL renderer loads two maps and quits
# cleanly, on synthetic content, under Mesa's llvmpipe (GitHub #156).
#
#   tools/gl-synth-smoke.sh <hexenwail> [outdir]
#
# WHY.  #156's proposed CI rung -- launch, load a map, quit, exit 0, no
# Host_Error -- was blocked because the only map data was Raven's, which CI
# may not fetch or publish (uhexen2-3vmk).  tools/mk-synth-testgame.py has
# since become the way around that: an install with no Raven bytes in it,
# which ci.yml's gpu-validation job already runs under -gpu.  Nothing ran the
# DEFAULT renderer on it, so a GL shader that fails to link, or a map load
# that Host_Errors on the GL path, reached master unseen.  This is that rung.
#
# The engine runs offscreen (SDL_VIDEODRIVER=offscreen) through Mesa's EGL
# and llvmpipe from the flake's nixpkgs, not the host's driver, so a GPU-less
# runner and a desktop with an NVIDIA card run the same software path.  It
# loads synth1, changes level to synth2, prints renderer_status after each,
# and quits.  PASS needs all of:
#   - exit status 0 and the end marker (it reached quit);
#   - GL_RENDERER is llvmpipe (it really ran on Mesa);
#   - two map loads (two "World VBO:" lines);
#   - two renderer_status lines, neither reporting a FAILED program;
#   - the 800x600 it asked for (Video Mode Set): the offscreen driver lists
#     no display modes, and once capped every headless run at 640x480
#     unless -force was given, silently;
#   - no Host_Error, no Sys_Error, no "GL error".
#
# Environment: UTILS_BIN (default: nix build .#utils), MESA (default: nix
# build --inputs-from . nixpkgs#mesa). Set SYNTH_BASE for an already built
# synthetic install (e.g. inside a clean distribution without Nix or Python).
set -u

[ $# -ge 1 ] || { sed -n '3,6p' "$0" >&2; exit 2; }
E=$(readlink -f "$1")
[ -x "$E" ] || { echo "gl-synth-smoke: $1 is not an executable" >&2; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${2:-$(mktemp -d "${TMPDIR:-/tmp}/gl-synth-smoke.XXXXXX")}
mkdir -p "$OUT"; OUT=$(readlink -f "$OUT")

MESA=${MESA:-$(cd "$HERE/.." && nix build --inputs-from . nixpkgs#mesa --no-link --print-out-paths 2>/dev/null | head -1)}
VENDOR=$MESA/share/glvnd/egl_vendor.d/50_mesa.json
[ -f "$VENDOR" ] || { echo "gl-synth-smoke: no Mesa EGL vendor file at $VENDOR (set MESA=)" >&2; exit 2; }

BASE=${SYNTH_BASE:-$OUT/synth-base}
if [ -z "${SYNTH_BASE:-}" ]; then
  UTILS_BIN=${UTILS_BIN:-$(nix build "$HERE/..#utils" --no-link --print-out-paths 2>/dev/null | head -1)/bin}
  python3 "$HERE/mk-synth-testgame.py" "$BASE" --utils "$UTILS_BIN" >"$OUT/synth-build.log" 2>&1 \
    || { echo "gl-synth-smoke: mk-synth-testgame.py failed; see $OUT/synth-build.log" >&2; exit 2; }
fi

U=$OUT/userdir
mkdir -p "$U/data1"
W='wait;wait;wait;wait;wait;wait;wait;wait;wait;wait'
printf '%s\n' "$W" renderer_status 'changelevel synth2' "$W" renderer_status \
  'echo GLSMOKE-DONE' quit > "$U/data1/glsmoke.cfg"

env -u LD_LIBRARY_PATH __EGL_VENDOR_LIBRARY_FILENAMES="$VENDOR" LIBGL_ALWAYS_SOFTWARE=1 \
  SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy timeout -k 5 300 "$E" \
  -testdata -basedir "$BASE" -userdir "$U" -nosound -window -width 800 -height 600 \
  -condebug +map synth1 +exec glsmoke.cfg >"$OUT/engine.stdout" 2>&1
rc=$?
LOG=$U/qconsole.log
[ -f "$LOG" ] || LOG=$U/data1/qconsole.log

fail=()
[ "$rc" = 0 ] || fail+=("exit status $rc")
grep -aq '^GLSMOKE-DONE' "$LOG" 2>/dev/null || fail+=("never reached quit")
grep -aq 'GL_RENDERER: llvmpipe' "$LOG" 2>/dev/null || fail+=("not on llvmpipe: $(grep -am1 GL_RENDERER "$LOG" 2>/dev/null)")
grep -aq '^Video Mode Set : 800x600' "$LOG" 2>/dev/null \
  || fail+=("asked for 800x600, got: $(grep -am1 'Video Mode Set' "$LOG" 2>/dev/null)")
n=$(grep -ac '^World VBO:' "$LOG" 2>/dev/null); [ "${n:-0}" = 2 ] || fail+=("${n:-0} map loads, want 2")
n=$(grep -ac '^\[RENDERER\] shaders:' "$LOG" 2>/dev/null); [ "${n:-0}" = 2 ] || fail+=("${n:-0} renderer_status lines, want 2")
grep -a '^\[RENDERER\] shaders:' "$LOG" 2>/dev/null | grep -q FAILED \
  && fail+=("a shader program failed: $(grep -a '^\[RENDERER\] shaders:' "$LOG" | grep -m1 FAILED)")
bad=$(grep -aE 'Host_Error|Sys_Error|FATAL ERROR|GL error' "$LOG" 2>/dev/null | head -1)
[ -z "$bad" ] || fail+=("$bad")

if [ ${#fail[@]} -gt 0 ]; then
  printf 'FAIL: %s\n' "${fail[@]}"
  echo "log: $LOG"
  cat "$OUT/engine.stdout" >&2
  exit 1
fi
echo "PASS: the GL renderer loaded synth1 and synth2 on llvmpipe, every shader linked, clean quit"
