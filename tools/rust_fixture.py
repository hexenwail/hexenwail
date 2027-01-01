# SPDX-License-Identifier: GPL-3.0-or-later
"""Shared crate-root declarations for fixtures that compile selected Rust modules."""
from pathlib import Path


def _prelude():
    # Keep the engine's ABI, types and constants, but let each fixture supply
    # its own modules and runtime instead of building the whole engine crate.
    lib = (Path(__file__).resolve().parents[1] / "engine/rust/src/lib.rs").read_text()
    _, abi = lib.split("// BEGIN shared replay ABI\n", 1)
    abi, _ = abi.split("// END shared replay ABI", 1)
    return abi


RUST_PRELUDE = _prelude()
