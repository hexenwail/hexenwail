# HexenWorld entity updates (#469, G1–G4)

Run `nix develop .#rust-harness -c bash engine/rust/sv_ents_hw/tests/gen_fixtures.sh --check g1` from the repository root, substituting `g2`, `g3` or `g4` for the other slices. Omit `--check` only to regenerate. `scripts/check-rust-sv-main.sh` selects these as `hwents`, `hwdelta`, `hwinv` and `hwplayers`.

The oracle is the original `sv_ents_hw_gN.c` via `c_ref_gN.c`, compiled for hwsv (`H2W`, `SERVERONLY`), with the original case generators and callback recorders. The IEEE `-O2` and `-O0 --coverage` runs must agree. The second `-O2 -ffast-math` copy only reports differences. The common message and sizebuf writers are the engine's. G4 keeps its original dependencies on the ported G1 and G2 (including G2's safe handling of short class-dependent names); the audit checks that Rust `SV_WriteEntitiesToClient` is absent. The test model-index callback now uses the first byte for names shorter than five characters instead of reading before `"abcd"`. No production code or C extracts changed.

`replay.sh` runs the audit and a private offline release Cargo test. The test drives a separate process linked to the production `sv_ents_hw,world_trace_hw` archive and the real `world_target.c` and `sv_ents_hw_target.c`, never the C originals. It checks all batches, the directed records, the exact outcome summary and the original outcome floors. The first batch also supplies independent Rust checks of packed wire length, first matching alpha definition, inventory commit on success but not on fatal exit, and frame capacity, range and order (including frames begun before a fatal exit).

## Records

Each file covers indices 0 through 199999. The seed is the slice's base XOR the index times `9e3779b97f4a7c15` modulo 2^64, followed by the original xorshift draws. `batch END DIGEST` covers the preceding 500 consecutive indices, END exclusive. `record.h` folds each integer and each length-prefixed span (native 64-bit words, zero-padded final word, x86-64 Linux) with the FNV-1a xor/multiply step, restarting at each line. `directed COUNT DIGEST` covers the additional C-defined cases. `outcomes:` is the complete tally. Digests are compact regression checks, not collision-free byte dumps.

Every call includes its fatal status and ordered log, including callback arguments, console output and fatal text. Every message includes cursize, overflow status and the entire buffer through maxsize, including untouched bytes. Additional observations:

| Slice | Seed base | Observations | Executed C lines |
| --- | --- | --- | ---: |
| G1 | `853c49e6748fea9b` | Fat PVS pointer identity, entire PVS, leaf/model calls, every missile admission result, packed writes including repeat emissions | 101 |
| G2 | `6a09e667f3bcc909` | Alpha offset, definition and string lookups, packet updates, edict and model lookups | 132 |
| G3 | `3c6ef372fe94f82b` | Inventory message and lookups, client from 4096 bytes before `old_v` to the end, complete source edict | 251 |
| G4 | `6a09e667f3bcc908` | Player and entity messages and lookups, complete built frame; separately enforce unchanged client prefixes, viewer tail, distinct delta frame and generated edicts | 155 |

All executable lines ran, no exemptions; hwsv does not compile MGNET. G1 also records repeated leaves at ±8, a solid-only tree and a full 8191-byte PVS. G4 records the mixed visibility frame. Rust-only checks retain the cases unsafe to run in C: G1 leaf counts 65505, 65535 and −40 must stop before a write; G2 model lengths 64, 100, 4 and 0 must give the defined lookup and fatal behavior. All four 200,000-case release replays passed.

## Mutation evidence

The named inventories and substitutions are in `../g1_mutants.sh` through `../g4_mutants.sh`. Run with no arguments for all, or pass 1-based indices. The default is 50,000 cases plus directed checks; `HARNESS_CASES` selects a prefix of complete 500-case batches. Each inventory was run on private source copies against the original live harness and the frozen replay. The verdicts matched by index and name:

| Inventory | Run | Live kills | Replay kills | Survivors |
| --- | ---: | ---: | ---: | --- |
| G1 | 56 | 52 | 52 | #1 comment, #27 full at >=32, #43 closed ice window, #50 four raven frame bits |
| G2 | 68 | 67 | 67 | #1 comment |
| G3 | 44 | 43 | 43 | #1 comment |
| G4 | 70 | 69 | 69 | #1 comment |

G1 includes 18 shared traversal mutations and retains the three equivalence proofs. G4 includes the two shared visibility and three appearance mutations. A kill requires an explicit mismatch, not a compiler failure, timeout or crash. In particular G4 #45 (frame count not reset) is caught by checking entity numbers in the partially completed frame on the first fatal exit, before later stale data can crash the encoder.
