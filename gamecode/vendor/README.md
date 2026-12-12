# gamecode/vendor: upstream sources, not build inputs

## What is here

`jsHexen2-progs/` is a submodule of
[KoMiKoZa/jsHexen2-progs](https://github.com/KoMiKoZa/jsHexen2-progs), a
bug-fix fork of Raven's HexenC. Its single `portals/` progs plays both the
original Hexen II campaign and Portal of Praevus.

## It is upstream for both game code trees

Since 2026-12-12 (GitHub #731), jsHexen2-progs is upstream for
`gamecode/hc/h2` (the base game, `data1/progs.dat` and `progs2.dat`) and
for `gamecode/hc/portals` (Portal of Praevus). This reverses the earlier
policy (#166), under which it was a reference tree and our .hc always won.

The policy now: track upstream, and keep our documented deltas on top.

- Every upstream commit is ported into both trees. Code that exists only
  in Portal of Praevus (the Demoness, PoP-only monsters, items and
  weapons) goes into `portals` alone.
- Where upstream conflicts with a fix of ours recorded in
  `gamecode/README`, reconcile the two so both intents hold, or decline
  with a written reason.
- Port by meaning, not by blind patch. Our trees still differ from
  upstream around the changed lines, and our `hcc` differs from the
  jsHexen2-hcc upstream builds with (see the 2026-12-12 entry in
  `gamecode/README` for the constructs it cannot compile).

Our base is still uHexen2 1.29c, from
[sezero/uhexen2-hcode_archive](https://github.com/sezero/uhexen2-hcode_archive),
as `gamecode/README` records.

## It does not build anything

`progs.dat` is compiled only from `gamecode/hc/{h2,portals,hw,siege}`. The
`gamecodeSrc` filter in `flake.nix` does not include this directory.

## Syncing

`REVIEWED` records the last upstream commit that has been triaged. To see
what is outstanding:

```sh
git -C gamecode/vendor/jsHexen2-progs fetch
git -C gamecode/vendor/jsHexen2-progs log --oneline $(cat gamecode/vendor/REVIEWED)..origin/main
```

For each commit, port it to both trees (or `portals` alone for PoP-only
code), adapt it, or decline it, and record the upstream ref in a dated
`gamecode/README` entry. Then bump the submodule pointer and `REVIEWED`
together, so the pointer means "reviewed to here", and restamp
`gamecode/hc/*/ident.hc` to the entry's date.
