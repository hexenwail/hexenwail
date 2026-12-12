# Backlog

Carried over from the beads tracker when it was retired: the lower-priority
items that were **not** migrated to GitHub Issues, one line each.  Anything
actively being worked on lives in GitHub Issues instead.

The original ids are kept because commit messages, code comments and the docs
under `history/` reference them.  They are breadcrumbs into the reasoning behind
a change, not live tickets -- there is no tracker to look them up in.

If one of these becomes real work, open a GitHub issue for it and delete the line
here; delete it too once the work is done.  An id that is no longer listed here
either became a GitHub issue, whose body ends "Tracked in beads as <id>", or was
finished, which `git log -S'<id>' -- docs/BACKLOG.md` shows.  For the issue,
`gh issue list --repo hexenwail/hexenwail --state all --search '"Tracked in beads as <id>" in:body'`.
On 2026-12-11, 91 lines here were already issues (34 open, 57 closed) and were
removed by matching that line exactly.

## P2 — worth doing (5)

- **Mod mist clumping returns at r_alias_blend_depthwrite 1 — needs a fix that is not a global depth-write ban** `uhexen2-t9uv` — uhexen2-gwtq was closed by 096ee3e5d, which banned depth writes for every blended alias branch. uhexen2-g842 reverted that to opt-in (r_alias_blend_depthwrite, default 1 = vanilla) because i…
- **Hexen II community hub — static site** `uhexen2-96ii` — The Hexen II community has no durable home. The two hubs it has relied on are gone or going:
- **Port vkQuake's compute water warp (cs_tex_warp.comp)** `uhexen2-ivqh` — Source: vkQuake Shaders/cs_tex_warp.comp, 40 lines.
- **Runtime-verify the MIDI callback deferral on Windows (uhexen2-99v0 follow-up)** `uhexen2-rr4z` *(blocked)* — Follow-up to uhexen2-99v0 / uhexen2-q646, fixed in commit c9ecbc982. engine/h2shared/midi_win.c is Windows-only (PLATFORM_SOURCES, WIN32 branch of engine/CMakeLists.txt), so nothing in that…
- **Reply to Inky with the MapSearch suggestions he asked for** `uhexen2-wknf` — Inky closed the MapSearch naming question on Discord 2026-09-01 with an open invitation: "if Claude or you have ideas/suggestions to make the tool better or widely known, don't hesitate to t…

## P3 — someday (5)

- **SoT docks/winter: monsters and props embedded in world brushes at spawn** `uhexen2-1jbs` *(blocked)* — Map-side, for relay to Mathuzzz — not an engine defect, but now measurable.
- **vid_saveresize: needs a resizable window first** `uhexen2-a5nn.28` — Split out of uhexen2-a5nn.26 (the vid_* family port).
- **WASM: quad/polygon draw path is newly reachable and has never been run in a browser** `uhexen2-7z2l` *(blocked)* — Fixing uhexen2-menr.1 (commit e13ab194c) uncovered that the WASM build had GL_QUADS and GL_POLYGON #defined to 0 in eight separate files.
- **Listening test on snd_resample 1, then decide the default flip** `uhexen2-edqp` *(blocked)* — uhexen2-og0w landed a band-limited (Blackman-windowed sinc, 16-tap polyphase) load-time resampler behind cvar snd_resample, defaulting to 0 (legacy nearest-sample).
- **Confirm Barbican changelevel fix with Mathuzzz on Windows** `uhexen2-i0u7` *(blocked)* — The Barbican changelevel crash fix landed in commit d46d000c5 and is on master. Ask Mathuzzz (Windows tester, Tome of Power Abuser) to re-run the reported transition (Blackmarsh → Barbican v…

## P4 — parked (8)

- **macOS support** `uhexen2-aoqd` *(blocked)* — Hexenwail currently has no macOS support of any kind. Scoping done 2026-08-11.
- **Per-brush-entity liquid properties** `uhexen2-3xjw` *(blocked)* — Mappers want control over liquid properties per brush entity: transparency, shadows, lighting, warp speed, color, movement speed. Requested by Mathuzzz for SoT-style mapping flexibility.
- **Fix macOS platform glue — executable path and audio backend** `uhexen2-h6yn` *(blocked)* — Two concrete portability defects. (1) engine/h2shared/midi_fluid.c:85 resolves the running executable's directory with readlink("/proc/self/exe"), which does not exist on macOS; it needs _NS…
- **macOS CI runner and a test machine** `uhexen2-nqy1` *(blocked)* — Add a macOS runner to CI covering both Apple Silicon and Intel. Also flags the practical prerequisite recorded on the epic: no macOS hardware is currently available to anyone working on this…
- **Drop the BadBackpackDump fallback from PR_ClassifyGamecode once pre-marker builds are gone** `uhexen2-ox2a` *(deferred)* — PR_ClassifyGamecode() has a second probe: if the HexenwailGamecode marker is absent it looks for BadBackpackDump, which is ours (uhexen2-hwky) and absent from both retail files, and reports…
- **macOS packaging — .app bundle, code signing, notarization** `uhexen2-q7df` *(blocked)* — Produce a proper .app bundle with an Info.plist, then code-sign and notarize it. Without notarization Gatekeeper blocks the app for every user who did not build it themselves, so this is a h…
- **Add darwin to the flake and an APPLE branch to CMake** `uhexen2-q88b` *(blocked)* — flake.nix must gain aarch64-darwin and x86_64-darwin systems with a working package. engine/CMakeLists.txt must gain an explicit APPLE branch before the UNIX branch so macOS does not inherit…
- **HiDPI/Retina validation on macOS** `uhexen2-u8a8` *(blocked)* — SDL_WINDOW_HIGH_PIXEL_DENSITY is already set at gl_vidsdl.c, but the Retina backing scale interacts with the render-scale and vid_scale features and has never been exercised.
