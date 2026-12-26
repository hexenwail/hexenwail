#!/usr/bin/env bash
#
# check-rust-net-h2-fixture.sh -- audit and replay Hexen II's client and
# dedicated Unix transports without building the engine. The full Linux gate
# also checks symbol ownership in the engine binaries. On both macOS ABIs this
# standalone gate exercises native sa_len, ioctl, errno and varargs handling
# against the same portable records, using the host C headers and UDP stack.
# On FreeBSD run by hand with:
#   pkg install -y bash rust libglvnd
#   CPPFLAGS=-I/usr/local/include bash scripts/check-rust-net-h2-fixture.sh
#
# Requires cc and cargo on PATH; nm and cmake are not needed here.
#
# SPDX-License-Identifier: GPL-2.0-or-later

set -euo pipefail

for arg in "$@"; do
	case "$arg" in
		-h|--help) sed -n '2,/^# SPDX/p' "$0"; exit 0 ;;
		*) echo "unknown argument: $arg (try --help)" >&2; exit 2 ;;
	esac
done

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
crate="$root/engine/rust/net_h2"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"

for tool in cc cargo; do
	command -v "$tool" >/dev/null || {
		echo "error: $tool not on PATH" >&2
		exit 2
	}
done

echo '== Auditing Hexen II transport records against the C originals =='
bash "$crate/tests/gen_fixtures.sh" --check
for pair in tables:46 loopback:13 udp:28 init:5 dedicated:31; do
	name=${pair%:*}
	lines=$(wc -l <"$crate/tests/fixtures/$name.txt")
	if [ "$lines" -lt "${pair#*:}" ]; then
		echo "FAIL: short Hexen II $name fixture ($lines records)" >&2
		exit 1
	fi
done

replay() {
	local target=$1 log="$work/$1.log" test
	local args=(--manifest-path "$crate/Cargo.toml" --test replay --release --offline)
	shift
	if [ "$target" = dedicated ]; then args+=(--features h2ded_target); fi
	cargo test "${args[@]}" >"$log" 2>&1 || { cat "$log" >&2; exit 1; }
	for test in "$@" ipv4_wire_contract; do
		grep -Fxq "test $test ... ok" "$log" || {
			cat "$log" >&2
			echo "FAIL: $target missing $test" >&2
			exit 1
		}
	done
	grep '^test result:' "$log"
}
replay client tables loopback udp init loopback_queue
replay dedicated dedicated
echo 'PASS: Hexen II native transport replay (123 records, 5 cases, client and dedicated)'
