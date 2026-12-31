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
  upstream around the changed lines.  Since GitHub #796 both trees are
  built with the jsHexen2-hcc upstream builds with, so a construct that
  compiles there compiles here.

## Never into hw or siege

Upstream fixes go into `h2` and `portals` only. The HexenWorld trees,
`gamecode/hc/hw` and `gamecode/hc/siege`, are frozen (GitHub #767):
existing HexenWorld servers run that game code, so it must keep behaving
as it does, and that includes keeping its bugs. Do not port an upstream
commit there, even one whose code is the same in all four trees. Since
GitHub #773 they are uHexen2's released 1.29b game code plus our
`ident.hc`, and they move only when uHexen2 ships a release, to that
release's sources; unreleased uHexen2 commits do not go there either. The
build fails if hw or siege compiles to different code
(`tools/hw_freeze.py`, `gamecode/fieldsets/{hw,siege}.frozen`). See the
policy at the top of `gamecode/README`.

Our base is still uHexen2 1.29c, from
[sezero/uhexen2-hcode_archive](https://github.com/sezero/uhexen2-hcode_archive),
as `gamecode/README` records.

## Our gamecode does not build from it

Our `progs.dat` files are compiled only from `gamecode/hc/{h2,portals,hw,siege}`
(`h2` and `portals` with jsHexen2-hcc since GitHub #796, `hw` and `siege`
with `hcc-hw`, the Rust port of the #706 code generator).
The `gamecodeSrc` filter in `flake.nix` does not include this directory.

## The variant ships the pinned commit, built with upstream's compiler

The pinned commit also ships unmodified, as the `jsHexen2` game-code setting
(`sv_gamecode 3`, GitHub #731). `packages.gamecode-jshexen2` fetches the
pinned commit by hash, so a flake fetched without submodules still builds. It
compiles `portals/` the way upstream's README says, with upstream's compiler,
jsHexen2-hcc (`packages.jshexen2-hcc`, built from source with no
patches, and the compiler of our own `h2` and `portals` images too). The result installs as
`share/hexenwail/variants/jshexen2/portals/progs.dat`. To identify the source
and compiler used for an installed image, read
`share/hexenwail/variants/jshexen2/SOURCE.txt`. It records the gamecode commit
and the compiler version and revision. The build copies Windows-cased files
under the lowercase names `Progs.src` uses on Linux; no file content changes.

There is one pointer, and it means both things: our trees are synced to here,
and the variant ships this. `tools/test_gamecode_variant.py` fails unless the
submodule pointer, `REVIEWED` and the `rev` in `flake.nix` are the same commit.
The variant's build pins the sha256 of the resulting `progs.dat`, the file the
#162 audit compared (results in `gamecode/README`). A bump therefore takes
the new `rev` and source `hash` in `flake.nix`, a re-run of that audit, and
the new output sha256.

## Syncing

`REVIEWED` records the last upstream commit that has been triaged. Every
commit from the root (78436a8, Raven's 1.12a source) up to it has been
triaged, for both trees: the history before 3f409bc in the
`gamecode/README` entry headed "jsHexen2-progs 78436a8..3f409bc", the rest
in the sync entries below it. To see what is outstanding:

```sh
git -C gamecode/vendor/jsHexen2-progs fetch
git -C gamecode/vendor/jsHexen2-progs log --oneline $(cat gamecode/vendor/REVIEWED)..origin/main
```

For each commit, port it to both trees (or `portals` alone for PoP-only
code), adapt it, or decline it, and record the upstream ref in a dated
`gamecode/README` entry. Then bump the submodule pointer, `REVIEWED` and the
variant's `rev` in `flake.nix` together, so the pointer means "reviewed to
here" and "the variant ships this". Restamp `gamecode/hc/{h2,portals}/ident.hc` to the
entry's date (not `hw` or `siege`, which are frozen).
