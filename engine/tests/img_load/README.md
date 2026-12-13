# Replacement image search tests

Tests for `engine/h2shared/img_load.c`: which files the engine looks for when
it searches for a replacement texture, in what order, and which file wins.

## What is checked

- **Probe order for a world texture.** `textures/<map>/<name>` first, then
  `textures/<name>`. In each directory the order is `dds`, `ktx`, `png`, `tga`,
  `jpg`, `pcx`. The test records every path the stub filesystem is asked for
  and compares the whole sequence.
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
- **Off switch.** With `r_external_textures 0`, nothing is probed.

The filesystem, the DDS/KTX parsers and the console are stubs. The test
writes its own images with `stb_image_write` into a `mkdtemp` directory and
removes it afterwards, so the tree holds no binary fixtures.

## Build and run

From the repository root, as CI does:

```bash
nix develop --command sh -c "cc -o imgcheck \
  engine/tests/img_load/imgcheck.c engine/h2shared/img_load.c \
  common/strlcpy.c common/strlcat.c common/qsnprint.c \
  -Iengine/hexen2 -Iengine/h2shared -Icommon \
  -DGLQUAKE -DSDLQUAKE -DGL_DLSYM -D_GNU_SOURCE=1 -D_REENTRANT \
  \$(pkg-config --cflags sdl3) -w -lm"
./imgcheck
```

It exits 0 and prints `imgcheck: all cases passed`, or names each failed check
and exits 1.

Built against the `img_load.c` from before #785 (with the two new functions
stubbed out so it links), 13 checks fail. That run is how the test was shown
to catch the gaps it covers.
