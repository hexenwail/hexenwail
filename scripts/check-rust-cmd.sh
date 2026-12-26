#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# check-rust-cmd.sh -- gate for the Rust port of engine/h2shared/cmd.c.
#
# Re-derive all four command scripts from cmd.c and replay the frozen records
# in private Cargo tests with the actual client, nosound, h2ded and hwsv
# predicates. Each case starts in a new process: the registry and aliases have
# process lifetimes. Check callback cancellation and host disposition separately
# because only the checked Rust entry points can return a VM failure.
#
# Requires cc, cargo/rustc, cmake and nm -- run inside `nix develop`.

set -euo pipefail

for arg in "$@"; do
	case "$arg" in
		-h|--help) sed -n '2,/^# Requires/p' "$0"; exit 0 ;;
		*) echo "unknown argument: $arg (try --help)" >&2; exit 2 ;;
	esac
done

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
crate="$root/engine/rust"
work="${WORKDIR:-$(mktemp -d)}"
mkdir -p "$work"
# shellcheck source=scripts/lib/rust-gate.sh
. "$root/scripts/lib/rust-gate.sh"

# The exported surface, in cmd.h order, and the per-target predicates
# engine/rust/cmd_target.c adds, and the layout accessors the replay and
# engine/rust/tests/abi_layout.c call.
symbols=(
	Cbuf_Init Cbuf_Clear Cbuf_AddText Cbuf_InsertText Cbuf_Execute
	Cmd_StuffCmds_f Cmd_StartupScript Cmd_Unalias_f Cmd_Unaliasall_f
	Cmd_Argc Cmd_Argv Cmd_Args Cmd_TokenizeString Cmd_AddCommand
	Cmd_Exists Cmd_AliasExists Cmd_CheckCommand
	Cmd_ExecuteString Cmd_CheckParm ListCommands ListCvars ListAlias
	Cmd_Init
)
predicates=(
	Cmd_TargetHasClientLists Cmd_TargetIsH2W
	Cmd_TargetHasBuiltinStartupScript Cmd_TargetHasMusicDefaults
	Cmd_TargetHasViewDefaults
)
accessors=(
	CmdFunctionC_sizeof CmdFunctionC_alignof CmdFunctionC_offsetof_next
	CmdFunctionC_offsetof_name CmdFunctionC_offsetof_function
	CmdAliasC_sizeof CmdAliasC_alignof CmdAliasC_offsetof_next
	CmdAliasC_offsetof_name CmdAliasC_offsetof_value
	Cmd_MAX_ARGS Cmd_MAX_ALIAS_NAME
)

for tool in cc cargo cmake nm; do
	command -v "$tool" >/dev/null || {
		echo "error: $tool not on PATH -- run this inside 'nix develop'" >&2
		exit 2
	}
done

echo "== 1. build the crate with command, allocator and callback dependencies =="
cargo build --release --offline \
	--manifest-path "$crate/Cargo.toml" \
	--features cmd,sizebuf,zone,msg_io,vm_callbacks,host_save

echo
echo "== 2. audit the C fixtures and replay all four target arms =="
"$crate/cmd/tests/gen_fixtures.sh" --check
replay_log="$work/cmd-replay.log"
if ! cargo test --release --offline --manifest-path "$crate/cmd/Cargo.toml" >"$replay_log" 2>&1; then
	cat "$replay_log" >&2
	exit 1
fi
for test_name in command_replay token_ownership frame_and_reentry_order registry_and_alias_rules callback_cancellation; do
	if [[ $(grep -c "^test $test_name \\.\\.\\. ok\$" "$replay_log") != 4 ]]; then
		echo "FAIL: $test_name did not pass in all four arms" >&2
		cat "$replay_log" >&2
		exit 1
	fi
done
for arm in client nosound h2ded hwsv; do
	fixture="$crate/cmd/tests/fixtures/$arm.txt"
	read -r cases steps bytes < <(awk -F '\t' '/^case / {c++} NF==4 {s++; b+=$3} END {print c,s,b}' "$fixture")
	if (( cases < 10 || steps < 159 || bytes < 60000 )); then
		echo "FAIL: short $arm command fixture ($cases cases, $steps steps, $bytes trace bytes)" >&2
		exit 1
	fi
	echo "  $arm: $cases cases, $steps operations, $bytes trace bytes"
done

echo
echo "== 3. the engine build: hexenwail, h2ded and hwsv =="
engine_build=$(rust_gate_engine_build "$work")
echo "  $engine_build"

echo
echo "== 4. the archive exports the whole ABI exactly once =="
archive="$engine_build/rust/client/libengine_rs.a"
[ -f "$archive" ] || { echo "FAIL: $archive was not built" >&2; exit 1; }
for sym in "${symbols[@]}"; do
	case "$sym" in
		Cbuf_Execute) sym=Cbuf_TryExecute ;;
		Cmd_ExecuteString) sym=Cmd_TryExecuteString ;;
	esac
	n=$(nm "$archive" 2>/dev/null | grep -cE " T $sym\$" || true)
	if [ "$n" -ne 1 ]; then
		echo "FAIL: libengine_rs.a: $sym has $n definitions, expected exactly 1" >&2
		exit 1
	fi
done
for sym in "${accessors[@]}"; do
	n=$(nm "$archive" 2>/dev/null | grep -cE " T $sym\$" || true)
	if [ "$n" -ne 1 ]; then
		echo "FAIL: libengine_rs.a: $sym has $n definitions, expected exactly 1" >&2
		exit 1
	fi
done
echo "  libengine_rs.a: ${#symbols[@]}/${#symbols[@]} functions and ${#accessors[@]}/${#accessors[@]} accessors once"

echo
echo "== 5. exactly one cmd definition, and the predicates, in every target =="
# cmd.c is compiled into all three: COMMON_SOURCES for hexenwail and h2ded,
# HWSV_SOURCES for hwsv, with the SERVERONLY guard inside it.  So every target
# has callers and every target must define the whole surface exactly once, plus
# the per-target predicates engine_rs_attach compiles in.
for bin in hexenwail h2ded hwsv; do
	path="$engine_build/bin/$bin"
	[ -x "$path" ] || { echo "FAIL: $path was not built" >&2; exit 1; }
	for sym in "${symbols[@]}"; do
		n=$(nm "$path" | grep -cE " [Tt] $sym\$" || true)
		if [ "$n" -ne 1 ]; then
			echo "FAIL: $bin: $sym has $n definitions, expected exactly 1" >&2
			exit 1
		fi
	done
	for sym in "${predicates[@]}"; do
		n=$(nm "$path" | grep -cE " [Tt] $sym\$" || true)
		if [ "$n" -ne 1 ]; then
			echo "FAIL: $bin: $sym has $n definitions, expected exactly 1" >&2
			exit 1
		fi
	done
	echo "  $bin: ${#symbols[@]}/${#symbols[@]} cmd symbols and ${#predicates[@]}/${#predicates[@]} predicates exactly once"
done
stray=$(find "$engine_build" -name 'cmd.c.o' | wc -l)
[ "$stray" -eq 0 ] || {
	echo "FAIL: $stray cmd.c object(s) in the engine build" >&2
	exit 1
}

echo
echo "== 6. the legacy command list matches the C's, entry for entry =="
# Cmd_ExecuteString silently ignores a list of removed legacy commands.  A name
# the port drops turns a silent return into "Unknown command"; a name it
# invents turns a diagnostic into a silent return.  Neither is visible to a
# harness probe of one name, so the two lists are compared here directly and in
# order -- this is the check that catches an entry that exists in the port and
# nowhere in the C.
c_legacy=$(sed -n '/static const char \*legacy_cmds\[\]/,/NULL/p' \
	"$root/engine/h2shared/cmd.c" | grep -oE '"[^"]+"' | tr -d '"')
r_legacy=$(sed -n '/static LEGACY_CMDS/,/^\];/p' \
	"$root/engine/rust/src/cmd.rs" | grep -oE 'b"[^"]*"' \
	| sed 's/^b"//; s/"$//; s/\\0$//' | grep -v '^$')
if [ -z "$c_legacy" ] || [ "$c_legacy" != "$r_legacy" ]; then
	echo "FAIL: the legacy command lists differ (C on the left, Rust on the right)" >&2
	diff <(printf '%s\n' "$c_legacy") <(printf '%s\n' "$r_legacy") >&2 || true
	exit 1
fi
echo "  $(printf '%s\n' "$c_legacy" | wc -l) legacy names match the C's, in order"

echo
echo "PASS: Rust cmd -- C fixtures, command and VM callback properties across"
echo "      four target arms, legacy names, ABI and single definitions"
