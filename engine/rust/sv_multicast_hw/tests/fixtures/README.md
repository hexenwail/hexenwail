# HexenWorld multicast records

From `engine/rust` in `nix develop .#rust-harness`:

```sh
sv_multicast_hw/tests/gen_fixtures.sh --check
cargo build --release --offline --features sv_multicast_hw
VARIANT=hwsv RUST_LIB="$PWD/target/release/libengine_rs.a" sv_multicast_hw/tests/replay.sh
sv_multicast_hw/tests/mutants.sh
```

Omit `--check` to regenerate. `gen_fixtures.sh` compiles the unmodified
`tests/original.c` from HexenWorld's `sv_send.c`, with the `c_` prefix its
diagnostics expect. The only Rust features enabled for the audit are
`msg_io,sizebuf`, shared dependencies of both original callers. The
production child links `sv_multicast_hw_target.c` and the supplied archive,
not the C multicast implementation. Both processes use `sv_init.c` storage
and the separate `sv_spawn_hw/tests/original.c` `SV_CalcPHS` to construct the
same 65-leaf map inputs. Flags include `H2W`, `SERVERONLY`, `-O2`,
`-fno-fast-math` and `-ffp-contract=off`.

`replay.sh` audits first, then runs the private Cargo test in release mode.
The wrappers share native build and process helpers with `sv_user_hw`.
`rows` pins both visibility tables. The remaining 174 records carry the
kind, operation, stage limit (zero for default), recipient mask, callback
count and FNV-1a 64-bit digest. The digest includes ordered leaf queries,
points, entity numbers, diagnostics and masks during delivery, metadata and
**entire** staging, reliable and datagram buffers for all slots, including
untouched tails. Pointers are checked against the actual storage and names,
not serialized. Numeric fields use native little-endian bytes. For NaN and
positive overflow the driver checks each platform-dependent particle byte
in the stage and every recipient before encoding it in x86 form: x86
converts to INT_MIN, AArch64 saturates. The raw float packet stays bitwise.

- 60 sends include masks, solid/missing/terminal leaves, PHS expansion,
  sound channels, precache and brush origins, particles, rain and wrapping.
- 102 stage boundaries split seven wire formats through exact fit.
- 12 fatal children preserve partial writes and messages, requiring the
  specified `SV_Error` or `Sys_Error` exit rather than a signal.

A separate Rust property checks 390 deliveries: a single visible bit in
all 65 positions against three windows of 32 spawned clients, on reliable
and datagram paths. It checks both the exported mask and actual writes.
Two interleaved 60,000-iteration process-CPU batches per side retain the
mixed sound, particle, rain and specific-send tape and the 2x Rust ceiling.

## Mutation evidence

The clean baselines passed. `sv_multicast_hw/tests/mutants.sh -- bash
tests/run_diff_harness.sh` before retirement and `sv_multicast_hw/tests/mutants.sh`
afterward each killed **10/10** using isolated release builds. Build errors,
timeouts and missed edits are not kills. Both ran the same controls:

- `spectator`: skip the last client slot.
- `height`: query a point one unit below the listener.
- `terminal`: exclude leaf 65 from valid rows and bits.
- `visibility`: select the PHS for a PVS multicast.
- `specific`: invert the requested mask.
- `reliability`: route ALL_R to the datagram.
- `attenuation`: double the wire scale.
- `precache`: ignore the final sound slot.
- `brush`: use the entity origin instead of its centre for routing.
- `rain`: duplicate the horizontal direction in the vertical byte.
