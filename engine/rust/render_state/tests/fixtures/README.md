# render_state replay

GL and GLES records project each pipeline snapshot after two identical binds.
The `.calls` files hold POSIX checksums and byte counts for the complete
GL, GLES and SDL_GPU adapter traces. `record.c` emits order, brush, model,
indexed sprite and coverage records for native and websoft, folding each
32-bit word (including float bits) with FNV-1a. The live comparison killed
19 mutations. The new indexed sprite case catches the twentieth: the old
input grid never reached the 127/255 transparent palette branch.

Run `../gen_fixtures.sh --check` in the Nix shell to audit the records,
or omit `--check` to regenerate. `scripts/check-rust-render-state.sh` runs
the release gate. `../mutants.sh` uses private source copies:

blend, effective, index, range, offset, program, keep, cube, target, uniform, sort, depth, explicit, water, liquid, alias, sprite, stipple, threshold, shadow.
