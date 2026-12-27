# HexenWorld master and initialization traces (#469, I1/I2)

From the repository root, in `nix develop .#rust-harness`, run
`bash engine/rust/sv_main_hw/master/tests/gen_fixtures.sh --check i1` or
`--check i2`. Omit `--check` to regenerate. `scripts/check-rust-sv-main.sh`
selects these as `hwmaster` and `hwinit` respectively.

The sources are `sv_main_hw_i1.c` and `sv_main_hw_i2.c` through the original
`c_ref_i1.c` and `c_ref_i2.c` in `sv_main_hw/tests`. Only C supplies expected
master and initialization behavior. I2 also calls I1's original C network
init. As in the live comparison, the engine's shared sizebuf, message and
info-string helpers run for real; the generator's helper archive does not
include `sv_main_hw`. Both builds use hwsv headers (`H2W`, `SERVERONLY`),
the real target facts, and epoch 1767323045 for the executable banner.
Signed wrapping is explicit for the sequence boundary.

Each file covers all 200,000 original seeds, in order. The xorshift state is
`base ^ (index * 0x9e3779b97f4a7c15)` modulo 2^64, with bases
`0x510e527fade682d1` (I1) and `0x6a09e667f3bcc908` (I2). Each inclusive
500-seed range starts a fresh 64-bit digest. For each seed, XOR in the
trace length, the byte digest of the trace, then the sampled server-state
digest (zero if not needed), multiplying by 1099511628211 after each XOR.
Byte digests use the same step per byte. All use the former harness's
basis 1469598103934665603. The last line contains the exact outcome counts;
Cargo also checks the original outcome floors and every seed range.

* **I1** records all calls in each one-to-five-operation sequence, including
  packet destinations, bytes, transmissions, formatting, console output,
  file identities, port selection and fatal overflow. Each step records
  the clock bits, sequence, message and buffer, file state, ports, client
  states and argument count. Every 97th seed checks that all other bytes of
  `svs` are still zero. The 599,283 operations include 24,354 exact-threshold
  heartbeats, 11,490 wraps and 15,104 fatal overflows. The second close of
  a frag log remains observable: the original clears the wrong file pointer.
* **I2** records the ordered initialization, console flags, format and text,
  registrations, command and callback identities, command buffer execution,
  map fallback, fatal kind and messages, heap, host, protocol, map, fraglog,
  serverinfo and local model state. Up to six actual registered callbacks
  run per seed. Every 13th seed checks the entire zero prefix of `svs` and
  digests the remaining bytes including stale tails, encoding the two
  live log-buffer addresses by slot. There were 40,724 protocol failures,
  33,134 map failures, 126,142 returns and 955,656 callback calls.

The original scripted side effects still run between calls. The optimized
and coverage C runs agreed on all records, and gcov covered all 50 I1 and
148 I2 executable lines without exemptions. The engine's `-O2 -ffast-math`
copy differed on zero seeds. Only I1 permits differences on cases with
non-finite clocks (6,035 such cases).

The offline release Cargo tests launch an isolated recording host linked to
the actual engine archive without the original C. I2 uses `vm_callbacks`,
checks `SV_TryInit` cancellation at `server.cfg`, `+map`, `map demo1` and
failure to spawn, and checks the real hwsv terminal disposition. Separate
Rust models check heartbeat timing, sequence wrap and packet bytes for all
33 active populations, and cross accepted and rejected protocols with the
developer switch and all four map outcomes.

## Mutation evidence

`sv_main_hw/tests/i1_mutants.sh` and `i2_mutants.sh` retain the numbered
lists (pass indices to select a subset). They build private copies and count
only a differing trace as a kill. Six substitutions needed fresh anchors:
I1 32–33 for the netchan cast; I2 75, 78, 79 and 81 for the command helpers
and the checked and legacy error branches. Stale or partial substitutions
and compile failures do not count.

The same named mutations were run in batches against private copies of
the retired live hosts (50,000-case limit, first mismatch, legacy I2 entry)
and the frozen release replay (checked I2 entry). The runtime kill sets
matched by number and name: I1 2–49 (48/48), I2 2–81 (80/80). Both #1
comment controls survived both runs. I2 #5, shortening the callback's
serverinfo capacity by one, first differed at live seed 687 and replay
range 500–999. All other kills occurred in the first 500-seed range.
