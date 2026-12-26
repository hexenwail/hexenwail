#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Linux UDP: integrated client <-> hwsv, C-only and current in both directions.
# Use the all-switches-off build in scripts/lib/rust-gate.sh, also configured
# with -DBUILD_HEXENWORLD=ON. BASEDIR needs retail data1/, hw/ and hwprogs.dat.
#
#   C_CLIENT=/tmp/c-ref/build/bin/glhexen2 C_SERVER=/tmp/c-ref/build/bin/hwsv \
#   RUST_CLIENT=result/bin/hexenwail RUST_SERVER=result-hwsv/bin/hwsv \
#   nix shell nixpkgs#util-linux -c scripts/check-rust-hw-peer.sh
#
# Default: negotiate 100, force legacy 25 and 26. HW_PROTOCOLS=100 for one
# dialect. Set KEEP=1 to retain successful logs. Missing game data exits 77.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/scripts/lib/hw-data.sh"
BASEDIR=${BASEDIR:-$HOME/hexen2}
hw_require_data "$BASEDIR" || exit 77
for bin in "${C_CLIENT:?}" "${C_SERVER:?}" "${RUST_CLIENT:?}" "${RUST_SERVER:?}"; do
	[[ -f $bin && -x $bin ]] || { echo "Not executable: $bin" >&2; exit 2; }
done
if [[ $C_CLIENT -ef $RUST_CLIENT || $C_SERVER -ef $RUST_SERVER ]]; then
	echo 'Supply distinct C-only and current binaries' >&2
	exit 2
fi
command -v script >/dev/null || { echo 'Requires util-linux script' >&2; exit 2; }
read -ra protocols <<<"${HW_PROTOCOLS:-100 25 26}"
(( ${#protocols[@]} )) || { echo 'Expected an HW protocol' >&2; exit 2; }
work=$(mktemp -d "${TMPDIR:-/tmp}/hw-peer.XXXXXXXX")
echo "HexenWorld demo1, $(uname -sm) UDP loopback; logs: $work"
cleanup() {
	if [[ $? == 0 && ${KEEP:-0} != 1 ]]; then rm -rf "$work"; fi
}
trap cleanup EXIT

run_pair() (
	local direction=$1 client=$2 server=$3 protocol=$4
	local run=$work/$direction-$protocol port command pid clientpid=
	local -a force=()
	if [[ $protocol != 100 ]]; then force=(-protocol "$protocol"); fi
	echo "HW $protocol $direction: $client -> $server"
	mkdir -p "$run"/{server/hw,client/{data1,hw}}
	# Keep a local install's name, bindings and startup commands out of the run.
	touch "$run"/client/data1/{config,autoexec}.cfg "$run/server/hw/server.cfg"
	# In particular the old server would otherwise index the shorter H2 table.
	for side in server client; do
		cp "$root/gamecode/res/hw/strings.txt" "$run/$side/hw/"
	done
	# A pty is required for hwsv console I/O; keep it open through disconnect.
	mkfifo "$run/console"
	exec 3<>"$run/console"
	printf -v command '%q ' "$server" -basedir "$BASEDIR" -userdir "$run/server" \
		-ip 127.0.0.1 -port 0 "${force[@]}" +deathmatch 0 +coop 0 +skill 0 +map demo1
	TERM=xterm SHELL=$(command -v bash) timeout -k 3 150 script -qefc "exec $command" /dev/null \
		<&3 >"$run/server.log" 2>&1 &
	pid=$!
	trap 'kill "$pid" ${clientpid:+"$clientpid"} 2>/dev/null || :; wait || :' EXIT
	for ((i=0; i<200; i++)); do
		grep -aq 'Average leafs visible' "$run/server.log" && break
		kill -0 "$pid" 2>/dev/null || break
		sleep .05
	done
	port=$(sed -nE 's/^IP address [^:]+:([0-9]+).*/\1/p' "$run/server.log")
	if [[ ! $port =~ ^[1-9][0-9]*$ ]] || ! grep -aq 'Average leafs visible' "$run/server.log"; then
		echo "FAIL: server did not spawn demo1; see $run/server.log" >&2
		exit 1
	fi
	# Do not guess how many frames a signon takes. Loop a short cfg until
	# the client sees its own spawn, then atomically replace it with input.
	cat >"$run/client/data1/hwpeer.cfg" <<EOF
alias w5 "wait;wait;wait;wait;wait"
alias w25 "w5;w5;w5;w5;w5"
alias sample "w5;viewpos"
connect hw://127.0.0.1:$port
exec hwstep.cfg
EOF
	echo 'w25;exec hwstep.cfg' >"$run/client/data1/hwstep.cfg"
	cat >"$run/move.cfg" <<'EOF'
w25
viewpos
+forward
w5;w5
-forward
w25;viewpos
+jump
sample
-jump
sample;sample;sample;sample;sample;sample;sample;sample
w25;w25;viewpos
disconnect
w5;quit
EOF
	SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy timeout -k 3 120 "$client" \
		-basedir "$BASEDIR" -userdir "$run/client" -nolan -hwport 0 -nosound -condebug \
		-window -width 320 -height 240 +developer 1 +host_maxfps 72 +vid_vsync 0 +name player +exec hwpeer.cfg \
		>"$run/client.log" 2>&1 &
	clientpid=$!
	while kill -0 "$clientpid" 2>/dev/null; do
		if grep -aq 'HexenWorld player 0 spawned' "$run/client/qconsole.log" 2>/dev/null; then
			mv "$run/move.cfg" "$run/client/data1/hwstep.cfg"
			break
		fi
		sleep .1
	done
	wait "$clientpid" || { echo "FAIL: client exited abnormally; see $run/client.log" >&2; exit 1; }
	clientpid=
	printf 'quit\n' >&3
	wait "$pid"
	trap - EXIT
	if ! grep -aq "HexenWorld protocol $protocol, game hw, .*player 0)" "$run/client/qconsole.log" ||
	   ! grep -aq 'HexenWorld signon complete: demo1\.' "$run/client/qconsole.log" ||
	   ! grep -aqE 'player (joined the game|entered the game)' "$run/server.log" ||
	   ! grep -aq 'player dropped' "$run/server.log" ||
	   ! grep -aq 'Client player removed' "$run/server.log" ||
	   grep -aqE 'Malformed HexenWorld|Host_Error|FATAL ERROR|timed out' "$run/client/qconsole.log" "$run/server.log"; then
		echo "FAIL: protocol, signon or disconnect; see $run" >&2
		exit 1
	fi
	awk '/HexenWorld signon complete/ { ready=1 }
	     ready && /Viewpos: \(/ {
	         sub(/^.*Viewpos: \(/, ""); sub(/\).*/, "")
	         if (++n == 1) { x=$1; y=$2; z=$3; start=$0 }
	         if (n == 2) moved=($1 != x || $2 != y)
	         if ($3-z > rise) rise=$3-z
	         end=$0; height=$3-z
	     }
	     END {
	         printf "  %s -> %s; jump +%d\n", start, end, rise
	         if (n != 12 || !moved || rise < 8 || height < -1 || height > 1) exit 1
	     }' "$run/client/qconsole.log" || { echo "FAIL: walk, jump or landing; see $run" >&2; exit 1; }
	echo "PASS: HW $protocol $direction signon, movement, jump, landing, disconnect"
)

for protocol in "${protocols[@]}"; do
	case $protocol in 100|25|26) ;; *) echo "Unknown HW protocol: $protocol" >&2; exit 2 ;; esac
	run_pair C-to-Rust "$C_CLIENT" "$RUST_SERVER" "$protocol"
	run_pair Rust-to-C "$RUST_CLIENT" "$C_SERVER" "$protocol"
done
