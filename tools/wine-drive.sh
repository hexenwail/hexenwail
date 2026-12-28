#!/usr/bin/env bash
# wine-drive.sh -- run a headless-drive.sh step file on the win64 build under
# Wine, so SDL_GPU's D3D12 driver (vkd3d) can be checked on a Linux box
# (#340 P7b/P7c).  The steps become a console script (tools/steps2cfg.py),
# since xdotool has no window to type into; shots are renamed to their step
# names in <outdir>/shots.
#
#   tools/wine-drive.sh <outdir> <win64 bindir> <steps> <basedir> <game> <map> [engine args...]
#
# e.g. D3D12 against Vulkan on the dlight sweep, lavapipe underneath:
#   export VK_ICD_FILENAMES=/run/opengl-driver/share/vulkan/icd.d/lvp_icd.x86_64.json
#   A="-gpu +gpu_allow_software 1 -fsaa 0 +gamma 1 +host_framerate 0.000001"
#   tools/wine-drive.sh /tmp/w-vk result-win64/bin tools/sweep-dlight-gpu.steps <base> dlight demo2 $A
#   tools/wine-drive.sh /tmp/w-dx result-win64/bin tools/sweep-dlight-gpu.steps <base> dlight demo2 $A -gpudriver direct3d12
#   then compare /tmp/w-vk/shots against /tmp/w-dx/shots (magick compare -metric PSNR).
#
# THE BASEDIR IS NEVER WRITTEN.  The Windows build has no -userdir: it writes
# config.cfg, saves and its pipeline list into its basedir, and qconsole.log
# into its working directory.  So it runs on a private tree in <outdir>/base:
# links to <basedir>/data1's paks, copies of the rest of data1 but its configs
# and saves, and a copy of <basedir>/<game>.  One run pointed at a real
# install once replaced its Config.cfg for good; another, with -game data1 when
# every data1 file was linked, deleted a real data1/demo1.gip through its link.
#
# A run that ends in Sys_Error (exit code 1) shows a MessageBox first: a
# window whose title ends in " Error" is saved as <outdir>/errorbox.png, its
# title appended to <outdir>/errorbox.txt, and answered, so the run ends
# rather than timing out.
#
# Environment: WINE (default: nixpkgs' wineWow64Packages.stable, built if
# needed), XVFB (default: nixpkgs' xorg-server), XDOTOOL and MAGICK (default:
# nixpkgs' xdotool and imagemagick; without xdotool an error box waits for
# TIMEOUT as before), TIMEOUT (default 900 s),
# EXTRA_DLLOVERRIDES (appended to WINEDLLOVERRIDES; "vulkan-1=d" takes
# Vulkan from the client so -gpu's D3D12 fallback runs, vkd3d keeping its own).
# Each run takes an X display nobody else holds.  Run one at a time on a box
# short of memory: a Wine engine on lavapipe holds a GB or two.
set -u
if [ $# -lt 6 ]; then sed -n '2,12p' "$0"; exit 2; fi
OUT=$1 BIN=$2 STEPS=$3 BASE=$4 GAME=$5 MAP=$6; shift 6
HERE=$(cd "$(dirname "$0")" && pwd)
WINE=${WINE:-$(nix build nixpkgs#wineWow64Packages.stable --no-link --print-out-paths 2>/dev/null)/bin/wine}
XVFB=${XVFB:-$(nix build nixpkgs#xorg-server --no-link --print-out-paths 2>/dev/null)/bin/Xvfb}
[ -x "$WINE" ] || { echo "wine-drive: no wine at $WINE"; exit 1; }
[ -x "$XVFB" ] || { echo "wine-drive: no Xvfb at $XVFB"; exit 1; }
XDOTOOL=${XDOTOOL:-$(nix build nixpkgs#xdotool --no-link --print-out-paths 2>/dev/null)/bin/xdotool}
MAGICK=${MAGICK:-$(nix build nixpkgs#imagemagick --no-link --print-out-paths 2>/dev/null)/bin/magick}
[ -f "$BIN/hexenwail.exe" ] || { echo "wine-drive: no hexenwail.exe in $BIN"; exit 1; }
[ -d "$BASE/data1" ] || { echo "wine-drive: no data1 in $BASE"; exit 1; }
OUT=$(mkdir -p "$OUT" && cd "$OUT" && pwd); BASE=$(cd "$BASE" && pwd); BIN=$(cd "$BIN" && pwd)
unset LD_LIBRARY_PATH

# an older run's tree may hold read-only copies (see below), which rm -rf cannot clear
chmod -R u+w "$OUT/base" 2>/dev/null
rm -rf "$OUT/prefix" "$OUT/base" "$OUT/shots" "$OUT/errorbox.png" "$OUT/errorbox.txt"
mkdir -p "$OUT/prefix" "$OUT/base/data1" "$OUT/shots"
# Only the paks are linked: a link is written through.  Run on data1, the
# engine writes into data1 itself, and under Wine an unlink (Hexen II
# removes *.gip from the game directory at every map start) follows a link to
# its target: one run deleted a real <basedir>/data1/demo1.gip that way.
# Everything else is copied, small; what a run makes (configs, saves) is not
# carried over at all.  Copies are made writable: from a nix store basedir
# (the demo data) a read-only maps/ came over unable to take its own files.
for f in "$BASE"/data1/*; do
  n=$(basename "$f")
  case "$n" in
    *.pak|*.PAK) ln -s "$f" "$OUT/base/data1/" ;;
    [Cc]onfig.cfg|autosave|*.gip|*.sav|shots|gpu_pipelines.txt) ;;
    *) cp -r --no-preserve=mode "$f" "$OUT/base/data1/" ;;
  esac
done
if [ "$GAME" != data1 ]; then
  [ -d "$BASE/$GAME" ] && cp -r --no-preserve=mode "$BASE/$GAME" "$OUT/base/$GAME"
  mkdir -p "$OUT/base/$GAME"
fi
# data1 is the base game, not -game data1: any -game folds in portals/ and so
# needs the registered game (quakefs.c), which the demo data is not.
GAMEARG=()
[ "$GAME" != data1 ] && GAMEARG=(-game "$GAME")
python3 "$HERE/steps2cfg.py" "$STEPS" "$OUT/base/$GAME/wd.cfg" "$OUT/names.txt" || exit 1

D=$(( 200 + RANDOM % 600 ))
while [ -e /tmp/.X$D-lock ]; do D=$(( 200 + RANDOM % 600 )); done
"$XVFB" :$D -screen 0 1024x768x24 -nolisten tcp > "$OUT/xvfb.log" 2>&1 &
XP=$!
trap 'kill $XP 2>/dev/null' EXIT
sleep 2
cd "$OUT/base" || exit 1
export DISPLAY=:$D WINEPREFIX="$OUT/prefix" WINEDEBUG=-all \
  WINEDLLOVERRIDES="mscoree,mshtml=${EXTRA_DLLOVERRIDES:+;$EXTRA_DLLOVERRIDES}"
# Sys_Error's MessageBox ("Hexenwail Error", sys_win.rs) has nobody to answer
# it: unanswered, the run sits in it until TIMEOUT and reports 124, not 1.
WP=
if [ -x "$XDOTOOL" ]; then
  ( while sleep 2; do
      w=$("$XDOTOOL" search --name " Error\$" 2>/dev/null | head -1)
      [ -n "$w" ] || continue
      sleep 1
      [ -x "$MAGICK" ] && "$MAGICK" import -window root "$OUT/errorbox.png" 2>/dev/null
      "$XDOTOOL" getwindowname "$w" >> "$OUT/errorbox.txt"
      "$XDOTOOL" windowfocus --sync "$w" key Return 2>/dev/null
    done ) &
  WP=$!
fi
timeout -k 10 "${TIMEOUT:-900}" "$WINE" "$BIN/hexenwail.exe" -basedir "Z:$OUT/base" -condebug -window \
  -width 800 -height 600 "$@" "${GAMEARG[@]}" +map "$MAP" +exec wd.cfg > "$OUT/engine.stdout" 2>&1
rc=$?
[ -n "$WP" ] && kill $WP 2>/dev/null
"${WINE}server" -k 2>/dev/null
i=0
# The engine names a shot by the second it was taken, a second one in that
# second <name>_0000.png, and so on.  In the C locale "." sorts before "_",
# which is the order they were taken in; a locale that ignores punctuation put
# _0000 first, and swapped two frames' names (seen: r_scale and bloom).
for f in $(LC_ALL=C ls "$OUT/base/$GAME/shots/"*.png 2>/dev/null | LC_ALL=C sort); do
  i=$((i+1)); n=$(sed -n "${i}p" "$OUT/names.txt"); [ -n "$n" ] && cp "$f" "$OUT/shots/$n.png"
done
echo "wine-drive: rc=$rc, shots $(ls "$OUT/shots" | wc -l) of $(wc -l < "$OUT/names.txt"), log $OUT/base/qconsole.log"
[ "$rc" = 0 ]
