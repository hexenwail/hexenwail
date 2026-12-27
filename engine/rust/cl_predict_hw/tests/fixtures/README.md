# HexenWorld client prediction

Copyright (C) 2026 Hexenwail contributors. GPL-2.0-or-later.

From the repository root, run `nix develop .#rust-harness -c bash
engine/rust/cl_predict_hw/tests/gen_fixtures.sh --check` to audit `prediction.txt`.
Omit `--check` to regenerate. The C-only generator uses `original.inc` and
`original_frame.inc` with the native client's layouts and PlayerMove adapter.
The scenario is deterministic, with no random input. The Rust replay needs
neither a C compiler nor engine data:

```sh
cargo test --release --offline --manifest-path engine/rust/cl_predict_hw/Cargo.toml
```

The native gate separately links the shipping client adapter and Rust archive
against the same goldens. It also round-trips both usercmd formats through the
real writer and reader. Both native runs time 5,000 seven-command frames plus
the render remainder, requiring eight PlayerMove calls on the measured frame.
Timings are not fixture data.

## Records

Hashes are 64-bit FNV-1a over the little-endian native representations on the
64-bit client targets. Floating-point contraction is disabled in the C driver.

- `wire count hash`: every decoded command and rounded frame duration for
  -1024 through 1024, including signed half-angle steps and clamped moves.
- `select limit radius count hash`: all 77 limit/radius combinations over 320
  solids. The hash covers all 320 output indices including the poisoned tail.
- `frame number reach calls predictor native`: all 430 consecutive frames.
  `predictor` includes the entire 128-slot ring (even stale entries), ack state,
  flags, correction, error, choke and clamp state. `native` folds every incoming
  PlayerMove structure in order, including unused slots, followed by all client
  prediction, trace, entity, timing, initialization and recovery fields. Model
  addresses become exact null/world/door/decoration IDs. The 23,483 calls include
  the two interruptions on step three of frames 18 and 123; the next frame must
  recover without committing the abandoned command.

## Mutation coverage

`bash engine/rust/cl_predict_hw/tests/mutants.sh` works only on temporary
copies. The previous live differential and the Rust-only replay each killed
the same 28 mutations, after a passing unmodified baseline:

- Lower frame ceiling, raise negative move bound, reverse negative angle bias,
  decode angles unsigned, narrow impulse mask.
- Exclude exact acks, reuse predicted status, retain choke on record, lose the
  no-history button seed, reverse newer-entry correction, store origin instead
  of velocity, shorten the bad-error streak, invert respawn snap, multiply by
  the decay constant, reverse the stale-ack guard.
- Split at 50 ms, inject a later-fragment impulse, inject a partial impulse,
  invert choke hold, keep invisible prediction valid, invert overflow fallback,
  subtract the drawn offset, shrink the reach margin.
- Reverse tie stability, reduce selection capacity, use unrotated brush bounds,
  test the wrong corpse bit, test the wrong crouch bit.
