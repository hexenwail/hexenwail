# H2 registration, level startup and inventory (#1746)

From the repository root on x86-64 Linux run `nix develop .#rust-harness -c bash engine/rust/sv_main/map/tests/gen_fixtures.sh --check init` (also `inv` and `spawn`). Omit `--check` to replace a corpus. `RUST_GATE_PARTS="init inv spawn" nix develop .#rust-harness -c bash scripts/check-rust-sv-main.sh` runs the optimized original, gcov, independent release replay, checked VM cancellation and symbol checks. For just the save compatibility prefix use `nix develop .#rust-harness -c bash engine/rust/sv_main/map/tests/replay.sh inv --smoke`.

Each build of the recorder links one implementation. The original files are `sv_main/tests/sv_main_{init,inv,spawn}_h2.c`. A row includes the last case number and an ordered FNV-1a 64-bit fingerprint of statuses, lengths and serialized bytes. A first difference identifies a single fork or a batch of at most 100 in-process calls. The reader checks counts and terminal success, not just a matching prefix.

- `init`: one registration and 100,000 calls through the registered functions, including all protocol, max-edicts and dump paths. Check argv, edict and cvar pointer identity before excluding relocation addresses. Compare console, registration order, file contents and all state bytes. 101 executable original lines.
- `inv`: 190 directed cases then 36,000 generated, one row per child. Page links, host and client inventory are indices; a level name must be the actual pointer returned by the string service. Include file bytes, stream flags, unread input, call order and persistent state. The original stops before 611 item overruns and 443 premature EOFs. Both require the port to report Host_Error at the same byte. Fourteen calls exhaust their CPU timer in a cyclic chain; watchdog failures are not comparable outcomes. A separate Rust-only check requires an abort on null pages. 137 executable original lines.
- `spawn`: per serveronly, glquake and websoft, 4,000 forked spawns including changelevel, 20,000 checklists, 40,000 guarded titles and 20,169 thresholds. The first 169 thresholds are individual boundaries. Separately test the threshold partition on the integer square from −2 through 32, the Rust-only submodel abort, and cancellation before and during both settle frames on initial and subsequent spawns. 243 executable original lines.

`sv_main/tests/{init,inv,spawn}_mutants.sh` contain every named substitution. They build in private trees. The mutation limits are 20,000 init calls, 9,000 generated inventory calls and 1,500 full spawns per variant plus all checklist/title/threshold cases. The live controls used the same tables and limits, including the checked callback selectors. A synchronous child fault is observable; compiler, launcher and watchdog failures do not count.

| Campaign | Entries | Live kills | Replay kills | Equivalent | Comment control |
| --- | ---: | ---: | ---: | ---: | ---: |
| init | 63 | 60 | 60 | 2 | 1 |
| inv | 79 | 76 | 76 | 2 | 1 |
| spawn | 204 | 198 | 198 | 5 | 1 |

Verdicts matched by name, including the null-page signal at inventory case 344 and failure to abort on the first out-of-bounds submodel slot. The unmodified controls passed.
