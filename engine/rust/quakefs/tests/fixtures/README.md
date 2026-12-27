# quakefs replay

32 client, 26 dedicated and four HexenWorld sessions cover search paths,
archive handling, file errors and registration. Records preserve ordered calls
and results using fixture-relative paths. Use the Nix demo data or `QF_DEMO`
as in `../native.sh`. No game data is bundled with the traces.

Run `scripts/check-rust-quakefs.sh` from the repository in the Nix shell.
Use `../gen_fixtures.sh --check` to audit or omit `--check` to regenerate.
Both the old comparison and the replay caught every `../mutants.sh` probe:

client map registration, base path id, path separator, miss length, archive directory boundary, reject valid pak entries, pak payload offset, demo installation CRC, pk3 size marks, pk3 member count, hw data requirement, testdata opt-in, testdata magic, portal path id, max edicts reset.
