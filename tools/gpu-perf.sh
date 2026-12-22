#!/usr/bin/env bash
#
# gpu-perf.sh -- GL against -gpu frame rate, per feature, on a real GPU with
# no display (#340 P6g).  Each config is its own engine start (-fsaa is
# restart-only), GL and -gpu interleaved and the order swapped every round;
# each start settles 300 frames, then takes 8 timerefresh turns (128 frames
# each) with 30 host frames between them.
#
#   ./tools/gpu-perf.sh <engine> [rounds]        (default 3 rounds)
#
#   BASEDIR  game data (default ~/hexen2); read only, never written: each
#            start gets its own -userdir under OUT, deleted after
#   GAME, MAP  (default sot / courtyard: Storm over Thyrion, ~6,150 draws a
#            frame at the spawn view)
#   OUT      where raw.txt and per-start status lines go
#            (default ./gpu-perf-out)
#   VK_ICD_FILENAMES / __EGL_VENDOR_LIBRARY_FILENAMES default to NVIDIA's
#            (the build box's Tesla P4); -gpu runs -gpuheadless, GL runs
#            SDL's offscreen driver, so neither needs a display.
#
# WHY THE HOST FRAMES.  Back-to-back timerefresh turns all run inside one
# host frame: no client frame runs between them, so whatever is added per
# rendered frame and cleared per host frame piles up over 1,024 frames, and
# BOTH renderers slow down turn after turn (GL 414 -> 93 fps over eight turns
# on courtyard).  That shared, growing cost hides the gap between them: it
# made -gpu look within 5% of GL when it was 41% behind (#595's correction).
# With host frames between turns, turns hold steady (GL 400-458 fps).
# Likewise the 300 settle frames: timed straight after the map load, the
# first turns run at a few fps on both.
#
# Prints, per config, the mean and median fps a side and -gpu against GL,
# then each config's frame-time cost over "base" on each side.
set -u
[ $# -ge 1 ] || { sed -n '2,32p' "$0"; exit 2; }
E=$(readlink -f "$1") ROUNDS=${2:-3}
BASEDIR=${BASEDIR:-$HOME/hexen2} GAME=${GAME:-sot} MAP=${MAP:-courtyard}
OUT=${OUT:-./gpu-perf-out}
rm -rf "$OUT"; mkdir -p "$OUT"; OUT=$(readlink -f "$OUT")
unset LD_LIBRARY_PATH	# this box's value breaks the nix-built engine's driver loading
export VK_ICD_FILENAMES=${VK_ICD_FILENAMES:-/run/opengl-driver/share/vulkan/icd.d/nvidia_icd.json}
export __EGL_VENDOR_LIBRARY_FILENAMES=${__EGL_VENDOR_LIBRARY_FILENAMES:-/run/opengl-driver/share/glvnd/egl_vendor.d/10_nvidia.json}

# name | -fsaa | cvars
CONFIGS=(
  "base|0|r_oit 0; r_dlight_occlusion 0"
  "msaa4|4|r_oit 0; r_dlight_occlusion 0"
  "oit1|0|r_oit 1; r_dlight_occlusion 0"
  "oit2|0|r_oit 2; r_dlight_occlusion 0"
  "shadow|0|r_oit 0; r_dlight_occlusion 2"
  "all|4|r_oit 2; r_dlight_occlusion 2"
)

run() {	# run <tag> <fsaa> <cvars> <gpu: 0|1>
  local tag=$1 fsaa=$2 cv=$3 gpu=$4 U="$OUT/u-$1" log fps i j
  rm -rf "$U"; mkdir -p "$U/$GAME"
  {
    echo "${cv//; /$'\n'}"; echo "vid_vsync 0"; echo "host_maxfps 0"
    for i in $(seq 300); do echo wait; done
    for i in 1 2 3 4 5 6 7 8; do echo timerefresh; for j in $(seq 30); do echo wait; done; done
    echo renderer_status; echo quit
  } > "$U/$GAME/perf.cfg"
  local args=(-basedir "$BASEDIR" -userdir "$U" -game "$GAME" -fsaa "$fsaa" -nosound -condebug -developer
              +map "$MAP" +exec perf.cfg)
  [ "$gpu" = 1 ] && args=(-gpu -gpuheadless "${args[@]}")
  SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy timeout -k 5 600 "$E" "${args[@]}" > "$U/stdout" 2>&1
  log=$(find "$U" -name qconsole.log | head -1)
  fps=$(grep -oE "seconds \([0-9.]+ fps\)" "$log" 2>/dev/null | grep -oE "[0-9.]+ fps" | cut -d' ' -f1 | tr '\n' ' ')
  echo "$tag $fps" >> "$OUT/raw.txt"
  [ -n "$fps" ] || { echo "gpu-perf: no fps for $tag" >&2; tail -5 "$U/stdout" >&2; }
  grep -E "^Renderer:|^SDL_GPU: |OIT( framebuffer)?: |SDL_GPU frame:" "$log" 2>/dev/null > "$OUT/$tag.status"
  rm -rf "$U"
}

for r in $(seq 1 "$ROUNDS"); do
  for c in "${CONFIGS[@]}"; do
    IFS='|' read -r name fsaa cv <<< "$c"
    if [ $((r % 2)) = 1 ]; then run "$name-gl" "$fsaa" "$cv" 0; run "$name-gpu" "$fsaa" "$cv" 1
    else run "$name-gpu" "$fsaa" "$cv" 1; run "$name-gl" "$fsaa" "$cv" 0; fi
  done
  echo "round $r done $(date +%H:%M)"
done

python3 -I - "$OUT/raw.txt" <<'PY'
import statistics, sys
d, names = {}, []
for line in open(sys.argv[1]):
    t, *v = line.split()
    d.setdefault(t, []).extend(float(x) for x in v)
    n = t.rsplit("-", 1)[0]
    if n not in names:
        names.append(n)
means = {}
print("%-8s %10s %10s %8s   %10s %10s" % ("config", "GL mean", "-gpu mean", "gpu/GL", "GL median", "-gpu med"))
for n in names:
    g, v = d.get(n + "-gl", []), d.get(n + "-gpu", [])
    if not g or not v:
        print("%-8s missing (%d GL, %d -gpu turns)" % (n, len(g), len(v)))
        continue
    mg, mv = statistics.mean(g), statistics.mean(v)
    print("%-8s %10.1f %10.1f %7.1f%%   %10.1f %10.1f   (%d turns a side)"
          % (n, mg, mv, 100 * (mv / mg - 1), statistics.median(g), statistics.median(v), len(g)))
    means[n] = (mg, mv)
if "base" in means:
    bg, bv = means["base"]
    print("\nframe-time cost over base (ms):   GL   -gpu")
    for n, (mg, mv) in means.items():
        if n != "base":
            print("  %-8s %18.2f %6.2f" % (n, 1000 / mg - 1000 / bg, 1000 / mv - 1000 / bv))
PY
