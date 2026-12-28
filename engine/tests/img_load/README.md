# Replacement image search tests

Tests for `engine/h2shared/img_load.c` and `img_dds.c`: replacement search,
format precedence and image decoding.

## What is checked

- **Probe order for a world texture.** `textures/<map>/<name>`,
  `textures/<map>/textures/<name>`, `textures/<name>`, then `<name>`.
  In each directory the order is `dds`, `ktx`, `png`, `tga`,
  `jpg`, `pcx`. The test records every path the stub filesystem is asked for
  and compares the whole sequence.
- **DDS.** Raw RGB and RGBA masks, padded rows, truncation, dimension caps,
  decoded-only callers and fallback. Supported compressed DDS and KTX win
  at the same priority; a mod's raw image still beats a base KTX.
- **Legacy packs.** A direct model or effect path wins before those three
  `textures/` roots. Map-specific art does not follow the next map. A mod's
  fallback beats a more specific base path, including across extensions, and
  an unreadable image falls through to the next usable one.
- **Lookup count (#1225).** One model skin's full material search (the
  skin, `_norm`, `_bump`, `_orm`, `_gloss`) in a mod over the base, inside a
  lookup batch as a map load runs it, stays within 32 filesystem questions:
  29 existence checks in the skin's own `models/`, each candidate directory
  asked once, and the winning PNG opened. Before the fix the same search
  asked 58 existence checks, half of them under a `textures/models/` no
  searchpath had. The base PNG must still win.
- **Liquid names.** `*rtex346` is looked up as `#rtex346`.
- **JPEG.** A `.jpg` decodes, has no alpha, ranks below `.png` and `.tga` in
  the same directory, and a per-map `.jpg` still beats a shared `.png`.
- **TGA types.** Uncompressed (type 2) and run-length (type 10) files, 24 and
  32 bit, all decode the right way up. Type 10 is what 620 of the 1522 TGAs in
  the jsHexen2 retexture pack use (#785).
- **Sprite frames.** `models/bspark.spr` frame 3 is `models/bspark_3.<ext>`,
  decoded formats only. Group members are numbered `frame*100+i`.
- **Sky layers.** `<sky>_solid` and `<sky>_alpha` load as a pair or not at
  all. A per-map `_alpha` pairs with a shared `_solid`, which is how the
  jsHexen2 pack ships some maps.
- **2D.** `gfx/menu/conback.jpg` is found by the HUD/menu loader.
- **TGA types.** A type 2 file at 16 bits per pixel decodes too (through
  stb_image), the right way up.
- **Size cap.** A PNG or JPEG exactly `IMG_MAX_DECODE_DIM` wide loads and one
  a pixel wider is refused (`STBI_MAX_DIMENSIONS`). The cap is 8192 natively and
  4096 in the browser build; CI builds the test a second time with
  `-DIMG_MAX_DECODE_DIM=4096` to cover the web value.
- **tRNS.** An RGB or grey PNG whose transparency is a `tRNS` colour key
  counts as having alpha, and the keyed texel decodes transparent. stb 2.30
  already reports such files as 4 or 2 channels; this pins it.
- **Sky fill colour.** `IMG_AverageOpaqueColor`, which gives a replaced sky
  its `r_fastsky` colour, averages only texels with non-zero alpha and leaves
  the colour alone for a fully transparent or compressed layer.
- **Off switch.** With `r_external_textures 0`, nothing is probed.

The filesystem and console are stubs. The test writes its own images
into a `mkdtemp` directory under
`$TMPDIR` (else `/tmp`) and removes it afterwards, so the tree holds no binary
fixtures.

The font overrides are checked at run time
by `tools/check-ext-fonts-purge.sh` across map changes, `vid_restart` and a
`game` change; it needs the retail data.

## Build and run

From the repository root, as CI does:

```bash
nix develop --command rustc --edition=2021 -O --crate-type=lib --emit=obj engine/rust/src/lookup_batch.rs -o lookup_batch.o
nix develop --command sh -c "cc -Wall -Wextra -o imgcheck \
  engine/tests/img_load/imgcheck.c lookup_batch.o engine/h2shared/img_load.c \
  engine/h2shared/img_dds.c \
  common/strlcpy.c common/strlcat.c common/qsnprint.c \
  -Iengine/hexen2 -Iengine/h2shared -Icommon \
  -DGLQUAKE -DSDLQUAKE -DGL_DLSYM -D_GNU_SOURCE=1 -D_REENTRANT \
  \$(pkg-config --cflags sdl3) -lm"
./imgcheck
```

It builds with no warnings at `-Wall -Wextra`, and is also clean under
`-fsanitize=address,undefined`. It exits 0 and prints `imgcheck: all cases
passed`, or names each failed check and exits 1.

Built against the `img_load.c` from before #785 (with the two new functions
stubbed out so it links), 13 checks fail. That run is how the test was shown
to catch the gaps it covers.
