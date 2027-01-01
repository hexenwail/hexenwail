# HexenWorld operator commands (#1171)

`commands.txt` freezes `../original.c`, the hwsv `sv_ccmds.c` from #1170
with #1179, #1180 and #1149. From `engine/rust/sv_ccmds_hw` in the Nix
rust-harness shell, `tests/gen_fixtures.sh` writes the records and
`tests/gen_fixtures.sh --check` regenerates and diffs them. Neither build of
the oracle uses the Rust archive. The release gate is `tests/replay.sh` with
`VARIANT=hwsv RUST_LIB=/path/to/libengine_rs.a`, feature `sv_ccmds_hw`;
add `VM_CALLBACKS=1` for an archive built with `vm_callbacks`. That mode
checks cancellation at SmitePlayer, ClientDisconnect, SpectatorDisconnect,
SV_SendMessagesToAll and SV_SpawnServer with the host disposition check.

Each line gives kind, case number, exit status (5 is Sys_Quit; 1000 plus
signal for a crash), edge-path mask in hex, and a 64-bit digest. The 16
forced cases are ten masters, twelve operator fixes and three quiet restarts.
The other 6,000 are the original xorshift32 cases in order (seed `n`, initial
state `n * 2654435761 + 0x9e3779b9` modulo 2^32, float mode `n % 3`). Each
fresh child registers the actual callbacks and dispatches one to three
command lines through the recorded pointers. The digest folds the full call
log including registration order, then the observed server and client images
(excluding packet entity frames), edicts, globals, cvars, files by open order,
master guard, info strings, flood settings and other command state. The
server and client edict pointers must have their original identities before
being zeroed for hashing across executables. A crash compares by status.

The generator uses IEEE C (`-O2 -fno-fast-math -ffp-contract=off`) on
x86-64 Linux, including the machine's out-of-range integer conversions. It
also compares `-O2 -ffast-math` against IEEE. Differences are allowed on
NaN draws, or restricted to the affected status entries for out-of-range
floors and reciprocal rounding. The frozen run had 68 differences in 1,999
NaN cases, 92 in 117 non-NaN rounding/range cases and none in the remaining
3,884. Of the 6,000 seeded cases, 87 ended in Sys_Quit and none signalled.
The independent `-O0 --coverage` audit reproduced the records and covered
406 executable lines with no exemptions. Both hosts require every logged
outcome and all eight path classes. Rust additionally models dispatch after
quit, the heartbeat clock and setmaster's failure and overflow rules from the
actual operator inputs. The CPU budget remains twice IEEE C for two passes
of the 4,000-iteration operator mix; fast C is reported separately.

The optional replay count selects a prefix of the 6,000 seeds without
weakening the outcome floors. The audit always checks the whole file.
`OUT` keeps build products and logs. `HARNESS_TIMEOUT`, `HARNESS_FASTMATH=0`,
`HARNESS_SKIP_COVERAGE`, `HARNESS_SKIP_BENCH`, `HARNESS_SHOW_FAST`,
`HARNESS_DUMP` (existing log directory) and `HARNESS_MISMATCH_EXIT` are
available for diagnosis. On seeded mismatch the latter requests exit 42;
with dumping enabled each executable separately reproduces its log.

## Mutation inventory

`tests/mutants.sh` copies the engine crate into a temporary directory, builds
release/offline archives serially, and requires a behavioral failure, not a
compiler, linker or runner failure. `WORKDIR` retains logs, `MUTANT_SEEDS`
defaults to 3,000, numeric arguments select IDs and `-- command ...` overrides
the kill command. Control 0 is always included. The substitutions are the
existing #1171 list; 19–22 now target the callback helpers and 43–44 match
the typed cvar pointer cast.

Before retirement, the live differential runner killed IDs 1–57 and the
comment survived. These are individual comparison results: the first batch
covered 1–18; the second covered 19–57 after updating stale substitutions.
The second driver's summary failed after the last verdict; all 57 logs
were checked for an actual mismatch or invariant violation, and both live
control logs for success. Release replay then killed 57/57 in one run, with
the same surviving control. Both used 3,000 seeds and the ordinary callback
ABI. The separate `VM_CALLBACKS=1` release replay matched all 6,016 records
and ran the five fault routes; measured CPU was 0.140 s vs 0.137 s IEEE.

- 0: comment only (must survive).
- 1–7: host-order master port, wrong clock, guard overwrite, seven masters,
  lost `none` override, ignored-count error, ACK instead of ping.
- 8–10: missing flush, stop at 999, retain closed frag log.
- 11–17: select free slot, OR god bit, wrong walk mode, NaN noclip,
  shifted shotgun, ignored health, saturating items cast.
- 18–22: discard start spot, omit flush, kick with ClientKill on bystander
  or victim, kick changing QC time.
- 23–25: smite self leak, zero health, connected target.
- 26–36: saturating CPU, reciprocal packets, wrong loss rounding, integer
  drop rate, short padding, class letter, siege key bit, negative clock,
  unpadded seconds, hours, missing remote zombie row.
- 37–41: strip last letter, retain quote, include connected clients,
  GOD without siege progs, wrong heartbeat.
- 42–47: allow star keys, bypass cvar flags, copy requested value, set key
  early, short localinfo, allow drive colon.
- 48–53: track eleven, duplicate usage, shorter flood message, always enable
  cheats, reverse registration order, bypass cheat guard.
- 54–57: missing restart, noisy restart, map reload, renamed restart.
- 58: operator chat sent at high priority instead of the chat level.
