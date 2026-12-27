# HexenWorld server packets: frozen C observations

Run `bash engine/rust/sv_main_hw/packets/tests/gen_fixtures.sh --check h1`
from the repository root in `nix develop .#rust-harness`; substitute `h2`
or `h3` for the other slices. Omit `--check` only to regenerate. The
`hwuserinfo`, `hwfilter` and `hwconnless` gate parts run the corresponding
release replays using hwsv's archive and headers. H3's gate archive enables
VM callbacks; the rcon cancellation check also runs the real host disposition.

## Source and format

The oracles are `sv_main_hw_h{1,2,3}.c` and `c_ref_h{1,2,3}.c` in
`engine/rust/sv_main_hw/tests`, unchanged. The driver for each slice retains
the original case enumeration and recorder. Only the IEEE C run contributes
records. The audit also compiles the original with `-O2 -ffast-math`,
counts H1 differences, forbids H2 differences, and forbids H3 differences
for finite in-range times. The coverage pass repeats the observations and
must produce identical records. No C implementation of the slice is linked
in replay. Both modes keep the original shared dependencies: in particular
H3 calls the archive's `SV_CalcPing` and `SVC_DirectConnect`, the latter
stopping at password refusal. `sv_main_hw_target.c` supplies hwsv facts.

Each file covers all 200,000 seeded cases on Linux x86-64. `batch N digest`
ends at exclusive case index N. Endpoints are 1, 10, 100, then each multiple
of 1,000. The accumulator resets after each batch. `records.h` mixes each
field's byte length, native 64-bit words and remaining bytes, then the case
index, by XOR and multiplication by 1099511628211 modulo 2^64. The outcome
line and supplementary counts are also frozen. Replay checks the batch
schedule, exact records and original individual floors. The original
per-process time limits apply to the drivers, not compilation.

- **H1**, seed `510e527fade682d1`: userinfo extraction, full client update
  and ping. Records cover the call log (including formatting and fatals),
  fatal status per stage, client prefix, netchan rate, edict, all four info
  buffers and rotation, message bytes through maxsize, cursor, overflow and
  ping. The client edict link is checked by identity rather than recording
  its address. Other clients and edicts must be untouched; uniqueness,
  userinfo agreement, stale reads, quote refusals and endless renames retain
  their checks. The Rust property uses arithmetic progressions with 0–64
  positive ping samples.
- **H2**, seed `6a09e667f3bcc908`: 1,100,629 filter operations. Records
  cover the call log including console, arguments, files, packets, return
  values and per-operation slot hashes, plus all 1,024 final slots, count
  and filterban. The sender must not change. For groups of 128 or more
  digits only Rust receives the full group: C's local number array would
  overflow. As before C gets the decimal low byte and the replay normalizes
  the corresponding log text. The Rust property sweeps each address byte
  and four ban settings against a wildcard rule installed with `addip`.
- **H3**, seed `3c6ef372fe94f82b`: 375,343 packets and 124,642 log checks.
  Records include tokenization, argument accesses, redirects, commands,
  console and packet traces, read status and the fraglog fields after each
  operation. Protected server and packet state must not change; every 997th
  case also checks the whole server-static object apart from writable log
  fields. The Rust property checks the ten-minute and 4,096-byte boundaries,
  wrapping sequence and which buffer is cleared.

Generation reached 112, 69 and 87 executable lines respectively, no
exemptions. Engine-flag differences: 4,253 in H1 (none with all inputs
finite and conversions in range), zero in H2 and H3. The three release
replays and their independent property tests passed.

## Mutations

The indexed lists, names and equivalence proofs remain in
`engine/rust/sv_main_hw/tests/h{1,2,3}_mutants.sh`. Invoke with no arguments
for the whole list, or with one-based indices. The default 50,000-case
prefix may be changed with `HARNESS_CASES`; a partial batch is completed.
All edits and builds use private copies. Only a runtime mismatch counts as
a kill, never a build failure or timeout.

The original live comparison and the frozen replay agreed on every index
with the default prefix and `sv_main_hw` release archive. The private runs
reused compiled C objects and, where available, the very same mutant
archives keyed by the edited Rust sources. H3 #59 and #60 initially made
no edit; both substitutions were retargeted to the current `execute_string`
call and `Ok(())` return, then both were killed on each side.

| Slice | Run | Live kills | Replay kills | Surviving control | Surviving equivalents |
| --- | ---: | ---: | ---: | --- | --- |
| H1 | 82 | 78 | 78 | 1 | 4, 33, 62 |
| H2 | 51 | 48 | 48 | 1 | 2, 45 |
| H3 | 60 | 57 | 57 | 1 | 6, 9 |
