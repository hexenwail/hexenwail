# Client movement and movetype dispatch (#1746)

Run `../gen_fixtures.sh --check` here inside `nix develop .#rust-harness` to
rebuild and compare all six text files. Omit `--check` to regenerate. `PORT`
(`walk` or `move`), `VARIANT` (`h2` or `hw`) and `VM_CALLBACKS` (`1` or `0`)
select a subset. The two `replay_*.sh` gates audit the selected original,
then use Cargo's release/offline test with the corresponding production
`RUST_LIB` and an `OUT` directory. No C implementation of the slice under
test is linked into that replay.

## Provenance and records

The reference is `../../../tests/sv_phys_{walk,move}_{h2,hw}.c` through
`c_ref.c` or `c_ref_move.c`, with the dedicated server headers and the real
world and physics layout shims. The Rust dependencies are the earlier
slices only: `sv_phys` for walk; `sv_phys_walk,sv_phys_push` for move, plus
`world_trace_hw` for HW and `vm_callbacks` for the callback builds. Walk
keeps its observable toss stub; move supplies the original toss even to
client movement. As before, zero-initialization defines C's otherwise
unwritten steptrace. The `-O0 --coverage` reference must hit all executable
lines (201/13 walk, 140/159 move on H2/HW), except the SHA-pinned H2 walk
counter wrap after 2^31 frames. The timeout is `HARNESS_TIMEOUT` (default
600 seconds), with a five-second profiling timer in each fatal probe.

Both scripts start xorshift64* at `0x2545f4914f6cdd1d`. Walk runs 3,000
worlds × 40 calls; move runs 2,500 × 24, including whole frames. The
original world, player, mover, edge and scripted QuakeC sequences run in
order. The `_plain` move files omit the blocked callback on brushes, which
changes subsequent worlds' outcomes. Walk's successful stream is identical
with or without callbacks.

`batch` gives the inclusive final case and a 64-bit digest of 200 ordered
call kinds and results. `records.h` folds native 64-bit words then trailing
bytes by xor and multiplication by 1099511628211, starting at
14695981039346656037. Records were generated on little-endian x86-64 Linux.
Each snapshot includes every edict and area node (links and children encoded
by arena-relative identities, not addresses), VM globals, console, sound
and callback log bytes, log length, call counter and return. Walk adds the
trace; move adds host/server times, walk stamp and edict count. NaN fields
and printed `-nan` are normalized. Forked calls contribute the return and
state digest or the fatal function and message; a crash is not a result.
`outcomes` keeps the distribution and `total` counts cases, forks and fatals.
The replay enforces the batch sequence, totals and original outcome floors.

`route` identifies the first successful frame, prefix length and prefix
digest for each cancellation site. The replay cancels that site in a fork
of the pre-frame state and checks the prefix, stopped state, released walk
guards, actual host disposition and H2's next listen tick. The successful
parent must still emit the same route records. Standalone failed-think and
failed-PlayerPreThink probes are separate. Independent checks include
immersion, vertical friction, inactive slots, input preservation, HW sweep
velocity, water transition isolation, frame clocks and retouch countdowns.

## Mutation controls

`../mutants.sh` builds isolated release archives, requires green unmodified
baselines, then requires a runtime mismatch for each single edit. A build
failure, timeout or missing test marker does not count. The same edits were
run with `-- COMMAND` against the optimized live `run_{walk,move}_harness.sh`
build/run functions with `VM_CALLBACKS=1` before removing them. All eight
produced explicit mismatches on both sides. The live column gives the first
reported case, not a claim about a process exit alone.

| Variant | Mutant | Live case | Release replay first evidence |
| --- | --- | ---: | --- |
| H2 walk | waist | 238 | immersion, case 238 |
| H2 walk | unstick-edge | 42 | batch 200 |
| H2 walk | wall-tangent | 21 | batch 200 |
| HW walk | short-sweep | 1 | batch 200 |
| H2 move | bounce-stop | 350 | batch 400 |
| H2 move | spawn-guard | 76 | blocked route at 173 |
| HW move | newmis-frame | 8 | trigger route at 27 |
| HW move | mintic | 118 | retouch, case 118 |
