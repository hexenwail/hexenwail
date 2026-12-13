#!/usr/bin/env bash
#
# check-ext-fonts-purge.sh -- headless regression for #785: an external console
# font must still be drawn after map changes.
#
# Usage:
#   check-ext-fonts-purge.sh <outdir> <retail-data1-dir>
#
# Environment: ENGINE (default ./result/bin/hexenwail), as for headless-drive.sh.
#
# Example:
#   nix build .#nixos
#   nix shell nixpkgs#xorg.xorgserver nixpkgs#xdotool nixpkgs#imagemagick \
#     --command ./tools/check-ext-fonts-purge.sh /tmp/fontpurge ~/hexen2/data1
#
# The override for gfx/menu/conchars is loaded when config or the command line
# sets r_texture_external_hud 1.  That is after host.c sets gl_texlevel, so the
# texture sits above the static watermark, and every map change purges it
# (D_FlushCaches -> D_ClearOpenGLTextures).  Before the fix, char_texture kept
# the deleted GL name, the driver handed that name to a world texture, and the
# console drew stone tiles where the glyphs should be.
#
# The run builds its own basedir: the retail paks, rc and progs, plus a
# gfx/menu/conchars.tga whose every texel is opaque pure green, so each glyph
# cell draws as a solid green block.  It loads demo1, then demo2 (two purges),
# opens the console after each and screenshots it.  It passes when:
#   1. qconsole.log shows a texture purge, and after the LAST purge the
#      conchars override is resolved again (IMG: "gfx/menu/conchars" ...);
#   2. both screenshots have at least MIN_GREEN pure-green pixels in the
#      console area.  With the stale name, the glyphs draw the stone texture
#      and the count is close to zero.
#
# The retail data stays read-only: it is copied into <outdir>, never written.
# Requires what headless-drive.sh requires (Xvfb, xdotool, bwrap, ImageMagick)
# and python3.
set -uo pipefail

[ $# -eq 2 ] || { sed -n '2,36p' "$0"; exit 2; }
OUT=$1; DATA1=$2
HERE=$(cd "$(dirname "$0")" && pwd)
MIN_GREEN=${MIN_GREEN:-2000}

[ -d "$DATA1" ] || { echo "check-ext-fonts-purge: no data1 at $DATA1" >&2; exit 2; }
command -v magick >/dev/null || { echo "check-ext-fonts-purge: ImageMagick 'magick' not on PATH" >&2; exit 2; }

rm -rf "$OUT"; mkdir -p "$OUT/base/data1/gfx/menu"
OUT=$(cd "$OUT" && pwd)
BASE="$OUT/base"

# Retail files, matched without regard to case (installs differ).
for want in pak0.pak pak1.pak hexen.rc progs.dat progs2.dat strings.txt; do
	src=$(find "$DATA1" -maxdepth 1 -iname "$want" | head -1)
	if [ -n "$src" ]; then
		cp "$src" "$BASE/data1/"
	elif [ "$want" = pak0.pak ]; then
		echo "check-ext-fonts-purge: $DATA1 has no pak0.pak" >&2; exit 2
	fi
done

# 256x128, 32-bit, uncompressed, top-down: every texel (0,255,0,255).
python3 -I - "$BASE/data1/gfx/menu/conchars.tga" <<'PY'
import struct, sys
w, h = 256, 128
hdr = struct.pack('<BBBHHBHHHHBB', 0, 0, 2, 0, 0, 0, 0, 0, w, h, 32, 0x28)
with open(sys.argv[1], 'wb') as f:
    f.write(hdr + bytes((0, 255, 0, 255)) * (w * h))   # BGRA
PY

STEPS="$OUT/steps"
cat > "$STEPS" <<'EOF'
sleep 4
console
enter map demo1
sleep 12
console
sleep 2
shot after_demo1
console
sleep 1
console
enter map demo2
sleep 12
console
sleep 2
shot after_demo2
console
sleep 1
console
enter quit
waitexit 30
EOF

STEPS="$STEPS" "$HERE/headless-drive.sh" script "$OUT/drive" "$BASE" \
	-condebug +developer 1 +gl_log_texgen 2 +gl_purge_maptex 1 \
	+r_texture_external_hud 1 >"$OUT/drive.log" 2>&1
LOG="$OUT/drive/qconsole.log"

fail=0
if [ ! -s "$LOG" ]; then
	echo "FAIL: no qconsole.log (see $OUT/drive.log)"; exit 1
fi

last_purge=$(grep -n 'D_ClearOpenGLTextures: freeing [1-9]' "$LOG" | tail -1 | cut -d: -f1)
if [ -z "$last_purge" ]; then
	echo "FAIL: no map-texture purge in the log; the check proves nothing"
	fail=1
elif ! tail -n +"$last_purge" "$LOG" | grep -q 'IMG: "gfx/menu/conchars" replaced'; then
	echo "FAIL: the conchars override was not resolved again after the last purge (log line $last_purge)"
	fail=1
else
	echo "ok: conchars override re-applied after the purge at log line $last_purge"
fi

for shot in after_demo1 after_demo2; do
	png="$OUT/drive/$shot.png"
	if [ ! -s "$png" ]; then
		echo "FAIL: no screenshot $png"; fail=1; continue
	fi
	# The console covers the top of the frame; count pure-green texels there.
	n=$(magick "$png" -crop 100%x40%+0+0 +repage \
		-fx '(g>0.8 && r<0.25 && b<0.25) ? 1 : 0' \
		-format '%[fx:round(mean*w*h)]' info:)
	if [ "${n:-0}" -ge "$MIN_GREEN" ]; then
		echo "ok: $shot draws the external glyphs ($n green pixels)"
	else
		echo "FAIL: $shot has $n green pixels in the console, want >= $MIN_GREEN"
		fail=1
	fi
done

[ $fail -eq 0 ] && echo "PASS: external console font survives map changes" || echo "see $OUT"
exit $fail
