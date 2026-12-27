# snd_mix replay

`mix.txt` stores 1,986 DMA and 180 wide-gain records in speaker-count,
format and seed/rate order. Each is a new FNV-1a 64-bit digest of little-
endian data: cache requests (sound index, clock), painted time, voice count,
then each voice’s index, position, end, front and six extra volumes (all i32),
and the entire 65,536-byte ring including untouched bytes. `wide` covers the
11 unclipped stereo sums instead. The generator checks mono and stereo
against the earlier two-channel mixer too. The Rust test and native adapter
must each match the frozen records. The scalar build must also pass.

Run `../gen_fixtures.sh --check` to audit the records against the original C,
or omit `--check` to regenerate. From the crate root use `cargo test --release
--offline` to replay. `../mutants.sh` uses isolated copies. Both the linked
comparison and the replay rejected all 7 mutations:

drop-last, clamp, stereo, stale, filter, volume, cursor.
