# Backlog

Carried over from the beads tracker when it was retired: the lower-priority
items that were **not** migrated to GitHub Issues, one line each.  Anything
actively being worked on lives in GitHub Issues instead.

The original ids are kept because commit messages, code comments and the docs
under `history/` reference them.  They are breadcrumbs into the reasoning behind
a change, not live tickets -- there is no tracker to look them up in.

If one of these becomes real work, open a GitHub issue for it and delete the line
here.  An id that is no longer listed here became a GitHub issue: its body ends
"Tracked in beads as <id>", so search for that,
`gh issue list --repo hexenwail/hexenwail --state all --search '"Tracked in beads as <id>" in:body'`.
On 2026-12-11, 91 lines here were already issues (34 open, 57 closed) and were
removed by matching that line exactly.

## P2 — worth doing (11)

- **Mod mist clumping returns at r_alias_blend_depthwrite 1 — needs a fix that is not a global depth-write ban** `uhexen2-t9uv` — uhexen2-gwtq was closed by 096ee3e5d, which banned depth writes for every blended alias branch. uhexen2-g842 reverted that to opt-in (r_alias_blend_depthwrite, default 1 = vanilla) because i…
- **Hexen II community hub — static site** `uhexen2-96ii` — The Hexen II community has no durable home. The two hubs it has relied on are gone or going:
- **Autosave trio (sv_autosave, sv_autosave_interval, sv_autoload) — the port is the Hexen II adaptation, not the cvars** `uhexen2-a5nn.31` *(in_progress)* — Item 4 of the uhexen2-a5nn.23 inventory queue, scoped 2026-09-02 against both trees rather than ported, because the interesting half is what does NOT transfer.
- **Make stub-vs-real a declaration in r_soft_web.c, not a convention** `uhexen2-ibnq.4` — r_soft_web.c splits its cvars into two blocks by comment: 'light policy: honoured by cl_main.c / cl_effect.c' and 'GPU-only knobs: present for linkage, hidden in the menu'.
- **Build desktop -DUSE_GLES=ON in CI -- the claim that it matches the web path is unverified** `uhexen2-ibnq.5` — engine/CMakeLists.txt:195 drops GL_DLSYM when USE_GLES is set, with the comment: 'Dropping it here is what makes a desktop -DUSE_GLES=ON build take the same code path Emscripten already take…
- **Check in the GL-vs-GLES headless render comparison as a gate** `uhexen2-ibnq.6` — The burst-and-cross-match harness from the 'cross-build-headless-render-comparison-2026-08-15' memory exists only as a memory and a set of ad-hoc invocations.
- **Audit the Display submenu for software parity -- it has no WEBSOFT arm** `uhexen2-ibnq.7` — M_Display_IsSkip is the third submenu with per-row skip logic, and it is the only one with no '#if defined(WEBSOFT)' arm -- so tools/menu_soft_parity.py deliberately skips it (checks 3 and 4…
- **Port vkQuake's compute water warp (cs_tex_warp.comp)** `uhexen2-ivqh` — Source: vkQuake Shaders/cs_tex_warp.comp, 40 lines.
- **Browser runtime smoke test of the PWA: import paks, launch engine, verify saves** `uhexen2-l55x` — All web-build verification so far has been static (builds, node tests, generated-JS inspection) — no real browser runtime testing with actual Hexen II pak data has occurred.
- **Runtime-verify the MIDI callback deferral on Windows (uhexen2-99v0 follow-up)** `uhexen2-rr4z` *(blocked)* — Follow-up to uhexen2-99v0 / uhexen2-q646, fixed in commit c9ecbc982. engine/h2shared/midi_win.c is Windows-only (PLATFORM_SOURCES, WIN32 branch of engine/CMakeLists.txt), so nothing in that…
- **Reply to Inky with the MapSearch suggestions he asked for** `uhexen2-wknf` — Inky closed the MapSearch naming question on Discord 2026-09-01 with an open invitation: "if Claude or you have ideas/suggestions to make the tool better or widely known, don't hesitate to t…

## P3 — someday (8)

- **SoT docks/winter: monsters and props embedded in world brushes at spawn** `uhexen2-1jbs` *(blocked)* — Map-side, for relay to Mathuzzz — not an engine defect, but now measurable.
- **vid_saveresize: needs a resizable window first** `uhexen2-a5nn.28` — Split out of uhexen2-a5nn.26 (the vid_* family port).
- **Reach the maps browser from the menu, not just the menu_maps command** `uhexen2-4hpt` — uhexen2-a5nn.13 landed menu_maps as a command only ('feat(menu): maps browser (menu_maps), Ironwail's ExtraMaps', bd07a27c4 at time of writing).
- **WASM: quad/polygon draw path is newly reachable and has never been run in a browser** `uhexen2-7z2l` *(blocked)* — Fixing uhexen2-menr.1 (commit e13ab194c) uncovered that the WASM build had GL_QUADS and GL_POLYGON #defined to 0 in eight separate files.
- **Triage of a5nn.23 items 6-8 (input, sound, diagnostics): one substantive item, ten small independent ones** `uhexen2-a5nn.34` — Items 6, 7 and 8 of the uhexen2-a5nn.23 queue (input, sound, diagnostics), surveyed 2026-09-02 in one pass after items 2-5 were dealt with.
- **Listening test on snd_resample 1, then decide the default flip** `uhexen2-edqp` *(blocked)* — uhexen2-og0w landed a band-limited (Blackman-windowed sinc, 16-tap polyphase) load-time resampler behind cvar snd_resample, defaulting to 0 (legacy nearest-sample).
- **Confirm Barbican changelevel fix with Mathuzzz on Windows** `uhexen2-i0u7` *(blocked)* — The Barbican changelevel crash fix landed in commit d46d000c5 and is on master. Ask Mathuzzz (Windows tester, Tome of Power Abuser) to re-run the reported transition (Blackmarsh → Barbican v…
- **Release notes: 0.8.0-beta.r14 shipped without a notes file** `uhexen2-s5qj` — docs/release-notes/ has a file for every tagged release from 0.8.0-beta.r1 through r13, and now r15 — but not r14.

## P4 — parked (24)

- **Decide HexenWorld target topology and the fate of the 234 H2W guards in h2shared** `uhexen2-6g8q.1` — Nothing else in uhexen2-6g8q can be sized until this is settled, so it is the epic's first move.
- **Port HexenWorld to unified Hexenwail modern engine** `uhexen2-6g8q` — HexenWorld is Raven's QuakeWorld-derived multiplayer fork of Hexen II: client-side prediction, a delta-compressed protocol, a master server, and its own gamecode (hwprogs.dat).
- **macOS support** `uhexen2-aoqd` *(blocked)* — Hexenwail currently has no macOS support of any kind. Scoping done 2026-08-11.
- **Per-brush-entity liquid properties** `uhexen2-3xjw` *(blocked)* — Mappers want control over liquid properties per brush entity: transparency, shadows, lighting, warp speed, color, movement speed. Requested by Mathuzzz for SoT-style mapping flexibility.
- **Ship ANGLE so the GLES path runs on macOS over Metal** `uhexen2-6wj4` *(superseded 2026-11-30: macOS renders through SDL_GPU's Metal driver only, `RG_ONLY` in engine/CMakeLists.txt's APPLE arm, #340)* — Depends on CHILD 1. Integrate ANGLE (GLES 3.0 -> Metal) for the darwin build: source or vendor the ANGLE dylibs, wire SDL3 to load them, and bundle them in the app.
- **Settle HW protocol 24/25/26 against the shared msg_io layer** `uhexen2-6g8q.10` — Settle how the HexenWorld protocol coexists with the Hexen II protocol in the shared message layer.
- **Fold HexenWorld into the unified menu: server browser, connect dialog, player setup** `uhexen2-6g8q.11` — Give HexenWorld its menu screens inside the modern menu system, rather than restoring HW's parallel one.
- **HW status bar, player skins, and server-driven client downloads** `uhexen2-6g8q.12` — The HexenWorld client's 2D and asset-acquisition layer: status bar, player skins, and downloading content from the server.
- **Build, package and CI-gate the HexenWorld targets** `uhexen2-6g8q.13` — Make the HexenWorld targets buildable, packaged and CI-gated the same way every other Hexenwail artefact is.
- **Headless HexenWorld smoke test: hwsv plus clients, protocol-level, no display** `uhexen2-6g8q.14` — Give HexenWorld the same headless test coverage the single-player engine has, so multiplayer regressions are caught by the build rather than by players.
- **Resurrect the HexenWorld tree from a14b5eecd^ and gate it behind BUILD_HEXENWORLD** `uhexen2-6g8q.2` — Restore the HexenWorld sources deleted by a14b5eecd and put them behind a CMake option, so the rest of uhexen2-6g8q has something to work on.
- **HW network transport: netchan, huffman, userinfo and the net_udp.c name collision** `uhexen2-6g8q.3` — HexenWorld runs a QuakeWorld-derived transport that has no counterpart in the modern engine: connectionless out-of-band messages, sequenced reliable and unreliable channels, Huffman payload…
- **Port hwsv to build and run against modern h2shared** `uhexen2-6g8q.4` — Get the HexenWorld dedicated server building and running against modern h2shared. This lands before the client on purpose: it is the half with a proven precedent, it has no renderer to untan…
- **Port upstream v0.12 HexenWorld progs CRC detection** `uhexen2-6g8q.5` — Port upstream's HexenWorld v0.12 progs support so a Hexenwail `hwsv` can run the older HexenWorld game bytecode, not only v0.14.
- **Reconcile HW client-side prediction (pmove) with the 72 Hz sv_physfps tick** `uhexen2-6g8q.6` — The highest-risk issue in uhexen2-6g8q. HexenWorld's client-side prediction assumes the QuakeWorld frame model; Hexenwail's server no longer runs that model.
- **Route the HW client through h2shared's GL 4.3 pipeline; delete HW's private renderer** `uhexen2-6g8q.7` — The core architectural work of uhexen2-6g8q, and the issue that decides whether the port is worth doing at all.
- **Port the HW client core: connection, parse, entity deltas, input, spectator** `uhexen2-6g8q.8` — Restore the HexenWorld client's connection, parsing, entity and input path against modern h2shared. This is the client's non-rendering half; the renderer routing, effects, menu and HUD are s…
- **Reconcile the HexenWorld effects and particle tables with the modern H2 effects path** `uhexen2-6g8q.9` — The largest single body of code in uhexen2-6g8q, and the one most likely to be underestimated because it looks like duplication until you diff it.
- **Fix macOS platform glue — executable path and audio backend** `uhexen2-h6yn` *(blocked)* — Two concrete portability defects. (1) engine/h2shared/midi_fluid.c:85 resolves the running executable's directory with readlink("/proc/self/exe"), which does not exist on macOS; it needs _NS…
- **macOS CI runner and a test machine** `uhexen2-nqy1` *(blocked)* — Add a macOS runner to CI covering both Apple Silicon and Intel. Also flags the practical prerequisite recorded on the epic: no macOS hardware is currently available to anyone working on this…
- **Drop the BadBackpackDump fallback from PR_ClassifyGamecode once pre-marker builds are gone** `uhexen2-ox2a` *(deferred)* — PR_ClassifyGamecode() has a second probe: if the HexenwailGamecode marker is absent it looks for BadBackpackDump, which is ours (uhexen2-hwky) and absent from both retail files, and reports…
- **macOS packaging — .app bundle, code signing, notarization** `uhexen2-q7df` *(blocked)* — Produce a proper .app bundle with an Info.plist, then code-sign and notarize it. Without notarization Gatekeeper blocks the app for every user who did not build it themselves, so this is a h…
- **Add darwin to the flake and an APPLE branch to CMake** `uhexen2-q88b` *(blocked)* — flake.nix must gain aarch64-darwin and x86_64-darwin systems with a working package. engine/CMakeLists.txt must gain an explicit APPLE branch before the UNIX branch so macOS does not inherit…
- **HiDPI/Retina validation on macOS** `uhexen2-u8a8` *(blocked)* — SDL_WINDOW_HIGH_PIXEL_DENSITY is already set at gl_vidsdl.c, but the Retina backing scale interacts with the render-scale and vid_scale features and has never been exercised.
