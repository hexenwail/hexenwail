# msg_io fixtures

`msg_io.txt` freezes `engine/h2shared/msg_io.c` for the single Rust implementation
of both protocols (#475). `../gen_fixtures.sh` builds the original with the C
sizebuf twice, once with the Hexen II headers and once with the HexenWorld
headers and `-DH2W -DSERVERONLY`. The Hexen II output must equal everything
before `layout` in the HexenWorld output. Only the latter has the angle16,
line and usercmd operations. No engine archive is needed to regenerate it.

    bash engine/rust/msg_io/tests/gen_fixtures.sh           # rewrite
    bash engine/rust/msg_io/tests/gen_fixtures.sh --check   # audit both C modes
    cargo test --release --offline --manifest-path engine/rust/msg_io/Cargo.toml
    bash engine/rust/msg_io/tests/mutants.sh               # needs perl and cargo

The 308 records are deterministic directed cases (the old harness had no RNG):

    sizebuf <sizeof>
    layout <usercmd size> <alignment> <offsets in declaration order>
    write <primitive> <argument> <wire bytes>
    packet <default bytes> <readcount> <badread>
    read <operation> <result or argument> <readcount> <badread>

Integers are decimal. Floats are 32-bit hex patterns, including negative zero,
denormals, infinities and NaN payloads. Byte strings are hex including any NUL;
`-` denotes empty data or no argument and `null` a null string pointer. The
mixed packet encodes the original round trip. `packet` starts a read sequence;
`other` selects the supplied alternate bytes, `default` switches back, `rewind`
resets both globals directly and `sticky` sets badread. Short and long commands
include the complete 28-byte HexenWorld struct with padding; both all-fields
messages are read at every truncation point. The fixture records the x86-64
ABI and compiler behavior: high-byte signed shifts wrap, and out-of-range
quantizer conversions yield INT_MIN. C does not guarantee these answers on
other platforms. Such differences are not filtered out of `--check`.

The replay also checks every signed short, coordinate and angle code against
little-endian bytes, all 256 command masks in both formats, the two independent
string buffers and the 2047-byte cap. Only byte storage is offset; the structs
remain aligned. The Rust sizebuf used by the engine backs the replay.

All 37 mutants failed both the live three-way oracle and the release replay.
`../mutants.sh` changes only a temporary copy, stripping layout assertions so
the swapped fields have to fail at runtime. The mutations are:

- Swap buttons/impulse offsets; clamp char; mask byte; shift short by 7;
  duplicate a long byte; reverse float bytes; drop string NUL or null write.
- Saturate overflow; truncate positive or negative coordinates or positive
  angles; change the angle16 scale.
- Lose angle3, change side scaling or always send light.
- Ignore the selected buffer, retain it on default reset, keep badread or keep
  the cursor on reset.
- Zero-extend char or short; reject an exact byte fit; advance on short failure;
  shift a long by 23 or omit its badread; accept three float bytes or lose sign.
- Read signed string bytes, reduce the cap or stop lines at CR; change the
  coordinate or angle16 read scale or read unsigned angles.
- Clear only part of a command, read unsigned side movement or always read light.
