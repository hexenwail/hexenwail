# SPDX-License-Identifier: GPL-3.0-or-later
"""Shared crate-root declarations for fixtures that compile selected Rust modules."""
from pathlib import Path


def _prelude():
    # Keep the engine's ABI, types and constants, but let each fixture supply
    # its own modules and runtime instead of building the whole engine crate.
    lib = (Path(__file__).resolve().parents[1] / "engine/rust/src/lib.rs").read_text()
    start = lib.index("\n", lib.index("extern crate std;"))
    end = lib.index("\n}", lib.index("pub(crate) mod libc_ffi {")) + 2
    return lib[start:end] + "\n"


RUST_PRELUDE = _prelude()
