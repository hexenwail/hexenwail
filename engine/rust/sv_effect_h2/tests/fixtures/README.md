# H2 server effects

Run `VARIANT=client bash engine/rust/sv_effect_h2/tests/gen_fixtures.sh --check`
inside the Nix harness shell; repeat with `VARIANT=h2ded`. Drop `--check`
to refresh. Both targets produced the same records. Only the message writers
and buffers are shared with the release archive. The generator builds the
unmodified effects C twice, auditing fast math against IEEE on every case.
Coverage repeats the IEEE run; only the unreachable second switch default
and its error call are exempt.

Each row records phase, seed, cumulative cases, fatal exits and overflow
prints, then a 64-bit FNV-style checksum of the block. It folds lengths,
unaligned native words and tail bytes of the input save text and complete
child observations, including every slot, call, message, lightstyle, stream
position and unread byte. The Linux x86-64 fixtures use the native numeric
and libc conventions of the original harness. The 9,327 directed cases
checkpoint every 128 observations; the six random operations checkpoint
every 50 seeds. Full replay checks 27,327 observations (11,932 fatal) per
target plus 2,048 independent expiry and slot selection probes.

The original and frozen runners each caught all 46 mutations on h2ded
with all directed cases and 300 seeds. The comment control survived.
`tests/mutants.sh` uses a private source tree. The numbered probes are:

0. a comment changes
1. range test at a zero sv_ce_scale
2. earthquake range 701
3. teleporter puffs range 300
4. range not squared
5. a client exactly at the range gets it
6. sv_ce_max_size inclusive
7. inactive clients tested
8. smoke frame sent at protocol 18
9. fountain float angles for any js client
10. snow flags as a short
11. a slot expiring now is not free
12. NaN to int is not INT_MIN
13. bone avelocity from PARM4 again (#1201)
14. bones expire after 1
15. loaded chunk type masked to 7 bits
16. smoke saved 1.12 style at protocol 18
17. protocol-18 save drops the smoke frame again (#1158)
18. -0 counts as set (#1158)
19. body saved origin only again (#1158)
20. body tail written when unset (#1158)
21. body tail never read (#1158)
22. body tail read at EOF (#1158)
23. body line blanks not skipped (#1158)
24. old body line end not skipped (#1158)
25. body skin scan unchecked (#1158)
26. 1.11 smoke load does not push back
27. effect count doubled
28. jsHexen2 layout named at 63
29. truncated lightstyles leave the file open
30. a chunk forgets the last u
31. QC gets the slot plus one
32. rain color saturates
33. effect type saturates
34. load does not clear the table
35. teleporter body skin not sent
36. bad starteffect type claims its slot (#1158)
37. bad starteffect type sets the return (#1158)
38. a repeated load index keeps the old slot (#1158)
39. bad load index leaves the file open (#1158)
40. bad load type leaves the file open (#1158)
41. malformed effect leaves the file open (#1158)
42. a short effect loads (#1158)
43. a vector.s last scan unchecked (#1158)
44. a failed effect header ignored (#1158)
45. a legacy gravity well refused (#1158)
46. gravity well saved without color
