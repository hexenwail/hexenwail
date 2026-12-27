# render_vis replay

GL and GLES share 170 records. Websoft uses 105. Both C generation and
the Rust replay exercise visibility sets, traversal, culling and projection.
All 30 mutations were caught by both.

Run `../gen_fixtures.sh --check` in the Nix shell to audit the records,
or omit `--check` to regenerate. `scripts/check-rust-render-vis.sh` runs
the release gate. `../mutants.sh` uses private source copies:

efrag upper bound, reflection reuse, novis cache reuse, negative novis, PVS leaf bias, PVS partial byte, ancestor marks, shader bit bias, mask cache eye, mask sky, mirror world pass, ninety degree planes, contact cull, screen slopes, clip transform, corner indexes, rotated brush, splitter, entity dedup, entity capacity, bad entity, sky surfaces, far clip, liquid faces, mirror chains, lightmap status, backface epsilon, multiplayer draw, node key, coplanar order.
