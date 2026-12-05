#!/usr/bin/env bash
#
# wine-d3d12-check.sh -- SDL_GPU's D3D12 driver against its Vulkan driver,
# both under Wine on lavapipe (vkd3d translates D3D12 to Vulkan), so no GPU
# is touched: the #634 anisotropy guard, #639's device-failure handling, and
# a -fsaa 0 / 4 matrix with bloom, HDR, r_oit 0/1/2, two vid_restarts and a
# map change.  docs/SDL_GPU_PLAN.md, "D3D12 under Wine".
#
#   ./tools/wine-d3d12-check.sh <win64 bindir> <basedir> <outdir>
#
#   nix build .#win64 -o result-win64
#   ./tools/wine-d3d12-check.sh result-win64/bin <basedir> /tmp/d3d12
#
# <basedir>/data1 needs demo1 and demo2: the demo data (nix build
# .#demodata, basedir result-demodata/share/hexenwail) or a retail install.
# Give it a directory holding only the paks and the loose files the game
# needs (hexen.rc, progs.dat, strings.txt): wine-drive.sh copies every
# non-pak file of data1 into each run, replacement textures and models
# included, and those change the frames.  The basedir itself is never written
# (see wine-drive.sh).
#
# Eight runs, one at a time (a Wine engine on lavapipe holds a GB or two),
# 20-50 s each here; tools/wine_d3d12_verdict.py has the run list and the
# checks, and its verdict is this script's exit status (0 PASS, 1 FAIL,
# 2 bad usage).  <outdir>/<run>/ keeps each run's shots, qconsole.log and
# engine.stdout (vkd3d's messages, VKD3D_DEBUG=warn); <outdir>/verdict.txt
# the PSNR table and the verdict.  RUNS="aniso-dx aniso-vk" reruns just
# those into an <outdir> that holds the rest; the verdict wants all eight.
#
# Environment: VK_ICD_FILENAMES (default: nixpkgs mesa's lavapipe ICD;
# hardware ICDs are refused), PSNR_MIN (default 50 dB), and wine-drive.sh's
# WINE / XVFB / XDOTOOL / MAGICK / TIMEOUT.
set -u
[ $# -eq 3 ] || { sed -n '2,/^set -u$/{/^set -u$/!p}' "$0"; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd)
BIN=$1 BASE=$2 OUT=$3
[ -f "$BIN/hexenwail.exe" ] || { echo "wine-d3d12-check: no hexenwail.exe in $BIN" >&2; exit 2; }
[ -d "$BASE/data1" ] || { echo "wine-d3d12-check: no data1 under $BASE" >&2; exit 2; }
if [ -z "${VK_ICD_FILENAMES:-}" ]; then
  MESA=$(nix build nixpkgs#mesa --no-link --print-out-paths 2>/dev/null | head -1)
  VK_ICD_FILENAMES=$MESA/share/vulkan/icd.d/lvp_icd.x86_64.json
fi
[ -f "$VK_ICD_FILENAMES" ] || { echo "wine-d3d12-check: no ICD at '$VK_ICD_FILENAMES'" >&2; exit 2; }
case $VK_ICD_FILENAMES in
  *nvidia*|*radeon*|*intel*) echo "wine-d3d12-check: refusing a hardware ICD ($VK_ICD_FILENAMES)" >&2; exit 2;;
esac
export VK_ICD_FILENAMES VKD3D_DEBUG=${VKD3D_DEBUG:-warn} VKD3D_SHADER_DEBUG=${VKD3D_SHADER_DEBUG:-warn}
mkdir -p "$OUT" || exit 2
OUT=$(cd "$OUT" && pwd)

python3 "$HERE/wine_d3d12_verdict.py" --runs | while read -r name steps driver fsaa; do
  case " ${RUNS:-$name} " in *" $name "*) ;; *) continue ;; esac
  echo "wine-d3d12-check: $name ($driver, -fsaa $fsaa)"
  # host_framerate pins game time to the frame count, so both drivers draw
  # the same instant of every frame
  mkdir -p "$OUT/$name"
  "$HERE/wine-drive.sh" "$OUT/$name" "$BIN" "$HERE/$steps" "$BASE" data1 demo1 \
    -gpu +gpu_allow_software 1 +gamma 1 +host_framerate 0.000001 -fsaa "$fsaa" -gpudriver "$driver" \
    < /dev/null | tee "$OUT/$name/drive.txt"
  # wine-drive.sh's own status is only 0 or 1; the engine's is in its summary
  sed -n 's/^wine-drive: rc=\([0-9]*\),.*/\1/p' "$OUT/$name/drive.txt" > "$OUT/$name/rc"
  rm -rf "$OUT/$name/prefix"	# half a GB of Wine prefix each, and /tmp is often RAM
done
python3 "$HERE/wine_d3d12_verdict.py" "$OUT" | tee "$OUT/verdict.txt"
exit "${PIPESTATUS[0]}"
