#!/usr/bin/env bash
#
# gpu-mapsweep.sh -- every map of a game under -gpu, against GL (#340).
#
# The per-feature sweeps (tools/sweep-*-gpu.steps) each look hard at one
# path on one or two maps.  This one looks once at every map: it loads each
# map in its own engine start, -gpu on the Vulkan validation layers, then GL,
# lets a fixed number of fixed-length frames run, screenshots the spawn view,
# and asks the backend what it could not do.  A map that drew something no
# feature sweep met (a texture shape, a model, an entity effect, a sky)
# shows up here as one of:
#
#   VALERR   validation errors logged under -gpu (must be 0)
#   UNROUTED raw GL calls that reached the null table, or calls the backend
#            refused (gpu_unrouted; must be none)
#   DROPPED  draws or compute the backend dropped (renderer_status)
#   CRASH    the -gpu start did not reach the screenshot
#   PSNR     -gpu's spawn view against GL's below PSNR_MIN dB
#
#   ./tools/gpu-mapsweep.sh <engine> [map ...]      (default: every map in GAME's paks)
#
#   BASEDIR  game data (default ~/hexen2); read only: every start gets its own
#            -userdir under OUT, deleted unless KEEP=1
#   GAME     data1 (default), portals, or a mod directory
#   OUT      default ./gpu-mapsweep-out: summary.txt, and per map the two
#            shots and the -gpu log's findings
#   FRAMES   frames to run before the shot (default 120, at host_framerate
#            1/72 so both sides stop at the same game time)
#   PSNR_MIN default 30 dB.  This flags a map for a look, it does not judge
#            it: monsters are frozen (notarget, god, sv_freezenonclients) and
#            the viewmodel and notify text hidden, but the sky scroll and the
#            liquid warp run on realtime, which host_framerate does not fix
#            (gl_warp.c), and the player's starting health is random.  On the
#            first full run (2026-12-02) every map under 30 dB differed only
#            in sky, lava or water and the HUD's health digits.
#   VK_LAYER_PATH  defaults to nixpkgs' vulkan-validation-layers
#
# Needs a real GPU (the build box's Tesla P4): -gpu runs -gpuheadless, GL
# runs SDL's offscreen driver, neither needs a display.  Run from a nix shell
# with imagemagick (magick) for the PSNR column; without it that column is "-".
set -u
[ $# -ge 1 ] || { sed -n '2,40p' "$0"; exit 2; }
E=$(readlink -f "$1"); shift
BASEDIR=$(readlink -f "${BASEDIR:-$HOME/hexen2}") GAME=${GAME:-data1}
OUT=${OUT:-./gpu-mapsweep-out} FRAMES=${FRAMES:-120} PSNR_MIN=${PSNR_MIN:-30}
rm -rf "$OUT"; mkdir -p "$OUT"; OUT=$(readlink -f "$OUT")
unset LD_LIBRARY_PATH	# this box's value breaks the nix-built engine's driver loading
export VK_ICD_FILENAMES=${VK_ICD_FILENAMES:-/run/opengl-driver/share/vulkan/icd.d/nvidia_icd.json}
export __EGL_VENDOR_LIBRARY_FILENAMES=${__EGL_VENDOR_LIBRARY_FILENAMES:-/run/opengl-driver/share/glvnd/egl_vendor.d/10_nvidia.json}
if [ -z "${VK_LAYER_PATH:-}" ]; then
  VL=$(nix build nixpkgs#vulkan-validation-layers --no-link --print-out-paths 2>/dev/null)
  [ -n "$VL" ] && export VK_LAYER_PATH=$VL/share/vulkan/explicit_layer.d
fi
[ -n "${VK_LAYER_PATH:-}" ] || echo "gpu-mapsweep: no validation layers, VALERR will read 0" >&2
export VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation

# The maps: every maps/*.bsp in GAME's pak files and loose maps/ directory.
if [ $# -gt 0 ]; then MAPS=("$@"); else
  mapfile -t MAPS < <(python3 -I - "$BASEDIR/$GAME" <<'PY'
import glob, os, struct, sys
d, names = sys.argv[1], set()
for pak in sorted(glob.glob(os.path.join(d, "pak*.pak"))):
    with open(pak, "rb") as f:
        magic, off, size = struct.unpack("<4sii", f.read(12))
        if magic != b"PACK":
            continue
        f.seek(off)
        for _ in range(size // 64):
            name = f.read(64)[:56].split(b"\0")[0].decode("latin-1")
            if name.startswith("maps/") and name.endswith(".bsp"):
                names.add(name[5:-4])
for p in glob.glob(os.path.join(d, "maps", "*.bsp")):
    names.add(os.path.basename(p)[:-4])
print("\n".join(sorted(names)))
PY
)
fi
[ ${#MAPS[@]} -gt 0 ] || { echo "gpu-mapsweep: no maps in $BASEDIR/$GAME" >&2; exit 1; }
echo "gpu-mapsweep: ${#MAPS[@]} maps of $GAME, $FRAMES frames each, out $OUT"

run() {	# run <map> <gpu: 0|1>  -> leaves $OUT/<map>/<side>.png and .log
  local map=$1 gpu=$2 side=gl U shot log
  [ "$gpu" = 1 ] && side=gpu
  U="$OUT/u-$map-$side"; rm -rf "$U"; mkdir -p "$U/$GAME" "$OUT/$map"
  {
    echo "host_framerate 0.013888889"; echo "vid_vsync 0"; echo "host_maxfps 0"
    echo "cl_screenshotname sweep"; echo "gpu_unrouted reset"
    # game state that differs between two starts, not the renderer
    echo "r_drawviewmodel 0"; echo "con_notifytime 0"; echo "crosshair 0"
    echo "notarget"; echo "god"; echo "sv_freezenonclients 1"
    for _ in $(seq "$FRAMES"); do echo wait; done
    echo "echo SWEEP-SHOT"; echo screenshot; echo wait; echo wait
    echo "echo SWEEP-REPORT-BEGIN"; echo gpu_unrouted; echo renderer_status
    echo "echo SWEEP-REPORT-END"; echo quit
  } > "$U/$GAME/sweep.cfg"
  local args=(-basedir "$BASEDIR" -userdir "$U" -fsaa 0 -nosound -condebug +map "$map" +exec sweep.cfg)
  [ "$GAME" != data1 ] && args=(-game "$GAME" "${args[@]}")
  [ "$gpu" = 1 ] && args=(-gpu -gpuheadless +gpu_debug 1 "${args[@]}")
  SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy timeout -k 5 300 "$E" "${args[@]}" > "$U/stdout" 2>&1
  echo $? > "$OUT/$map/$side.rc"
  log=$(find "$U" -name qconsole.log | head -1)
  { [ -n "$log" ] && cat "$log"; echo "---- stdout"; cat "$U/stdout"; } > "$OUT/$map/$side.log"
  shot=$(find "$U" -name 'sweep*.png' | head -1)
  [ -n "$shot" ] && cp "$shot" "$OUT/$map/$side.png"
  [ "${KEEP:-0}" = 1 ] || rm -rf "$U"
}

has_magick=0; command -v magick >/dev/null && has_magick=1
printf "%-12s %6s %8s %7s %6s %7s  %s\n" map valerr unrouted dropped crash psnr flag | tee "$OUT/summary.txt"
for m in "${MAPS[@]}"; do
  run "$m" 1; run "$m" 0
  L="$OUT/$m/gpu.log"
  ve=$(grep -c "Validation Error" "$L")
  # The first report only: the log is qconsole.log then stdout, both
  # carrying it.  gpu_unrouted prints one "<count>  gl<Name>" line per entry
  # point the null table answered, then the count of routed calls the backend
  # did not handle.  glGetError is the one expected null-table call (the
  # shared code's error checks, answered GL_NO_ERROR).
  R=$(awk '/SWEEP-REPORT-BEGIN/{on=1} on{print} /SWEEP-REPORT-END/{exit}' "$L")
  un=$(grep -E "^ *[0-9]+ +gl[A-Z]" <<< "$R" | grep -vc " glGetError$")
  nh=$(grep -oE "[0-9]+ routed calls the SDL_GPU backend did not handle" <<< "$R" | cut -d' ' -f1)
  un=$((un + ${nh:-0}))
  # renderer_status's own drop counters: draws, dispatches, compute
  dr=$(grep -oE "[0-9]+ (draws|dispatches) dropped|[0-9]+ dropped" <<< "$R" | awk '{s+=$1} END{print s+0}')
  crash=no; [ -f "$OUT/$m/gpu.png" ] || crash=yes
  ps=-
  if [ $has_magick = 1 ] && [ $crash = no ] && [ -f "$OUT/$m/gl.png" ]; then
    ps=$(magick compare -metric PSNR "$OUT/$m/gpu.png" "$OUT/$m/gl.png" null: 2>&1 | awk '{print $1}')
  fi
  flag=""
  [ "$ve" != 0 ] && flag+="VALERR "
  [ "$un" != 0 ] && flag+="UNROUTED "
  [ "$dr" != 0 ] && flag+="DROPPED "
  [ $crash = yes ] && flag+="CRASH "
  case $ps in -|inf) ;; *) awk -v p="$ps" -v m="$PSNR_MIN" 'BEGIN{exit !(p+0 < m+0)}' && flag+="PSNR ";; esac
  printf "%-12s %6s %8s %7s %6s %7s  %s\n" "$m" "$ve" "$un" "$dr" "$crash" "$ps" "$flag" | tee -a "$OUT/summary.txt"
done
n=$(grep -cE "VALERR|UNROUTED|DROPPED|CRASH|PSNR" "$OUT/summary.txt")
echo "gpu-mapsweep: $n of ${#MAPS[@]} maps flagged; per-map logs and shots under $OUT"
