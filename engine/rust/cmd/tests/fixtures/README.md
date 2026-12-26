# cmd replay

Client, sound-disabled client, h2ded and hwsv command streams cover 45
scenarios and 696 operations. Each file starts with the ABI layout, then
cases and ordered operation records with the trace length and digest.
The native support retains the engine parser, callbacks and target predicates.

Run `scripts/check-rust-cmd.sh` from the repository in the Nix shell.
Use `../gen_fixtures.sh --check` to audit or omit `--check` to regenerate.
Both the old comparison and the replay caught every `../mutants.sh` probe:

wrong alias value offset, short command buffer, split quoted semicolon, drop inserted text, token clamp off by one, wrong borrowed args, wrong parameter index, allow registration after init, wrong duplicate diagnostic, ignore cvar collision, case sensitive dispatch, wrong source, drop legacy entry, alias query diagnostic, wrong alias value, client lists on servers, HW null callback diagnostic, forget built-in startup, wrong retail view, wrong config migration version, ignore callback cancellation, continue buffer after failure.
