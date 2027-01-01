# Agent Instructions

This file provides instructions and context for AI coding agents working on this project.

## omp and Antigravity

omp owns VM, server, networking and Rust integration. Antigravity owns rendering,
models, menus and HUD. Route shared ABI, Cargo, CMake and CI changes through
omp; split out an integration PR when both agents need the same files.

From your own worktree, run `scripts/agent-work status`, then
`scripts/agent-work claim 123 --agent omp --paths engine/rust/src/foo.rs`
(or `--agent antigravity`). List repo-relative files or directories, and note
exported symbols, dependencies and checks on the GitHub issue. Local locking
covers linked worktrees only; check GitHub for work in other clones.
Run `scripts/agent-work conflicts [paths...]` before expanding scope (defaults
to uncommitted changes). Keep blocked claims reserved (`status:blocked`).
After pushing, `scripts/agent-work handoff 123 --note 'PR #456; checks passed'`
frees paths for review. Use `scripts/agent-work release 123` for abandoned
work, before removing its worktree. Merge after the other
agent reviews and CI passes.

## Work in a worktree

More than one agent session runs against this checkout at a time. A git checkout
has **one index, one HEAD and one `MERGE_HEAD`** — so concurrent sessions do not
merely race on files, they can commit each other's work.

That is not hypothetical. On 2026-08-31 one session was mid-merge of
`sezero/master` (conflicts resolved and staged, not yet committed) when another
session ran `git commit` for an unrelated documentation pass. Result:
`914114182` — a **merge commit** whose second parent is upstream `46c12d854`,
carrying the resolved `snd_timidity.c` and the entire `libs/timidity` sync, under
the message `docs(parity): structural audit against Ironwail v0.8.2`. Right
content, wrong commit — not separable afterwards without rewriting history under a
session still working in it.

Sharp edges in a shared checkout:

- `git merge` **refuses to start** while anything is staged, even a path the merge
  does not touch — `Your local changes to the following files would be overwritten
  by merge`. Any tool that stages on its own schedule, and any other session
  touching the index, makes this fire unpredictably.
- Stashing to clear that is itself a race, if something can re-stage between the
  `git stash` and the `git merge`.
- `git stash`, `git rebase`, `git bisect` and `git checkout` are all
  checkout-wide. Another session's working tree changes underneath with no warning.

So: **do the work in a worktree.**

```bash
git twig new -b worktree-<slug> .worktrees/<slug> origin/master
cd .worktrees/<slug>
# ... edit, build, commit ...
cd ../..
git worktree remove .worktrees/<slug>   # required once landed and clean
```

`.worktrees/<slug>` on a `worktree-<slug>` branch is the convention
already in use here.

Remove your checkout before ending the session once landed. Never force
removal. Lock a checkout you need to keep between sessions with
`git worktree lock --reason "..." .worktrees/<slug>` and unlock when done.
Keep disposable builds and Nix scratch outside the checkout: run them via
`bash scripts/with-scratch.sh bash -c 'cd "$TMPDIR"; ...'` (save the
source path first if needed). Do not put persistent outputs in `$TMPDIR`.

On Linux, run `bash scripts/install-worktree-gc.sh` from the main checkout
to install or refresh the daily user timer. Preview with
`python3 scripts/worktree-gc.py`. It warns at 5 GiB in the user journal,
collects abandoned managed scratch after 24 hours and removes clean,
unlocked, merged topic checkouts after 48 hours of inactivity. It never
deletes branches. Disable with `systemctl --user disable --now hexenwail-gc.timer`.

**`git twig`** ([leostera/git-twig](https://github.com/leostera/git-twig))
takes `git worktree add`'s arguments and makes an ordinary worktree, but
clones the files that match a nearby worktree instead of copying them.
On the dev box (OpenZFS 2.4.4, block cloning on) one worktree here under
`.worktrees/` costs 2 MiB of disk against 36 MiB for `git worktree add`,
with 2257 files verified against the commit first.  It clones only when
the new worktree, a donor and `.git` share one filesystem, which
`.worktrees/` inside the checkout always does; elsewhere, or with no
reflink support, it runs `git worktree add` itself.  `TWIG_TRACE=1`
prints which backend it used.  Without it installed, the stock commands
are the same shape:

```bash
git worktree add .worktrees/<slug> -b worktree-<slug> origin/master
git worktree remove .worktrees/<slug>
```

## Landing the Plane (Session Completion)

**When ending a work session**, you MUST complete ALL steps below. Work is NOT
complete until `git push` succeeds.

**MANDATORY WORKFLOW:**

1. **Run quality gates** (if code changed) — tests, linters, builds
2. **PUSH TO REMOTE** — this is MANDATORY:
   ```bash
   git pull --rebase
   git push
   git status  # MUST show "up to date with origin"
   ```
3. **Clean up** — clear stashes, prune remote branches
4. **Verify** — all changes committed AND pushed
5. **Hand off** — provide context for next session

**CRITICAL RULES:**
- Work is NOT complete until `git push` succeeds
- NEVER stop before pushing — that leaves work stranded locally
- NEVER say "ready to push when you are" — YOU must push
- If push fails, resolve and retry until it succeeds

## Issue tracking

This project uses **GitHub Issues** for tracking bugs, features, and work items.
See [issues](https://github.com/hexenwail/hexenwail/issues) to report or browse.

You will still see `(uhexen2-xxxx)` ids on older commits and in the docs under
`history/`. Those are historical references from the retired **bd (beads)** tracker
— read them as breadcrumbs into the reasoning behind a change, not as live issues.
Do not reintroduce `.beads/` to the tree.

## Citing commits

**Write the commit SUBJECT, not just the hash.** The house workflow squashes, and
a squash replaces the commit and its hash with a new one — so a hash recorded
against work that has not landed yet is not occasionally stale, it is guaranteed
stale.  Subjects survive a rebase, hashes do not. So write:

> fixed in `feat(server): sv_netsort decides who survives a full datagram`
> (4724daf2c at time of writing)

and the reader can always find it with `git log --grep`, whatever the hash became.

Note the squash keeps the subject of whichever commit came *first*, which is
routinely unrelated work — the MD5 `.md5anim` parser lives inside a commit titled
after BC7 texture compression.  When a subject looks wrong for the change it
claims, search the diff, not the log.

## Reading Ironwail

The parity work reads upstream constantly.  **Read it by ref, never by path.**

    git -C ../ironwail show origin/master:Quake/gl_screen.c
    git -C ../ironwail grep <sym> origin/master -- Quake

The checkout at `../ironwail` has two remotes.  `origin` is pristine Ironwail;
its checked-out HEAD is `bobberb/ironwail`, a **Hexen II fork** ~190 commits
and 18k lines ahead of upstream, with a dirty working tree on top.  So a read
of the *worktree* can hand you the fork's Hexen II adaptation and look like
upstream — and it will look *more* plausible than the real thing precisely
because it already speaks Hexen II.

Caught live: reading `SV_PrintMapChecklist` out of the worktree returns a
`hexen2_mode ? "soundtype" : "sounds"` music-track check.  That is the fork's
guess, and it is also wrong for this engine — Hexen II's music comes from the
worldspawn `CD` / `MIDI` keys, which `ED_ParseEdict` intercepts by name, and
`soundtype` is the field that picks a door's sound set.  Porting from that read
would have shipped someone else's mistake under Ironwail's name.

The fork is still worth reading as **prior art** — someone else's answer to the
same adaptation question.  Cite it as "bobberb/ironwail fork", never as
"Ironwail", and treat what you take as a design borrowed rather than parity
achieved.  uhexen2-a5nn.39

## Prior art: quake-srp, Quake in Rust

`engine/rust` ports one subsystem at a time behind an FFI shim, each port with a
differential harness against the C original.  A whole Quake-family engine has
already been taken the other way — rewritten in Rust outright — and is worth
reading as both existence proof and method:

**quake-srp** — <https://github.com/terrapapagalli1516/quake-srp> — id's
WinQuake ported to Rust whole, ~112k lines, GPL-2.0-or-later, written by Claude
Code agent fleets (a chair agent merged a branch only once the full check
passed).  Read it by ref from the sibling clone — and note `main`, not `master`:

    git -C ../quake-srp show main:quake-rs/src/render/world.rs
    git -C ../quake-srp grep <sym> main -- quake-rs

**What it proves:** fidelity in a rewrite is a comparison anyone can re-run, not
a careful reading of the C.  It builds id's C headless (`oracle/`) and diffs the
port against it — every pixel of the 3-D view, the mixer sample for sample, demo
playback frame by frame.  That is this repo's own argument
(`scripts/check-rust.sh`), applied to a whole engine.  Its rules are worth
holding too: `std` only, `#![forbid(unsafe_code)]` everywhere, and every
departure from id's game a setting that the Classic profile turns off.

**What does not read across:** it is **Quake, not Hexen II** — single-player
only, **no multiplayer**, **software renderer only**.  HexenWorld, the Hexen II
protocols and two of our three render pathways have no counterpart there, so
what you take from it is prior art, not parity.

**Licensing:** GPL-2.0-or-later is compatible with our GPL-3.0-or-later
`engine/rust`, but borrowed code carries its notices like any other port —
`scripts/check-rust-notices.sh` is the gate that fails otherwise.  The fidelity
numbers above are quake-srp's own claim; we have not re-run them.

**Copying from it (#455):** the Phase 7 world, `sv_move`, `sv_phys` and
server-frame slices may start from quake-srp's code instead of a blank
translation.  The copy is a starting point, not evidence: the port still
translates a Hexen II C original, and still lands only with the #61
differential harness against *that* C.  quake-srp's oracle compares against
WinQuake, so its numbers say nothing about Hexen II.  Copying means adapting:
`no_std` with no allocator, C-owned state behind the FFI edge, Hexen II's
movetypes 11–14 and 8 clip hulls, separate Hexen II and HexenWorld fixtures.
#455 has the file map.  To register a borrowing:

1. Add a line to `borrowed_map` in `scripts/check-rust-notices.sh`:
   `<rust file> <quake-rs/... path> <full 40-hex quake-srp commit>`, one per
   quake-srp source file.  The Rust file must also be in `derived_map`.
2. Put the matching line in the Rust file's leading `//` header:
   `// Adapted from quake-srp: https://github.com/terrapapagalli1516/quake-srp/blob/<commit>/<path>`
3. Tag it `GPL-2.0-or-later` or `GPL-3.0-or-later`, never ISC.
4. Run the gate with `QUAKE_SRP_DIR=<your clone>`.  That checks the commit is
   quake-srp's (descends from its root) and on an upstream branch (a local
   commit has no URL), the path is a file there, and the licence at that commit
   is GPL-2.0-or-later.  CI has no clone and checks only the form, so this run
   is the author's job, and the PR says it was done.

A Rust file anywhere in `engine/rust` that names quake-srp (any spelling, the
owner's handle, or a `quake-rs/` path) and is not in `borrowed_map` fails the
gate, and so does an `Adapted from` header line no entry asked for.

## Build & Test

Always build through nix, never raw `cmake`/`make` — the flake pins the
toolchain the CI targets are built with.

```bash
nix build .#default          # desktop GL client (hexenwail)
nix build .#h2ded            # dedicated server
nix build .#hwsv             # HexenWorld dedicated server
nix build .#gles             # desktop client on the GLES 3.0 tier (the WebGL2 render path)
nix build .#wasm             # WebAssembly/WebGL2 client
nix develop                  # dev shell, incl. the shader toolchain
```

For quick local checks, use the tools pinned in `nix develop` (also in
`nix develop .#fast-tools`). Run these examples from the repository root:

- Prefer Carnage for incremental Rust checks, e.g.
  `nix develop -c carnage check -w engine/rust/cl_predict_hw`. Point `-w` at
  the affected crate. The optional nightly driver is not required.
- Prefer FTLC for standalone C tests, e.g.
  `nix develop -c ftlc run -Iengine/hexen2 engine/tests/hw_particle_map_test.c`.
  FTLC uses its own runtime and cannot link prebuilt libraries. Do not set it
  as `CC` for engine builds or Rust-linked harnesses.

If either tool is incompatible, fall back to Cargo or GCC under Nix. For
final verification, run the affected project checks with the pinned Cargo
and GCC toolchain, including the relevant C/Rust differential harnesses.
Fast checks do not replace those gates.

`CONTRIBUTING.md` has the full target list and what CI checks.

## Architecture Overview

`engine/h2shared/` is compiled by **both** Hexen II and HexenWorld. A change
there has to be right for both, or fenced `#ifndef H2W` — see issue #42 for
what has already drifted and how it was resolved.

Rendering is **GL 4.3 core**: no immediate mode, no fixed-function matrix
stack. There are **three renderer pathways**, and shared client code must clear
all three:

| Pathway | Guard | Notes |
|---|---|---|
| desktop GL 4.3 | `GLQUAKE` + `GL_DLSYM` | the reference path |
| GLES3 / WebGL2 | `USE_GLES` | also what a desktop `-DUSE_GLES=ON` build takes |
| 8bpp software | `WEBSOFT` | restored classic rasterizer; failure mode is a **link error** |

Server and physics tick rate is the `sv_physfps` cvar, default **72 Hz**.
`sys_ticrate` is dedicated-server only — anything describing a 20 Hz client
tick is stale.

## Conventions & Patterns

- Default to **Ironwail's** approach for rendering features, and read it by ref
  (see "Reading Ironwail" above), never from the local worktree.
- Rust work may read **quake-srp** as prior art, and copy from it under #455
  (see "Prior art" above); it is
  Quake, not Hexen II — never cite it as parity.
- Cite commits by **subject**, not hash (see "Citing commits" above).
- Concurrent sessions share this checkout — read this file before any
  `merge`, `rebase`, `stash`, `bisect` or `checkout`.
- Lower-priority work carried over from the retired tracker lives in
  [`docs/BACKLOG.md`](docs/BACKLOG.md); anything actively being worked on is a
  GitHub issue.
