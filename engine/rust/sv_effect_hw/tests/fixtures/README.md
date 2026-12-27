# HexenWorld server effects (#1153)

`gen_fixtures.sh` builds the unmodified `../original.c` on Linux x86-64
(hwsv, `H2W`, `SERVERONLY`) with both `-O2 -fno-fast-math -ffp-contract=off`
and `-O2 -ffast-math`. Its only Rust dependencies are the release `msg_io`
and `sizebuf` features. Both executables use the frozen multicast and PHS
implementations and the same randomized visibility and edicts. Run in
`nix develop .#rust-harness` from the repository root:

```sh
tests=engine/rust/sv_effect_hw/tests
bash "$tests/gen_fixtures.sh" --check
cargo build --offline --release --features sv_effect_hw --manifest-path engine/rust/Cargo.toml
VARIANT=hwsv RUST_LIB=$PWD/engine/rust/target/release/libengine_rs.a bash "$tests/replay.sh"
bash "$tests/mutants.sh"
```

Omit `--check` only to regenerate `effects.txt`. The replay entry point runs
that audit before the private offline release test crate. Replay uses the real
`sv_effect_hw_target.c` with `-DVM_CALLBACKS` (including `SV_TrySendEffect`),
regardless of the engine archive's `VM_CALLBACKS` setting; no C effects are
linked. `OUT` selects the working directory. The optional replay argument
selects a prefix of up to 14,000 seeds; count and path floors still apply.
`HARNESS_TIMEOUT`, `HARNESS_FASTMATH=0`, `HARNESS_SKIP_BENCH=1` and
`HARNESS_SKIP_COVERAGE=1` retain the local diagnostic controls. The full gate
runs the second IEEE build with gcov, requiring every executable line of
`original.c` (no exemptions). CPU timing is separate from the fixture: two
identical passes of the original workload per implementation; Rust must take
no more than twice the IEEE C CPU time.

## Records

The first 11 `D` records are the ordered malformed and boundary load streams;
the remaining 14,000 `S` records are seeds 0 through 13,999 in order. The seed
chooses parse, send, multi, seed, save, load or mixed by residue modulo 7;
`(seed / 7) % 3` selects unrestricted, finite or no-NaN inputs. SplitMix64
starts at `seed * 0x2545f4914f6cdd1d + 7` (wrapping). Each record stores the
exit status and a 64-bit FNV-style digest (little-endian words followed by
remaining bytes). It covers all metadata including the path mask and lengths,
all 256 slots, QuakeC globals, multicast mask, headers and complete backing
buffers for the server and clients, exact save bytes and unread suffix,
close state and ordered binary engine call log, even on fatal exits. Buffer
pointers must point at their own storage (or be null before setup) and names
must be null; addresses are cleared before folding. The fixture is tied to
the native little-endian Linux ABI and libc float formatting/scanning.

The freeze recorded 14,011 cases, including 3,693 fatal exits. Compared to
IEEE C, fast C differed on 198 of 4,669 NaN cases, all with NaN `sv_ce_scale`;
it agreed on all 4,680 finite cases (including the 11 streams) and all 4,662
infinity-only cases. The audit rejects any non-NaN difference.

Each path must occur in at least 20 cases; each effect type 1–74 must appear
at least five times in each of parse, send, save and load. The original
hand-computed wire, slot, warning, stream, VM/status and fatal checks run
separately from the records. #1156 and #1201 invariants run on each case.
The Rust properties independently model the seed recurrence and a full
256-record load with repeated indices, old/new tails, exact save ordering and
an unread next section. IEEE C divides for `SV_seedrand`, whereas the engine
and Rust multiply by the float reciprocal: directed checks cover all 9,968
results; seeded logs record the resulting integer state. Only Rust is asked
for the out-of-range multi IDs (C would overread).

## Mutation matrix

The original `effect_mutants.sh` list is retained in `../mutants.sh`. The
live run used the pre-retirement driver, IEEE and fast C objects, a private
release archive and private adapter, with 3,000 seeds plus all directed cases.
Coverage and timing are not mutation criteria. `MUTANT_SEEDS` adjusts the
replay prefix. The comment control (0) runs even with a numeric selection;
compilation and link errors are not kills.

The live and frozen runs each killed **63 of 63** compiled mutants on that
same prefix; the comment-only control passed both (3,011 records, 791 fatal).

| IDs | Perturbations in order |
| --- | --- |
| 1–5 | scale zero; fifth bolt origin; owner at edict limit; world-relative bubble origin; tripmine broadcast |
| 6–10 | rain coord; fountain short; saturating drilla speed; saturating bubble offset; no chain material |
| 11–15 | missing volley seed; four turnable bolts; stale client list; swapped multicast modes; uncleared staging |
| 16–20 | expiry equality; saturating type byte; uncleared slot; return zero; flame length |
| 21–25 | bone spin from angles; tripmine lifetime; three-bolt mask; stale ID count; float velocity |
| 26–30 | seed modulus; IEEE quotient; missing quake newline; ignored bad header; reject 256 effects |
| 31–35 | accept index 256; retain old slots; adapter omits fatal close; ID off by one; doubled save count |
| 36–41 | missing skin; rounded expiry; step down; uncleared multi slot; bad parse claims slot; bad parse changes return |
| 42–46 | never save tails; always save tails; first field only; negative zero set; never read tails |
| 47–51 | tail at EOF; no blank skip; no old line-end skip; unchecked tail scan; missing tail newline |
| 52–56 | frame length for frame; missing smoke frame; bone spin from PARM4; stale repeated slot; float time addition |
| 57–63 | fatal floor explosion; stale return; return zero; repeated warning; no warning; clear dropped slot; edict offset scaled by four |
