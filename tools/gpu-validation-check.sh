#!/usr/bin/env bash
#
# gpu-validation-check.sh -- -gpu on lavapipe under the Vulkan validation
# layers: fail on any "Validation Error" (#340, docs/SDL_GPU_PLAN.md's
# "0 validation errors" rule), and on more "Validation Warning" lines than
# the warning baseline allows.
#
#   ./tools/gpu-validation-check.sh <engine> <basedir> [config ...]
#
# Each config is one engine start: -gpu -gpuheadless on Mesa's lavapipe (a
# CPU Vulkan driver, so no GPU is touched), the validation layers loaded,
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
# courtyard-fsaa4-bloom, courtyard-fsaa4-hdr and demo-session are the ones
# that catch SDL's defragmenter moving textures under the frame's open
# command buffer (patches/sdl3-vk-defrag-while-recording.patch): without the
# patch 22, 22 and 26-82 VUID-vkCmdDraw-None-09600 errors a run, 3 runs of 3;
# with it 0.  demo-session's map changes are what fragment memory enough on
# the demo data; demo1-fsaa4-bloom alone does not.
#
# Environment:
#   VK_ICD_FILENAMES  default: nixpkgs mesa's lavapipe ICD.  Set it only to
#                     another *software* ICD on a box whose GPU is off limits.
#   VK_LAYER_PATH     default: nixpkgs vulkan-validation-layers
#   FRAMES            frames per level (default 40, at host_framerate 1/72)
#   OUT               default: a mktemp dir, deleted unless KEEP=1; per
#                     config <name>.log (engine stdout/stderr, which carries
#                     the layer's messages) and summary.txt
#   GPU_VALIDATION_MAX_WARNINGS
#                     the most "Validation Warning" lines one config may log
#                     (default 0: with patches/sdl3-vk-3d-layercount.patch
#                     every config logs none; without it, 117 across the
#                     seven configs on retail data)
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
E=$(readlink -f "$1") BASEDIR=$(readlink -f "$2"); shift 2
[ -x "$E" ] || { echo "gpu-validation-check: $E is not an executable" >&2; exit 2; }
[ -d "$BASEDIR/data1" ] || { echo "gpu-validation-check: no data1 under $BASEDIR" >&2; exit 2; }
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
if [ -z "${VK_ICD_FILENAMES:-}" ]; then
  MESA=$(nix build nixpkgs#mesa --no-link --print-out-paths 2>/dev/null | head -1)
  VK_ICD_FILENAMES=$MESA/share/vulkan/icd.d/lvp_icd.x86_64.json
fi
[ -f "$VK_ICD_FILENAMES" ] || { echo "gpu-validation-check: no ICD at '$VK_ICD_FILENAMES'" >&2; exit 2; }
case $VK_ICD_FILENAMES in
  *nvidia*|*radeon*|*intel*) echo "gpu-validation-check: refusing a hardware ICD ($VK_ICD_FILENAMES)" >&2; exit 2;;
esac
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
  GAME=data1 ARGS=(-fsaa 4) CVARS=("r_bloom 1") RESTARTS=0
  case $1 in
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

if [ $# -gt 0 ]; then CONFIGS=("$@"); else
  CONFIGS=(demo1-fsaa4-bloom demo-session courtyard-fsaa4-bloom courtyard-fsaa4-hdr
           courtyard-fsaa0-bloom village1-fsaa4-bloom long-session)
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
row() { printf "%-22s %6s %7s %7s %5s  %s\n" "$@" | tee -a "$OUT/summary.txt"; }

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
  if [ -n "$missing" ]; then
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
    echo "echo VALIDATION-CHECK-DONE"; echo quit
  } > "$U/$GAME/valcheck.cfg"
  GA=(); [ "$GAME" != data1 ] && GA=(-game "$GAME")
  SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy timeout -k 5 600 "$E" \
    -gpu -gpuheadless +gpu_allow_software 1 +gpu_debug 1 \
    -basedir "$BASEDIR" -userdir "$U" "${GA[@]}" -nosound "${ARGS[@]}" \
    +map "${MAPS[0]}" +exec valcheck.cfg > "$OUT/$c.log" 2>&1
  rc=$?
  [ "${KEEP:-0}" = 1 ] || rm -rf "$U"
  ve=$(grep -c "Validation Error" "$OUT/$c.log")
  read -r vw va < <(warnings "$OUT/$c.log")
  totw=$((totw + vw))
  result=ok
  if [ "$ve" != 0 ]; then result="FAIL: $(top_ids "$OUT/$c.log" Error)"
  elif [ "$vw" -gt "$MAXW" ]; then result="FAIL: $vw warnings > $MAXW: $(top_ids "$OUT/$c.log" Warning)"
  elif [ "$rc" != 0 ] || ! grep -q "^VALIDATION-CHECK-DONE" "$OUT/$c.log"; then result="FAIL: did not reach quit"
  fi
  [ "$result" = ok ] || fail=1
  ran=$((ran + 1))
  row "$c" "$ve" "$vw" "$va" "$rc" "$result"
  [ "$result" = ok ] || grep -m1 -A2 -E "Validation (Error|Warning)" "$OUT/$c.log" | cut -c1-400 >&2
done
[ $ran -gt 0 ] || { echo "gpu-validation-check: no config had its data under $BASEDIR" >&2; fail=1; }
W="$totw counted warnings, max $MAXW a config"
if [ "${KEEP:-0}" = 1 ] || [ $fail = 1 ]; then echo "gpu-validation-check: $ran ran, $W, logs in $OUT"
else echo "gpu-validation-check: $ran ran, all clean, $W"; rm -rf "$OUT"; fi
exit $fail
