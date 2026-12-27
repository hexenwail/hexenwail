# HexenWorld client and frame records

Run `gen_fixtures.sh --check h4a` (or `h4b`, `h4c`) in the rust-harness
shell. Omit `--check` only to replace a fixture intentionally. The generator
builds the corresponding untouched `../../../tests/sv_main_hw_h4?.c`
through `c_ref_h4?.c` with the hwsv headers, H2W and SERVERONLY. It records
only the IEEE C entry points. The archive supplies the same dependencies as
before (message and info helpers, earlier slices and the frame's heartbeat);
`nm` rejects exported Rust implementations of the slice under audit.

Each file is 800 consecutive batches of 250 cases. The number is the
exclusive end of the batch; the hex digest folds the complete ordered call
log with its length, case index, every edict byte and the raw server-static
image every 97th case (31st for direct connect), starting with case zero.
Each filled connection slot is also hashed immediately, before another
request can overwrite it. The word-at-a-time FNV variant in `records.h`
uses four lanes and folds all tails. Process addresses become buffer identity,
edict index and download number; padding and unused buffer bytes are retained.
The drivers preserve the case seeds and scripts, including stateful user IDs
and the preceding frame's end time, and enforce the original outcome floors.

* **H4a:** client drops, timeout and zombie boundaries, scripted console,
  password flags, progs changes, downloads, fatal reliable-buffer overflow.
* **H4b:** request tokens, filtering, reconnects, refusals and limits,
  protocol choice, full new clients and spawn parameters. Replay also
  checks all four temp-buffer guard sizes and three checked VM failures.
* **H4c:** packets (including stale short reads), channel and frame callbacks,
  all timing bits, statistics, shared helpers and master datagrams. The
  eight cancellation cases include the siege drop and nested rcon map.

`replay.sh` takes the part and hwsv archive selected by the sv_main gate.
The release/offline Cargo test launches a fresh process per test, without
linking the original. The separate Rust properties check password-bit and
flag combinations, protocol negotiation with sequential IDs, and frame
count wrap, latch and elapsed time. Checked connection/frame callbacks
must return 0 on success and 1 at the injected failure without continuing;
only then is the real hwsv error disposition exercised.

## Freeze results

On x86-64 Linux the optimized and coverage-build IEEE records agreed.
All 200,000 cases per slice passed release replay and both test groups
passed in each invocation. There were no gcov exemptions.

| Slice | Executed C lines | Observations | Live kills | Replay kills |
| --- | ---: | --- | ---: | ---: |
| H4a | 59 | 498,278 operations, 880 fatals | 58/60 | 58/60 |
| H4b | 98 | 499,814 requests, 107,047 accepts, 313 fatals | 74/77 | 74/77 |
| H4c | 48 | 500,139 frames, 1,840,205 packets | 49/51 | 49/51 |

The engine-flags C run differed in no H4a or H4b case. H4c had 139,720
cases differing only in time sums (124,480 with finite inputs), none
elsewhere. The audit still fails on a finite/in-range H4a difference,
any H4b difference, or any finite H4c difference outside the sums. Replay
has no timing exemption: every IEEE bit contributes.

The complete numbered lists and equivalence arguments are in
`../../../tests/h4a_mutants.sh`, `h4b_mutants.sh` and `h4c_mutants.sh`.
The same 50,000-case prefix and ordinary sv_main_hw release profile were
used for both comparisons, using private trees and reusing compiled
mutant archives across the live and replay probes. Stale channel-cast and
callback-helper substitutions were retargeted before scoring. Only
observed mismatches count as kills, not compiler or runner errors. The
verdict agreed for every name and index. Survivors on both sides: the
three #1 comment controls, H4a #41 (zombie test as else), H4b #68
(spectator stored after userinfo) and #71 (flood protection not reset),
and H4c #24 (local start time).
