# link_ops fixtures

`link_ops.txt` freezes the original `engine/h2shared/link_ops.c` (#475).
Regenerate with `bash engine/rust/link_ops/tests/gen_fixtures.sh` or add
`--check` to diff without replacing it. Replay without C with
`cargo test --release --offline --manifest-path engine/rust/link_ops/Cargo.toml`.

    layout <size> <alignment> <prev offset> <next offset>
    reset <scenario>
    clear|remove|before|after <node> <anchor or -> <pairs> <forward> <backward>

Size and offsets are in pointer widths, alignment in pointer alignments.
`reset` gives all links dirty, non-null pointers to a separate poison target.
Each operation records all `(prev,next)` pairs, in order `01234567H` (eight
nodes and the sentinel `H`). `.` is the poison target. Walks record payload IDs
recovered from the embedded links; `-` means empty and `!` after nine visits
means the walk did not return to `H`. Both sides check payloads and adjoining
canaries at every step. Links require native alignment, not byte-buffer offsets.

The 12 sequences cover empty and single-node lists, head/tail and interior
insertion, removal and relinking, stale neighbours, repeated and absent removals,
duplicate insertion and removal, self-insertion on isolated and live links, and
inserting an already adjacent node. The malformed rings are intentional. Removing
a node with null neighbours would dereference null in C and is not exercised.
The independent flat-order test removes every position twice and reinserts it
in every gap, via both insertion functions, at lengths 1 through 8.

`bash engine/rust/link_ops/tests/mutants.sh` (Perl and Cargo) edits a temporary
copy only. The replay and the retired live harness both killed the same 19:

- Report one pointer for size, alignment 1, or the wrong offset for either field (4).
- Omit either self-link on clear (2).
- Omit either neighbour update on removal, or clear the removed link (3).
- For each insertion, misdirect either link of the inserted node, omit either
  neighbour update, or skip an insert when already adjacent (5 per direction).
