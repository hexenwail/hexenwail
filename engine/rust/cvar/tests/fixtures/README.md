# cvar fixtures

`cvar.txt` freezes `engine/h2shared/cvar.c` (Copyright (C) 1996-1997 Id
Software, Inc.; Copyright (C) 2008-2010 O.Sezer <sezero@users.sourceforge.net>;
GPL-2.0-or-later). The directed scenarios come from Hexenwail's former cvar
harness. From the repository root, `engine/rust/cvar/tests/gen_fixtures.sh`
regenerates the trace and `--check` compares it with the unmodified C, built
with the client's include order and `-DGLQUAKE`. The original has no target
branches. Replay with `cargo test --release --offline --manifest-path
engine/rust/cvar/Cargo.toml`; this builds no C code.

`layout` gives native size, alignment and all eight offsets in declaration
order. Each `case` starts in a fresh process with a timeout: the private list,
config flag and alias table have no reset API. `> op|arg|...` records a call
and the following lines are its results and side effects, in order. Strings
escape whitespace, non-ASCII bytes, `%` and `|` as `%hh`. `node` declarations
use zero-based indices; `cb` selects none, record, set self or set other
(0–3). `legacy` removes a captured default to exercise reset's early return.
`cmd` invokes a registered function pointer; `dispatch` calls `Cvar_Command`.

A `state` checkpoint includes dirty, command and callback counts, enumeration
order and each node's index, name, flags, float bits, integer, callback presence,
next index, current string and default. `-` is NULL; `id:text` identifies a
zone allocation (`-1` for non-zone storage). Frees are quarantined. The replay
checks allocation guards, freed bytes, input immutability and exact config
file bytes. An independent grid exercises growth, equal-length replacement
and no-change sets at every length 0–514, including unaligned caller storage.
Out-of-range float-to-int conversions and overlapping copies are not inputs.

`engine/rust/cvar/tests/mutants.sh` uses an isolated copy. The release replay
killed all 37 mutations below. The original live harness reported failures for
all 37 after an unmutated pass (11 cases, 21,791 trace bytes). Its exit status
alone caught 36: dropping the unregistered-target check killed a child and
printed `FAIL: Rust produced no trace`, but the parent returned success. The
live kill command therefore also rejected `FAIL:` lines. The replay requires
both successful exit and a passing test in every child.

- Wrong name offset, ignored enumeration filter, missing lock, partial unlock,
  wrong missing numeric value, dirty flag not cleared, ROM bypass.
- No redundant-set return, missing changed bit, dirty on nonarchive, realloc
  on equal length, grow only, omitted free, oversize allocation, integer
  rounding, missing callback, no float trim, signed integer formatting.
- Silent unknown set, ROM not restored, duplicate accepted, command clash
  accepted, dropped list tail, numeric match by spelling, inverted text match.
- Reversed cycle, subtracted increment, reversed toggle, missing resetcfg,
  missing callback flag, lost callback chain, lost alias mirror, unchecked
  alias target, alias limit 63, archived alias, unhandled set, write unarchived.
