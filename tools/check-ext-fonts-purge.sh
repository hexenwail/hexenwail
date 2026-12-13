#!/usr/bin/env bash
#
# check-ext-fonts-purge.sh -- headless regression for #785: the external
# font/conback overrides must keep drawing across map changes, vid_restart
# and a game directory change, and must never displace a static texture.
#
# Usage:
#   check-ext-fonts-purge.sh <parent-dir> <retail-data1-dir> [case ...]
#
#   Cases: maps, vid, game (default: all three).  maps always runs first, as
#   the HUD reference the other two are compared against.  Each run is made in
#   a fresh mktemp directory under <parent-dir>, printed at the start; nothing
#   else under <parent-dir> is touched.  Nothing outside that directory is
#   ever deleted: headless-drive.sh clears its <outdir> and WORK, and both are
#   passed in explicitly as subdirectories of it.
#
# Environment: ENGINE (default ./result/bin/hexenwail), as for headless-drive.sh.
#
# Example:
#   nix build .#nixos
#   nix shell nixpkgs#xorg.xorgserver nixpkgs#xdotool nixpkgs#imagemagick \
#     --command ./tools/check-ext-fonts-purge.sh /tmp ~/hexen2/data1
#
# Background.  gl_texlevel is the number of static textures host.c loaded at
# startup, and D_ClearOpenGLTextures purges every SLOT from there up on each
# map change.  The overrides (r_texture_external_hud 1) are late textures, so
# they must sit above that set; D_FlushCaches re-applies them after a purge.
#   * maps: before 0ac80dd96 nothing re-applied them, so the fonts kept dead
#     GL names, recycled to world textures (stone glyph cells).
#   * vid, game: vid_restart and Draw_ReInit purge everything and rebuild the
#     static set.  At 0ac80dd96 Draw_Init applied the overrides itself, in
#     the middle of that set, so the last statics moved past gl_texlevel and
#     the next map change deleted them: after vid_restart the HUD digits
#     (Sbar_Init runs last there), after `game` the particle textures.
#
# The run plants all four overrides (gfx/menu/conchars, tinyfont, bigfont2,
# conback: four slots displaced, as in the review) and an external
# particles/particle, which makes the particle static a NAMED texture the
# drop log can identify.  Each case asserts:
#   1. allocation: every override is allocated at a slot >= gl_texlevel
#      (gl_log_texgen 2 "new slot" lines; a build without that line fails
#      this check, which is how the pre-fix commit is reported);
#   2. drops: no named static (the startup `imagelist`, cut at gl_texlevel)
#      is dropped by a map-change purge.  Purges that keep nothing
#      (vid_restart, game change) are meant to drop everything;
#   3. the conchars override is resolved again after the last purge, and a
#      console screenshot after the last map change has at least MIN_GREEN
#      pure-green pixels (the planted glyph colour);
#   4. vid, game: the HP field of a `give h 99` screenshot matches the maps
#      case's (ImageMagick AE at 2% fuzz <= HUD_MAX_DIFF).  The digits are
#      static textures; displaced and deleted, they draw a world texture;
#   5. no "WARNING: ... static textures, gl_texlevel is" line: the engine's
#      own check (Draw_CheckStaticSet) that a vid_restart or game change
#      rebuilt exactly gl_texlevel statics.
#
# Everything is driven by +exec cfg files and `wait` aliases, not by typed
# keys: a vid_restart recreates the window, and keystrokes sent with xdotool
# stop reaching the engine after it.
#
# The retail data stays read-only: the needed files are copied into the run
# directory.  Requires what headless-drive.sh requires (Xvfb, xdotool, bwrap,
# ImageMagick) and python3.
set -uo pipefail

[ $# -ge 2 ] || { sed -n '2,62p' "$0"; exit 2; }
PARENT=$1; DATA1=$2; shift 2
REQ=("$@"); [ ${#REQ[@]} -gt 0 ] || REQ=(maps vid game)
HERE=$(cd "$(dirname "$0")" && pwd)
MIN_GREEN=${MIN_GREEN:-2000}
HUD_MAX_DIFF=${HUD_MAX_DIFF:-10}	# fixed builds measure 0; the brick digits of 0ac80dd96, 52
HUD_GEOM=${HUD_GEOM:-90x30+285+560}	# the HP/AC box at the default 800x600

[ -d "$DATA1" ] || { echo "check-ext-fonts-purge: no data1 at $DATA1" >&2; exit 2; }
[ -d "$PARENT" ] || { echo "check-ext-fonts-purge: no directory $PARENT" >&2; exit 2; }
command -v magick >/dev/null || { echo "check-ext-fonts-purge: ImageMagick 'magick' not on PATH" >&2; exit 2; }
CASES=(maps)
for c in "${REQ[@]}"; do
	case "$c" in
		maps) ;;
		vid|game) CASES+=("$c") ;;
		*) echo "check-ext-fonts-purge: unknown case $c" >&2; exit 2 ;;
	esac
done

RUN=$(mktemp -d "$PARENT/fontpurge.XXXXXX") || exit 2
RUN=$(cd "$RUN" && pwd)
echo "run directory: $RUN"
BASE="$RUN/base"
mkdir -p "$BASE/data1/gfx/menu" "$BASE/data1/particles" "$BASE/fpmod"

for want in pak0.pak pak1.pak hexen.rc progs.dat progs2.dat strings.txt; do
	src=$(find "$DATA1" -maxdepth 1 -iname "$want" | head -1)
	if [ -n "$src" ]; then
		cp "$src" "$BASE/data1/"
	elif [ "$want" = pak0.pak ]; then
		echo "check-ext-fonts-purge: $DATA1 has no pak0.pak" >&2; exit 2
	fi
done
# `game fpmod` needs the directory to exist; it holds nothing else.
echo "check-ext-fonts-purge game directory" > "$BASE/fpmod/readme.txt"

# 32-bit uncompressed top-down TGAs.  conchars is opaque pure green, so every
# glyph cell is a green block; the rest only need to exist.
python3 -I - "$BASE/data1" <<'PY'
import struct, sys
def tga(path, w, h, bgra):
    hdr = struct.pack('<BBBHHBHHHHBB', 0, 0, 2, 0, 0, 0, 0, 0, w, h, 32, 0x28)
    with open(path, 'wb') as f:
        f.write(hdr + bytes(bgra) * (w * h))
d = sys.argv[1]
tga(d + '/gfx/menu/conchars.tga', 256, 128, (0, 255, 0, 255))
tga(d + '/gfx/menu/tinyfont.tga', 128, 32, (255, 255, 255, 255))
tga(d + '/gfx/menu/bigfont2.tga', 160, 80, (255, 255, 255, 255))
tga(d + '/gfx/menu/conback.tga', 320, 200, (60, 20, 20, 255))
tga(d + '/particles/particle.tga', 16, 16, (255, 255, 255, 255))
PY

cat > "$BASE/data1/fp_wait.cfg" <<'EOF'
alias w10 "wait;wait;wait;wait;wait;wait;wait;wait;wait;wait"
alias w100 "w10;w10;w10;w10;w10;w10;w10;w10;w10;w10"
alias w500 "w100;w100;w100;w100;w100"
EOF

prologue='exec fp_wait.cfg
w100
imagelist
echo FP_STATICS_END
r_texture_external_hud 1
map demo1
w500'
epilogue='map demo1
w500
give h 99
w100
cl_screenshotname shots/fp_hud
screenshot
w10
toggleconsole
w100
cl_screenshotname shots/fp_console
screenshot
w20
quit'

printf '%s\nmap demo2\nw500\n%s\n' "$prologue" "$epilogue" > "$BASE/data1/fp_maps.cfg"
printf '%s\nvid_restart\nw500\nmap demo2\nw500\n%s\n' "$prologue" "$epilogue" > "$BASE/data1/fp_vid.cfg"
# A game change re-runs hexen.rc and drops whatever was still queued, so the
# game case continues from the new gamedir's autoexec.cfg.
printf '%s\ngame fpmod\n' "$prologue" > "$BASE/data1/fp_game.cfg"
printf 'exec fp_wait.cfg\nw500\nmap demo2\nw500\n%s\n' "$epilogue" > "$BASE/fpmod/autoexec.cfg"

printf 'sleep 2\nwaitexit 600\n' > "$RUN/steps"

check_log () {	# check_log <qconsole.log>; prints findings, returns 1 on any failure
	python3 -I - "$1" <<'PY'
import re, sys
lines = open(sys.argv[1], errors='replace').read().splitlines()
rc = 0
def fail(msg):
    global rc
    print('FAIL: ' + msg); rc = 1

marks = [i for i, l in enumerate(lines) if l.strip() == 'FP_STATICS_END']
if not marks:
    print('FAIL: no FP_STATICS_END marker; the cfg did not run'); sys.exit(1)
end = marks[0]
keeps = [int(m.group(1)) for m in (re.search(r'keep first (\d+)', l) for l in lines) if m]
nonzero = [k for k in keeps if k > 0]
if not nonzero:
    print('FAIL: no map-change purge in the log; the check proves nothing'); sys.exit(1)
k = nonzero[0]

# 1. every override allocated at or above gl_texlevel
overrides = {'gfx/menu/conchars', 'gfx/menu/tinyfont', 'gfx/menu/bigfont2', 'gfx/menu/conback'}
allocs = [(int(m.group(1)), m.group(2)) for m in
          (re.search(r"new slot (\d+) '(.*)' \(gl_texlevel", l) for l in lines) if m]
if not allocs:
    fail('no "new slot" allocation lines: this build cannot show where overrides land')
else:
    low = [(s, n) for s, n in allocs if n in overrides and s < k]
    seen = sorted({n for s, n in allocs if n in overrides})
    if low:
        fail('override allocated inside the static set (slot < %d): %s' % (k, low[:6]))
    elif len(seen) < 4:
        fail('only %d of the 4 overrides were ever allocated: %s' % (len(seen), seen))
    else:
        n = sum(1 for s, nm in allocs if nm in overrides)
        print('ok: %d override allocations, all at slot >= gl_texlevel %d' % (n, k))

# 2. no named static dropped by a map-change purge.  imagelist shows only named
# textures and no slot numbers, so the first k NAMED entries stand in for
# slots 0..k-1.  Named statics keep their order and are all among them; any
# named late texture swept in as well can only make this check stricter
# (a spurious failure), never let a dropped static through.
listing = []
for l in lines[:end]:
    m = re.match(r'\s*\d+\s+\S+\s+\d+\s*x\s*\d+\s+(\S.*?)\s*$', l)
    if m and '[texmgr]' not in l:
        listing.append(m.group(1))
statics = set(listing[:k])
bad, keep, purges = [], None, 0
for l in lines[end:]:
    m = re.search(r'keep first (\d+)', l)
    if m:
        keep = int(m.group(1)); purges += keep > 0
        continue
    m = re.search(r"\[texgen\]\s+drop \d+ '(.+)'", l)
    if m and keep and m.group(1) in statics:
        bad.append(m.group(1))
if bad:
    fail('map-change purges dropped static texture(s): %s' % ', '.join(sorted(set(bad))))
else:
    print('ok: named statics %s survive %d map-change purge(s)' % (sorted(statics), purges))

# 2b. the engine's own invariant check (Draw_CheckStaticSet)
warn = [l.strip() for l in lines if 'static textures, gl_texlevel is' in l]
if warn:
    fail('static set rebuilt to the wrong size: %s' % warn[0])
else:
    print('ok: no static-set size warning')

# 3a. conchars resolved again after the last purge
last = max(i for i, l in enumerate(lines) if re.search(r'keep first [1-9]', l))
if any('IMG: "gfx/menu/conchars" replaced' in l for l in lines[last:]):
    print('ok: conchars override re-applied after the last purge')
else:
    fail('the conchars override was not resolved again after the last purge')
sys.exit(rc)
PY
}

shot_of () { find "$RUN/$1/work/userdir" -name "$2.png" | head -1; }

fail=0
for c in "${CASES[@]}"; do
	echo "== case $c"
	# WORK, W and H are pinned, not inherited: headless-drive.sh does
	# rm -rf "$WORK", and a different window size would move HUD_GEOM.
	WORK="$RUN/$c/work" W=800 H=600 STEPS="$RUN/steps" \
		"$HERE/headless-drive.sh" script "$RUN/$c" "$BASE" \
		-condebug +developer 1 +gl_log_texgen 2 +gl_purge_maptex 1 \
		+exec "fp_$c.cfg" >"$RUN/$c.drive.log" 2>&1
	log="$RUN/$c/qconsole.log"
	if [ ! -s "$log" ]; then
		echo "FAIL: no qconsole.log (see $RUN/$c.drive.log)"; fail=1; continue
	fi
	check_log "$log" || fail=1

	shot=$(shot_of "$c" fp_console)
	if [ -z "$shot" ]; then
		echo "FAIL: no console screenshot"; fail=1
	else
		n=$(magick "$shot" -crop 100%x40%+0+0 +repage \
			-fx '(g>0.8 && r<0.25 && b<0.25) ? 1 : 0' \
			-format '%[fx:round(mean*w*h)]' info:)
		if [ "${n:-0}" -ge "$MIN_GREEN" ]; then
			echo "ok: the console draws the external glyphs ($n green pixels)"
		else
			echo "FAIL: $n green console pixels, want >= $MIN_GREEN ($shot)"; fail=1
		fi
	fi

	[ "$c" = maps ] && continue
	ref=$(shot_of maps fp_hud); hud=$(shot_of "$c" fp_hud)
	if [ -z "$ref" ] || [ -z "$hud" ]; then
		echo "FAIL: missing HUD screenshot (reference: ${ref:-none}, $c: ${hud:-none})"; fail=1; continue
	fi
	d=$(magick compare -metric AE -fuzz 2% \
		\( "$ref" -crop "$HUD_GEOM" +repage \) \( "$hud" -crop "$HUD_GEOM" +repage \) null: 2>&1 | cut -d' ' -f1)
	d=${d%.*}
	if [ "${d:-999999}" -le "$HUD_MAX_DIFF" ] 2>/dev/null; then
		echo "ok: HP field matches the maps case ($d differing pixels)"
	else
		echo "FAIL: HP field differs from the maps case in ${d:-?} pixels ($hud)"; fail=1
	fi
done

if [ $fail -eq 0 ]; then echo "PASS: ${CASES[*]}"; else echo "FAILED; artefacts in $RUN"; fi
exit $fail
