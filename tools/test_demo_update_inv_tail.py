#!/usr/bin/env python3
"""#579: exercise the live and demo protocol-21 inventory tails end to end.

The packet fixtures now run through the complete serverinfo and update_inv
handlers, including the following signon, using both the frozen C parser and
the production Rust reader. Includes truncated and over-capacity page chains.
"""
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]
subprocess.run(["bash", root / "scripts/check-rust-cl-parse-h2.sh", "inventory"], check=True)
