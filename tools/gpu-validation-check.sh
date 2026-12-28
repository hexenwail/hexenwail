#!/usr/bin/env bash
#
# gpu-validation-check.sh -- -gpu on lavapipe under the Vulkan validation
# layers: fail on any "Validation Error" (#340, docs/SDL_GPU_PLAN.md's
# "0 validation errors" rule), and on more "Validation Warning" lines than
# the warning baseline allows.
#
#   ./tools/gpu-validation-check.sh <engine> <basedir> [config ...]
#   ./tools/gpu-validation-check.sh <engine> --synth [config ...]
#
# Each config is one engine start: -gpu on Mesa's lavapipe (a
# CPU Vulkan driver, so no GPU is touched; GPU_VALIDATION_HARDWARE=1 below
# runs it on the real NVIDIA driver instead), the validation layers loaded,
# a fresh -userdir, host_framerate pinned, a few frames, quit.  A config
# whose game data <basedir> lacks is SKIPPED, not failed, so the script runs
# against the free demo data (nix build .#demodata, basedir
# result/share/hexenwail) as well as a retail install.  The default list:
#
#   demo1-fsaa4-bloom     demo1, -fsaa 4, r_bloom 1              (demo data)
#   demo-session          demo1, demo2, demo1, demo3, demo2, 2x vid_restart,
#                         -fsaa 4, r_bloom 1                     (demo data)
#   courtyard-fsaa4-bloom Storm over Thyrion's courtyard, -fsaa 4, r_bloom 1
#   courtyard-fsaa4-hdr   the same with r_hdr 1 instead of bloom
#   courtyard-fsaa0-bloom the same at -fsaa 0
#   village1-fsaa4-bloom  retail village1, -fsaa 4, r_bloom 1
#   long-session          demo1, demo2, changelevel village1, 2x vid_restart,
#                         -fsaa 4, r_bloom 1                     (retail data1)
#
# --synth runs on no game data at all, so CI can run it: it writes a synthetic
# install with tools/mk-synth-testgame.py into the output dir and starts the
# engine with -testdata, its opt-in for that content.  Its default list:
#
#   synth-fsaa0-bloom     synth1 (lit room, translucent *rtex078 pool,
#                         translucent func_wall and models, sky, sprites,
#                         animated light styles, a dynamic light), -fsaa 0,
#                         r_bloom 1
#   synth-fsaa4-bloom     the same at -fsaa 4
#   synth-fsaa0-hdr       synth1, -fsaa 0, r_hdr 1
#   synth-fsaa4-hdr       synth1, -fsaa 4, r_hdr 1
#   synth-fsaa4-autoexp   the same with r_hdr_irisadaptation 1 (#1304 P1)
#   synth-oit0 synth-oit1 synth-oit2
#                         synth1, -fsaa 4, r_bloom 1, r_oit 0 / 1 / 2
#   synth-oit2-fsaa0      synth1, -fsaa 0, r_oit 2
#   synth-session         synth1, changelevel synth2, map synth1,
#                         changelevel synth2, 2x vid_restart, -fsaa 4,
#                         r_bloom 1, r_oit 1
#
# A synth config also fails unless the log shows the TEST DATA MODE banner,
# "gpu_unrouted: 0 routed calls the SDL_GPU backend did not handle",
# renderer_status reporting postprocess=ready, every shader ok, 0 draws and 0
# dispatches dropped and 0 mismatched texture creates, and no Host_Error or
# placeholder model (the install ships every file it uses).  The other
# configs are not held to these: on retail data they are not established.
#
# courtyard-fsaa4-bloom, courtyard-fsaa4-hdr and demo-session are the ones
# that catch SDL's defragmenter moving textures under the frame's open
# command buffer under -gpuheadless (VUID-vkCmdDraw-None-09600, #835).
# demo-session's map changes are what fragment memory enough on
# the demo data; demo1-fsaa4-bloom alone does not.
#
# Environment:
#   VK_ICD_FILENAMES  default: nixpkgs mesa's lavapipe ICD, or with
#                     GPU_VALIDATION_HARDWARE=1 the NixOS NVIDIA ICD,
#                     /run/opengl-driver/share/vulkan/icd.d/nvidia_icd.json.
#                     An ICD whose path names nvidia, radeon or intel is
#                     refused unless GPU_VALIDATION_HARDWARE=1.
#   GPU_VALIDATION_HARDWARE
#                     1: allow a hardware ICD, so the check runs on a real
#                     driver (lavapipe cannot show what one does).  Default
#                     unset: software only, for CI and boxes whose GPU is
#                     off limits.  The run is short, but it does take VRAM.
#                     The default -gpuheadless mode needs no surface, even
#                     on drivers without VK_EXT_headless_surface.
#   GPU_VALIDATION_SWAPCHAIN
#                     1: claim the offscreen window like a normal -gpu run.
#                     Requires VK_EXT_headless_surface (e.g. lavapipe).
#   GPU_VALIDATION_JOBS
#                     1 (default): serial.  2 or 4: run that many distinct
#                     --synth configs at once on software (Bash 5.1+).
#                     Start synth-session first; report in completion order.
#   VK_LAYER_PATH     default: nixpkgs vulkan-validation-layers
#   FRAMES            frames per level (default 40, at host_framerate 1/72)
#   UTILS_BIN         --synth only: the directory holding qbsp, vis, light
#                     and hcc (default: nix build .#utils)
#   SYNTH_BASEDIR     --synth only: an install mk-synth-testgame.py already
#                     wrote, used instead of writing one (UTILS_BIN unused)
#   OUT               default: a mktemp dir, deleted unless KEEP=1; per
#                     config <name>.log (engine stdout/stderr, which carries
#                     the layer's messages) and summary.txt
#   GPU_VALIDATION_MAX_WARNINGS
#                     the most "Validation Warning" lines one config may log
#                     (default 0)
#   GPU_VALIDATION_WARN_ALLOW
#                     extended regex (grep -E).  A warning line it matches,
#                     e.g. a known-benign message id such as
#                     'WARNING-VkImageSubresourceRange-layerCount-compatibility',
#                     goes in the summary's allowed column and is not counted
#                     against GPU_VALIDATION_MAX_WARNINGS.  Default: none.
#
# summary.txt's valwarn column is each config's counted warnings, allowed its
# allowlisted ones; a config fails when valwarn > GPU_VALIDATION_MAX_WARNINGS.
#
# Exit status: 0 when every config that ran logged 0 validation errors, no
# more counted warnings than the baseline, and quit cleanly; 1 otherwise; 2
# on bad usage.
set -u
[ $# -ge 2 ] || { sed -n '2,/^set -u$/{/^set -u$/!p}' "$0"; exit 2; }
E=$(readlink -f "$1") SYNTH=0
if [ "$2" = --synth ]; then SYNTH=1 BASEDIR=; else BASEDIR=$(readlink -f "$2"); fi
shift 2
[ -x "$E" ] || { echo "gpu-validation-check: $E is not an executable" >&2; exit 2; }
[ $SYNTH = 1 ] || [ -d "$BASEDIR/data1" ] || { echo "gpu-validation-check: no data1 under $BASEDIR" >&2; exit 2; }
FRAMES=${FRAMES:-40}
MAXW=${GPU_VALIDATION_MAX_WARNINGS:-0} ALLOW=${GPU_VALIDATION_WARN_ALLOW:-}
case $MAXW in
  ''|*[!0-9]*) echo "gpu-validation-check: GPU_VALIDATION_MAX_WARNINGS='$MAXW' is not a count" >&2; exit 2;;
esac
if [ -n "$ALLOW" ]; then
  grep -qE -- "$ALLOW" </dev/null; [ $? -le 1 ] \
    || { echo "gpu-validation-check: GPU_VALIDATION_WARN_ALLOW='$ALLOW' is not a grep -E regex" >&2; exit 2; }
fi

unset LD_LIBRARY_PATH	# this box's value breaks the nix-built engine's driver loading
PRESENT=-gpuheadless
[ "${GPU_VALIDATION_SWAPCHAIN:-0}" = 1 ] && PRESENT=-window
HW=${GPU_VALIDATION_HARDWARE:-0}
case $HW in
  0|1) ;;
  *) echo "gpu-validation-check: GPU_VALIDATION_HARDWARE='$HW' is not 0 or 1" >&2; exit 2;;
esac
JOBS=${GPU_VALIDATION_JOBS:-1}
case $JOBS in
  1) ;;
  2|4) if [ "$SYNTH" != 1 ] || [ "$HW" != 0 ]; then
         echo "gpu-validation-check: parallel jobs require --synth on software" >&2; exit 2
       fi;;
  *) echo "gpu-validation-check: GPU_VALIDATION_JOBS='$JOBS' is not 1, 2 or 4" >&2; exit 2;;
esac
if [ -z "${VK_ICD_FILENAMES:-}" ] && [ "$HW" = 1 ]; then
  VK_ICD_FILENAMES=/run/opengl-driver/share/vulkan/icd.d/nvidia_icd.json
elif [ -z "${VK_ICD_FILENAMES:-}" ]; then
  MESA=$(nix build nixpkgs#mesa --no-link --print-out-paths 2>/dev/null | head -1)
  VK_ICD_FILENAMES=$MESA/share/vulkan/icd.d/lvp_icd.x86_64.json
fi
[ -f "$VK_ICD_FILENAMES" ] || { echo "gpu-validation-check: no ICD at '$VK_ICD_FILENAMES'" >&2; exit 2; }
case $VK_ICD_FILENAMES in
  *nvidia*|*radeon*|*intel*) [ "$HW" = 1 ] || {
    echo "gpu-validation-check: refusing a hardware ICD ($VK_ICD_FILENAMES); GPU_VALIDATION_HARDWARE=1 allows it" >&2
    exit 2; };;
esac
echo "gpu-validation-check: ICD $VK_ICD_FILENAMES"
if [ -z "${VK_LAYER_PATH:-}" ]; then
  VL=$(nix build nixpkgs#vulkan-validation-layers --no-link --print-out-paths 2>/dev/null | head -1)
  VK_LAYER_PATH=$VL/share/vulkan/explicit_layer.d
fi
[ -f "$VK_LAYER_PATH/VkLayer_khronos_validation.json" ] \
  || { echo "gpu-validation-check: no validation layer under '$VK_LAYER_PATH'" >&2; exit 2; }
export VK_ICD_FILENAMES VK_LAYER_PATH
export VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation
# every error, not the first ten of each VUID, so the counts mean something
export VK_LAYER_ENABLE_MESSAGE_LIMIT=0

if [ -n "${OUT:-}" ]; then mkdir -p "$OUT"; OUT=$(readlink -f "$OUT"); KEEP=1
else OUT=$(mktemp -d "${TMPDIR:-/tmp}/gpu-validation.XXXXXX"); fi

if [ $SYNTH = 1 ] && [ -n "${SYNTH_BASEDIR:-}" ]; then
  BASEDIR=$(readlink -f "$SYNTH_BASEDIR")
  [ -f "$BASEDIR/data1/hexenwail-testdata.txt" ] \
    || { echo "gpu-validation-check: SYNTH_BASEDIR=$SYNTH_BASEDIR has no data1/hexenwail-testdata.txt" >&2; exit 2; }
elif [ $SYNTH = 1 ]; then
  if [ -z "${UTILS_BIN:-}" ]; then
    UTILS_BIN=$(nix build "$(dirname "$0")/..#utils" --no-link --print-out-paths 2>/dev/null | head -1)/bin
  fi
  BASEDIR=$OUT/synth-base
  rm -rf "$BASEDIR"
  python3 "$(dirname "$0")/mk-synth-testgame.py" "$BASEDIR" --utils "$UTILS_BIN" >"$OUT/synth-build.log" 2>&1 \
    || { echo "gpu-validation-check: mk-synth-testgame.py failed:" >&2; cat "$OUT/synth-build.log" >&2; exit 2; }
fi

# has_map <game> <map>: the map is in <basedir>/<game>'s paks or maps/
has_map() {
  [ -d "$BASEDIR/$1" ] || return 1
  [ -f "$BASEDIR/$1/maps/$2.bsp" ] && return 0
  python3 -I - "$BASEDIR/$1" "maps/$2.bsp" <<'PY'
import glob, os, struct, sys
d, want = sys.argv[1], sys.argv[2].encode()
for pak in glob.glob(os.path.join(d, "pak*.pak")):
    with open(pak, "rb") as f:
        magic, off, size = struct.unpack("<4sii", f.read(12))
        if magic != b"PACK":
            continue
        f.seek(off)
        for _ in range(size // 64):
            if f.read(64)[:56].split(b"\0")[0].lower() == want:
                sys.exit(0)
sys.exit(1)
PY
}

# config <name> -> GAME, MAPS (levels in order; the first is +map, later
# ones are console commands), ARGS, CVARS
config() {
  GAME=data1 ARGS=(-fsaa 4) CVARS=("r_bloom 1") RESTARTS=0 TESTDATA=0
  case $1 in
    synth-*) TESTDATA=1 MAPS=(synth1);;&
    synth-fsaa0-bloom)     ARGS=(-fsaa 0);;
    synth-fsaa4-bloom)     ;;
    synth-fsaa0-hdr)       ARGS=(-fsaa 0) CVARS=("r_hdr 1");;
    synth-fsaa4-hdr)       CVARS=("r_hdr 1");;
    synth-fsaa4-autoexp)   CVARS=("r_hdr 1" "r_hdr_irisadaptation 1");;
    synth-oit[012])        CVARS=("r_bloom 1" "r_oit ${1#synth-oit}");;
    synth-oit2-fsaa0)      ARGS=(-fsaa 0) CVARS=("r_oit 2");;
    synth-session)         MAPS=(synth1 "changelevel synth2" "map synth1" "changelevel synth2")
                           CVARS=("r_bloom 1" "r_oit 1") RESTARTS=2;;
    synth-*)               return 1;;
    demo1-fsaa4-bloom)     MAPS=(demo1);;
    demo-session)          MAPS=(demo1 "map demo2" "map demo1" "map demo3" "map demo2"); RESTARTS=2;;
    courtyard-fsaa4-bloom) GAME=sot MAPS=(courtyard);;
    courtyard-fsaa4-hdr)   GAME=sot MAPS=(courtyard) CVARS=("r_hdr 1");;
    courtyard-fsaa0-bloom) GAME=sot MAPS=(courtyard) ARGS=(-fsaa 0);;
    village1-fsaa4-bloom)  MAPS=(village1);;
    long-session)          MAPS=(demo1 "map demo2" "changelevel village1"); RESTARTS=2;;
    *) return 1;;
  esac
}

if [ $# -gt 0 ]; then CONFIGS=("$@")
elif [ $SYNTH = 1 ]; then
  CONFIGS=(synth-fsaa0-bloom synth-fsaa4-bloom synth-fsaa0-hdr synth-fsaa4-hdr synth-fsaa4-autoexp
           synth-oit0 synth-oit1 synth-oit2 synth-oit2-fsaa0 synth-session)
else
  CONFIGS=(demo1-fsaa4-bloom demo-session courtyard-fsaa4-bloom courtyard-fsaa4-hdr
           courtyard-fsaa0-bloom village1-fsaa4-bloom long-session)
fi

if [ "$JOBS" -gt 1 ]; then
  if (( BASH_VERSINFO[0] * 100 + BASH_VERSINFO[1] < 501 )); then
    echo "gpu-validation-check: parallel jobs require Bash 5.1 or newer" >&2; exit 2
  fi
  # Each name owns one log and userdir. Check the whole queue before launch.
  declare -A seen=()
  queue=()
  for c in "${CONFIGS[@]}"; do
    if ! config "$c" || [ "$TESTDATA" != 1 ]; then
      echo "gpu-validation-check: expected a synthetic config, got $c" >&2; exit 2
    fi
    [ -z "${seen[$c]:-}" ] || { echo "gpu-validation-check: duplicate config $c" >&2; exit 2; }
    seen[$c]=1
    if [ "$c" = synth-session ]; then queue=("$c" "${queue[@]}"); else queue+=("$c"); fi
  done
  CONFIGS=("${queue[@]}")
fi

waits() { local i; for ((i = 0; i < FRAMES; i++)); do echo wait; done; }

# warnings <log>: "<counted> <allowed>" for the log's warning lines
warnings() {
  local all allowed=0
  all=$(grep -c "Validation Warning" "$1")
  [ -n "$ALLOW" ] && allowed=$(grep "Validation Warning" "$1" | grep -cE -- "$ALLOW")
  echo "$((all - allowed)) $allowed"
}
# top_ids <log> <Error|Warning>: the three commonest message ids, "id xN"
top_ids() {
  grep -o "Validation $2: \[ [A-Za-z0-9_-]*" "$1" | cut -d' ' -f4 | sort | uniq -c | sort -rn | head -3 \
    | awk '{printf "%s%s x%s", (NR > 1 ? " " : ""), $2, $1}'
}
# unhealthy <log>: print what a synth run's own reports say is wrong and
# succeed, or print nothing and fail.  The lines are the engine's
# renderer_status and gpu_unrouted output (gl_vidsdl.c, rg_device.c).
unhealthy() {
  local l=$1 bad=()
  grep -q '^\*\*\* TEST DATA MODE' "$l" || bad+=("no TEST DATA MODE banner")
  grep -q '^gpu_unrouted: 0 routed calls the SDL_GPU backend did not handle' "$l" \
    || bad+=("$(grep -m1 '^gpu_unrouted: .* routed calls' "$l" || echo "no gpu_unrouted report")")
  grep -q '^\[RENDERER\] postprocess=ready' "$l" || bad+=("postprocess not ready")
  grep -q '^\[RENDERER\] shaders: ' "$l" || bad+=("no shader report")
  grep '^\[RENDERER\] shaders: ' "$l" | grep -qE '=(fail|missing|FAIL)' && bad+=("a shader failed")
  grep -q '^\[RENDERER\] SDL_GPU frame: .* 0 draws dropped' "$l" || bad+=("draws dropped")
  grep -q '^\[RENDERER\] SDL_GPU last frame: .* 0 dispatches dropped' "$l" || bad+=("dispatches dropped")
  grep -q '^\[RENDERER\] texture-create calls naming a texture other than the one bound: 0$' "$l" \
    || bad+=("mismatched texture creates")
  grep -q 'Host_Error' "$l" && bad+=("$(grep -m1 Host_Error "$l")")
  grep -q 'using placeholder' "$l" && bad+=("$(grep -m1 'using placeholder' "$l")")
  [ ${#bad[@]} -gt 0 ] || return 1
  local IFS=';'; echo "${bad[*]}"
}
row() { printf "%-22s %6s %7s %7s %5s  %s\n" "$@" | tee -a "$OUT/summary.txt"; }

# Only the parent checks logs and updates the summary and totals.
finish_config() {
  local c=$1 rc=$2 ve vw va result h
  [ "${KEEP:-0}" = 1 ] || rm -rf "$OUT/u-$c"
  ve=$(grep -c "Validation Error" "$OUT/$c.log")
  read -r vw va < <(warnings "$OUT/$c.log")
  totw=$((totw + vw))
  result=ok
  if [ "$ve" != 0 ]; then result="FAIL: $(top_ids "$OUT/$c.log" Error)"
  elif [ "$vw" -gt "$MAXW" ]; then result="FAIL: $vw warnings > $MAXW: $(top_ids "$OUT/$c.log" Warning)"
  elif [ "$rc" != 0 ] || ! grep -q "^VALIDATION-CHECK-DONE" "$OUT/$c.log"; then result="FAIL: did not reach quit"
  elif [ $TESTDATA = 1 ] && h=$(unhealthy "$OUT/$c.log"); then result="FAIL: $h"
  fi
  [ "$result" = ok ] || fail=1
  ran=$((ran + 1))
  row "$c" "$ve" "$vw" "$va" "$rc" "$result"
  [ "$result" = ok ] || grep -m1 -A2 -E "Validation (Error|Warning)" "$OUT/$c.log" | cut -c1-400 >&2
}

if [ "$JOBS" -gt 1 ]; then
  declare -A running=()
  # Forward cancellation to the outstanding timeout processes.
  trap 'if ((${#running[@]})); then kill "${!running[@]}" 2>/dev/null; wait; fi' EXIT
fi
reap() {
  local pid rc
  wait -n -p pid "${!running[@]}"
  rc=$?
  finish_config "${running[$pid]}" "$rc"
  unset 'running[$pid]'
}

fail=0 ran=0 totw=0
: > "$OUT/summary.txt"
row config valerr valwarn allowed rc result
for c in "${CONFIGS[@]}"; do
  config "$c" || { echo "gpu-validation-check: unknown config $c" >&2; exit 2; }
  missing=
  for m in "${MAPS[@]}"; do
    m=${m##* }
    has_map "$GAME" "$m" || missing+=" $GAME/$m"
  done
  if [ -n "$missing" ] && [ $TESTDATA = 1 ]; then
    # the synthetic install is ours: a map it lacks is a broken generator
    row "$c" - - - - "FAIL (no$missing)"; fail=1
    continue
  elif [ -n "$missing" ]; then
    row "$c" - - - - "SKIP (no$missing)"
    continue
  fi
  U="$OUT/u-$c"; rm -rf "$U"; mkdir -p "$U/$GAME"
  {
    echo "host_framerate 0.013888889"; echo "vid_vsync 0"; echo "host_maxfps 0"
    printf '%s\n' "${CVARS[@]}"
    waits
    for m in "${MAPS[@]:1}"; do echo "$m"; waits; done
    for ((r = 0; r < RESTARTS; r++)); do echo vid_restart; waits; done
    if [ $TESTDATA = 1 ]; then echo renderer_status; echo gpu_unrouted; fi
    echo "echo VALIDATION-CHECK-DONE"; echo quit
  } > "$U/$GAME/valcheck.cfg"
  GA=(); [ "$GAME" != data1 ] && GA=(-game "$GAME")
  [ $TESTDATA = 1 ] && GA+=(-testdata)
  cmd=(env SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy timeout -k 5 600 "$E"
    -gpu "$PRESENT" +gpu_allow_software 1 +gpu_debug 1
    -basedir "$BASEDIR" -userdir "$U" "${GA[@]}" -nosound "${ARGS[@]}"
    +map "${MAPS[0]}" +exec valcheck.cfg)
  if [ "$JOBS" = 1 ]; then
    "${cmd[@]}" > "$OUT/$c.log" 2>&1
    finish_config "$c" "$?"
  else
    "${cmd[@]}" > "$OUT/$c.log" 2>&1 &
    running[$!]=$c
    if [ "${#running[@]}" -eq "$JOBS" ]; then reap; fi
  fi
done
if [ "$JOBS" -gt 1 ]; then
  while [ "${#running[@]}" -gt 0 ]; do reap; done
fi
[ $ran -gt 0 ] || { echo "gpu-validation-check: no config had its data under $BASEDIR" >&2; fail=1; }
W="$totw counted warnings, max $MAXW a config"
if [ "${KEEP:-0}" = 1 ] || [ $fail = 1 ]; then echo "gpu-validation-check: $ran ran, $W, logs in $OUT"
else echo "gpu-validation-check: $ran ran, all clean, $W"; rm -rf "$OUT"; fi
exit $fail
