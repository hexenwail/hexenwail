# Client VM records

`gl.txt` and `soft.txt` come from the C implementations in
`engine/rust/pr_client/tests/original.c`, `engine/rust/pr_client/tests/builtins_original.c` and
`engine/h2shared/pr_edict.c`, with `common/crc.c` and `common/qsnprint.c`.
From the repository root, run
`nix develop .#rust-harness -c engine/rust/pr_client/tests/gen_fixtures.sh --check`;
omit `--check` to regenerate. Neither generation nor the check links Rust.
The cases use the native little-endian, 64-bit layouts, GLQUAKE and
WEBSOFT + WEBQUAKE respectively. Only GL calls the scissor hooks.

`cases.c` supplies the same directed scenarios as the former differential
(no random stream). Each renderer records 11 input images, seven rejections,
nine QC entries and 61 normal builtin calls. `image` identifies the header,
first opcode, function names by offset and whole-file CRC. `hunk`, `context`,
`enter` and `state` record allocation timing, live globals CRC including tail
slack, function/argument words, image ownership and string slot counts. Host
calls are interleaved with `#` return triples and resolved strings. The HUD
and shutdown failures include allocation of a temporary string, error source,
stack reset, release and a second shutdown; the invalid second print argument
must not suppress the first. Native assertions check pointer identities,
server VM restoration and unchanged input image and builtin arguments.

`cargo test --release --offline --manifest-path engine/rust/pr_client/Cargo.toml`
builds both production hosts with `PR_EXEC_LIVE` and `engine-rs` features
`pr_exec_live,vm_callbacks`. The Rust replay requires normal exit and exact
records independently of the generator. `entry_matrix` also models all 16
entry-point subsets, varying dimensions, argument persistence across calls
and an abort originating on the server. The host observes `PR_ExecuteProgram`
at entry, not execution of the synthetic QC bytecode or actual rendering.

## Mutation comparison

`tests/mutants.sh -- bash scripts/check-rust-pr-client.sh` against the
pre-retirement gate: **21/21 killed**. `tests/mutants.sh` against the
production replay: **21/21 killed**, same set. Both ran a clean baseline and
changed only `src/pr_client.rs` in a private copy; build errors are not kills.

- Image admission and binding: `version`, `fields`, `globals`, `stride`,
  `builtin-entry`, `duplicate`, `prefix`.
- Events and parameters: `restore`, `shutdown`, `version-word`, `hud-size`.
- Host actions and results: `print-order`, `extension`, `substring`,
  `text-width`, `subpic`, `alpha`, `palette`, `scissor`, `raw-stat`, `player`.
