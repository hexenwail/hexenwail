# Unix foreground processes

Run `../gen_fixtures.sh --check` in the Nix rust-harness shell, or
`../gen_fixtures.sh --wasm --check` in the wasm shell. Omit `--check` to
regenerate that file. Only `original_client.c`, `original_h2ded.c` and
`original_hwsv.c` supply system services for recording, with the archived
`userdir.h`. Each executable runs its own main and exits in the foreground.

`native.txt` has 24 SDL client, 16 native web, 24 h2ded and 27 hwsv processes.
`wasm.txt` has the three real Emscripten/Node runs (loop, quit, fatal),
including both JavaScript notifications. `@@target|scenario|status|args...`
starts a record. Empty arguments are significant; `<long>` is 4,100 zeros.
The remainder is ordered stdout and stderr, including shutdown and exit
callbacks. Server times are UTC; frame intervals are the exact float bits.
The console exercises a real pipe, fragmented writes, CR/LF, overflow and EOF.
File checks include copied bytes and timestamps, reentrant searches and cleanup.

The host fixes the release and platform banner inputs, sorts directory names
and accepts the decomposed HFS+ spelling of `héx.sav`. `<89>` is one raw
terminal byte. Replay expands `<cwd>` to the physical sandbox, `<limit>` to
PATH_MAX minus 50, and `<userdir>` under its `profile` home to `xdg/hexen2`,
`.hexen2` (legacy) or `.local/share/hexen2` (relative XDG). On macOS the
expected directory is always `Library/Application Support/Hexen2`. Explicit
paths and the web shared root are not replaced by the userdir token.

`cargo test --release --offline` in `sys_unix` links the production Unix shim
and the appropriate engine archives into children, since the port exports
main. Add `--features wasm` for Emscripten. The native Rust property test
also edits stdin lines at all lengths 0–255, checks hwsv's extra separator,
and forces a short read after a successful stat.

`../mutants.sh` uses private sources and a clean baseline. Before retirement,
the live native differential run via `--` killed **27/28** on Linux. Only
`copy-short` survived: the old `short` source failed stat before reaching the
read. The release replay killed **28/28**. Compilation and link failures are
not kills. The macOS `legacy` mutation changes the Application Support path
instead of the inactive XDG branch.

Mutations: mkdir-file, size-nonfile, copy-short, copy-mtime, find-filter,
list-hidden, fatal-state, fatal-log, quit-shutdown, web-fatal, web-quit,
stdout, line-limit, backspace, eof, hw-newline, hw-tty, hw-log, clock, year,
sleep, home, legacy, explicit-parents, long-path, dedicated, help-gl, devlog.
