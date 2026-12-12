#!/usr/bin/env bash
#
# gamecode-latch-check.sh -- does h2ded keep a campaign on the gamecode it
# began with?  (GitHub #737)
#
# Runs, on h2ded with retail data and -portals, for each pair X->Y:
#   sv_gamecode X ; map keep1 ; sv_gamecode Y ; changelevel keep2 ; map keep3
# and expects keep2 to run keep1's gamecode (changelevel continues the
# campaign) and keep3 to run Y's (map starts a new one).
#
# The "Gamecode:" line is printed only when the file changes
# (PR_LoadProgs, engine/h2shared/pr_edict.c), so a `status' after each map
# marks where that map's load ended: no new "Gamecode:" line before the next
# `map:' marker means the same file as before.
#
# Retail only, because every sv_gamecode state but 0 is gated on a registered
# install; CI pins the same contract at source level instead
# (tools/test_gamecode_latch.py).
#
# Usage:
#   tools/gamecode-latch-check.sh <outdir> [basedir]
#
#   basedir   retail install with data1/ and portals/ (default ~/hexen2).
#             Read-only: serve.sh runs with -userdir under <outdir>.
#   ENGINE    h2ded to test (default ./result-h2ded/bin/h2ded, which must be
#             .#h2ded-bundled: states 1 and 3 need the bundle beside it)
#   PAIRS     space-separated X:Y pairs (default "3:1 0:1")
#
# Exit: 0 pass, 0 with a SKIP line when no retail portals data is present,
#       1 on any failure.
#
set -uo pipefail

[ $# -ge 1 ] || { sed -n '2,30p' "$0"; exit 2; }
OUT=$1
BASEDIR=${2:-$HOME/hexen2}
ENGINE=${ENGINE:-./result-h2ded/bin/h2ded}
PAIRS=${PAIRS:-"3:1 0:1"}
HERE=$(cd "$(dirname "$0")" && pwd)

if [ ! -f "$BASEDIR/data1/pak0.pak" ] || [ ! -f "$BASEDIR/data1/pak1.pak" ] ||
   [ ! -f "$BASEDIR/portals/pak3.pak" ]; then
  echo "SKIP gamecode-latch-check: no retail data1 + portals in $BASEDIR"
  exit 0
fi
[ -x "$ENGINE" ] || { echo "gamecode-latch-check: no h2ded at $ENGINE (set ENGINE=)" >&2; exit 1; }
ENGINE=$(readlink -f "$ENGINE")
mkdir -p "$OUT"

fail=0
for pair in $PAIRS; do
  x=${pair%%:*}; y=${pair##*:}
  run="$OUT/run-$x-$y"
  printf '%s\n' "sv_gamecode $x" "map keep1" "wait 4" "status" \
                "sv_gamecode $y" "changelevel keep2" "wait 4" "status" \
                "map keep3" "wait 4" "status" |
    ENGINE="$ENGINE" TIMEOUT=90 "$HERE/serve.sh" "$run" "$BASEDIR" -portals >/dev/null 2>&1
  rc=$?
  log="$run/qconsole.log"
  if [ $rc -ne 0 ] || [ ! -f "$log" ]; then
    echo "FAIL $x->$y: h2ded exited $rc, see $run"; fail=1; continue
  fi

  # Walk the log: the latest "Gamecode:" line is what is loaded; each
  # `map:' marker from status records it for that map.
  verdict=$(awk -v x="$x" -v y="$y" '
    /^Gamecode: / { cur = $0; sub(/.* from /, "", cur); sub(/ \(.*crc /, " crc ", cur); sub(/\).*/, "", cur) }
    /^map: +keep[123]$/ { got[$2] = cur }
    END {
      for (m = 1; m <= 3; m++) if (got["keep" m] == "") { print "FAIL " x "->" y ": no status for keep" m; exit }
      printf "  keep1 %s\n  keep2 %s\n  keep3 %s\n", got["keep1"], got["keep2"], got["keep3"]
      if (got["keep2"] != got["keep1"])
        print "FAIL " x "->" y ": changelevel keep2 swapped gamecode mid-campaign"
      else if (x != y && got["keep3"] == got["keep1"])
        print "FAIL " x "->" y ": map keep3 did not pick up sv_gamecode " y
      else
        print "PASS " x "->" y
    }' "$log")
  printf '%s\n' "$verdict"
  case "$verdict" in *FAIL*) fail=1 ;; esac
done

[ $fail -eq 0 ] && echo "PASS gamecode-latch-check: changelevel keeps the campaign's gamecode, map takes the cvar (#737)"
exit $fail
