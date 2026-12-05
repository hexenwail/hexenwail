#!/usr/bin/env bash
#
# hw-predict-check.sh -- walk on a local hwsv with the HexenWorld prediction
# trace on, optionally behind injected latency, and summarise it (#650).
#
#   [DELAY=50ms] [PREDICT=1] ./tools/hw-predict-check.sh <outdir> [extra client args...]
#
# Environment:
#   DELAY    one-way delay netem adds to loopback (e.g. 50ms; RTT is twice it).
#            The run then happens inside a private user + network namespace
#            (unshare -rn): no root, the host's network is untouched, and hwsv,
#            Xvfb and the client all share the delayed loopback.  Unset: plain
#            loopback.
#   PREDICT  hw_predict for the run: 1 the replay (default), 0 the old single
#            step, for an A/B.
#   WALK     the step file (default tools/hw-predict-walk.steps).  For the
#            closed-door case:
#              WALK=tools/hw-predict-door.steps MAP=egypt7 FACE=x:-1702
#   FACE     AXIS:VALUE, a plane the server never lets the player cross (see
#            hw_predict_trace.py --face); the check then also wants the
#            client never to draw the player 2 units past it.
#   Everything else (BASEDIR, SERVER, ENGINE, MAP, LOAD, JOIN, ...) is
#   tools/hw-drive.sh's; it needs retail data, see there.
#
# Output: hw-drive.sh's <outdir>, plus <outdir>/predict.txt, the summary of
# tools/hw_predict_trace.py over <outdir>/client/qconsole.log.  Exit status is
# hw-drive.sh's if it failed, else (PREDICT=1 only) that of the trace check:
# at least 95% of walk frames drew the player somewhere new, the p95
# post-ack error is under 1 unit, and where both stand still (stopped, or
# held by a door) the drawn and server origins are within 2 units.
#
# Requires: what hw-drive.sh needs, plus python3; with DELAY, unshare
# (util-linux), ip and tc (iproute2) and the sch_netem module.  Run as
#   nix shell nixpkgs#xorg-server nixpkgs#xdotool nixpkgs#imagemagick \
#     nixpkgs#bubblewrap nixpkgs#python3 nixpkgs#iproute2 --command \
#     env -u LD_LIBRARY_PATH DELAY=50ms ./tools/hw-predict-check.sh /tmp/out-pred
set -u

[ $# -ge 1 ] || { sed -n '6p' "$0" >&2; exit 2; }
OUT=$1; shift
HERE=$(cd "$(dirname "$0")" && pwd)
PREDICT=${PREDICT:-1}
case "$PREDICT" in 0|1) ;; *) echo "hw-predict-check: PREDICT is 0 or 1" >&2; exit 2 ;; esac

mkdir -p "$OUT"
OUT=$(readlink -f "$OUT")
# hw-drive.sh wipes its outdir, so the step file lives beside it.
STEPFILE="$OUT.steps"
cp "${WALK:-$HERE/hw-predict-walk.steps}" "$STEPFILE"
# On the command line, not in the steps: see hw-predict-walk.steps.
set -- +hw_predict "$PREDICT" +hw_predict_trace 1 "$@"

if [ -n "${DELAY:-}" ]; then
  for t in unshare ip tc; do
    command -v "$t" >/dev/null 2>&1 || { echo "hw-predict-check: DELAY needs $t" >&2; exit 3; }
  done
  # $0 inside sh -c is the delay; the rest is the command to run behind it.
  # shellcheck disable=SC2016
  unshare -rn sh -c 'ip link set lo up && tc qdisc add dev lo root netem delay "$0" && exec "$@"' \
    "$DELAY" env STEPS="$STEPFILE" "$HERE/hw-drive.sh" "$OUT" "$@"
else
  STEPS="$STEPFILE" "$HERE/hw-drive.sh" "$OUT" "$@"
fi
rc=$?
rm -f "$STEPFILE"
[ "$rc" = 0 ] || exit "$rc"

LOG="$OUT/client/qconsole.log"
if [ "$PREDICT" = 1 ]; then
  python3 "$HERE/hw_predict_trace.py" "$LOG" --check ${FACE:+--face "$FACE"} | tee "$OUT/predict.txt"
  exit "${PIPESTATUS[0]}"
fi
python3 "$HERE/hw_predict_trace.py" "$LOG" ${FACE:+--face "$FACE"} | tee "$OUT/predict.txt"
