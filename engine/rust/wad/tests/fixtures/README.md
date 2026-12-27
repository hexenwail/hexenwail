# wad fixtures

`wad.txt` freezes the client build of `engine/h2shared/wad.c` (#475). Run
`engine/rust/wad/tests/gen_fixtures.sh` to regenerate it, or add `--check` to
diff it against C. Replay with
`cargo test --release --offline --manifest-path engine/rust/wad/Cargo.toml`.

`layout` gives the header, lump and picture sizes, alignments where exported,
and field offsets in declaration order. `long` pairs a signed input with the
C `LittleLong` result. `reset` starts a fresh scenario. Other lines have the form:

    load path file | result count base table events error mapping
    info key       | result count base table events error mapping
    data key       | result count base table events error mapping
    pic  header    | result count base table events error mapping

Byte strings are hex; `-` denotes empty, no result or a missing file. Pointers
are byte offsets from the file buffer (`-1` is NULL). `info` returns a table
entry, `data` its payload, `pic` the edited picture including four pixels.
`Foffset;` is a release, `Lflag:path;` a file request (flag 1 for non-NULL
path ID). Events retain call order. The full mapping, including names and
picture bytes, is recorded even on errors. Bad identifiers replace the base
but retain the last count and table; missing files set only the base to NULL.

The C generator catches `Sys_Error` with `setjmp`. Rust runs fatal calls in
children, checks their dedicated exit code and exact observation at the error,
then resumes from that verified state. The replay guards caller strings and
mappings and shifts the base through all four alignments. The odd-offset case
retains the client's unaligned table and picture reads (#249) on supported
Linux hosts. An independent grid checks every leading byte, terminator
position and table alignment, including first-match lookup of duplicate names.
A full 16-byte name is checked in place, never looked up against an identical
unterminated key: that would read beyond both names. Long misses differ before
the end of the table name.

`engine/rust/wad/tests/mutants.sh` runs in a private crate copy. The 26 mutants
are swapped size/disksize fields, reversed `LittleLong`, skipped or interior
free, non-NULL path ID, changed missing-file and bad-ID messages, ignoring each
of the four ID bytes, rounding the table offset down, stopping the load early,
using disksize as size, omitting cleanup, short padding, 15-byte cleanup,
excluding A or Z, stripping high bits, case-sensitive lookup, returning the
first entry, shifting the data pointer, reporting the cleaned miss, copying
height to width and overwriting a pixel.
Both the live differential harness (rebuilding the wad-only engine archive)
and the release replay passed the unmutated baseline and killed all 26.
