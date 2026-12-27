# Hexen II client parser (#1746)

`tests/gen_fixtures.sh` from `engine/rust/cl_parse_h2` writes the two traces;
`tests/gen_fixtures.sh --check` re-derives and diffs them. The generator links
`tests/original.c` (SHA-256
`e9d2b4cb9f01071f11fdc9850826d17cb9593c69b412e85d1f76ba01b8dcba09`),
`engine/h2shared/{msg_io,sizebuf}.c` and `common/strlcpy.c`, not Rust. Each
renderer runs in its own process. `packets.c` retains the directed streams
and assertions from the live gate, including the two #579 wire images.

Each line records, in order:

```
group packet bytes wire-hash status cursor badread protocol signon peak state-hash events trace-hash
```

Wire and state are 32-bit FNV-1a, the latter over the old field list (including
previous poses, delta frames and page links as indices). The event digest is
64-bit FNV-1a over the complete ordered callback lines, including cursor,
bad-read flag, name, arguments and errors. Hashes restart for each packet;
client state does not. Status 0 is normal, 1 Host_Error, 2 Sys_Error and 3
Host_EndGame. There are 150 packets per layout (89/58/2/1), with 1,832
callbacks on GLQUAKE and 1,814 on WEBSOFT. The first 17 packets are also run
separately by `scripts/check-rust-cl-parse-h2.sh inventory`.

`cargo test --release --offline` links the production Rust modules and the
real `engine/hexen2/cl_parse.c` dispatcher to the test host. The unterminated
item after the inventory prefix is Rust-only: C would loop on id -1. The
host requires a bad-message error at the end of the packet. Each run has an
eight-second execution limit. Independent Rust tests drive `H2_ParseNext`
directly for every packed 16-bit sound channel and each of 32 slots over
1–24 inventory pages, including count-only updates and the next signon.

## Mutation evidence

`tests/mutants.sh -- COMMAND` ran the original two-process trace comparison
before retirement. The command rebuilt the optimized panic-abort archive
with `cl_parse_h2`, `msg_io`, `sizebuf` and `strlcpy`, linked the old packet
host to each decoder and compared successful runs. `tests/mutants.sh` now
builds release tests with `--no-run` before running them. Both used isolated
copies and a passing unmodified baseline; all 14 compiled and were killed
on both sides. The gate repeats `--finale` and requires a trace mismatch,
not a build failure, timeout or crash.

| Change | Live | Replay |
| --- | --- | --- |
| Allow a wrong-gamecode Quake finale | trace | trace |
| Read extended inventory in old protocol 21 | assertion | assertion |
| Keep the item-id flag in the count | assertion | assertion |
| Limit inventory to seven pages | assertion | assertion |
| Reverse inventory callback ids | trace | trace |
| Flip the low model glow flag | trace | trace |
| Increase keepalive interval to 50 s | trace | trace |
| Use two packed sound channel bits | trace | trace |
| Wrap large JS angles at 180 degrees | trace | trace |
| Flip static alpha's low bit | trace | trace |
| Invert the entity extension bit check | assertion | assertion |
| Shorten puzzle names by one byte | trace | trace |
| Invert seek suppression of stufftext | trace | trace |
| Report current instead of peak packet size | trace | trace |
