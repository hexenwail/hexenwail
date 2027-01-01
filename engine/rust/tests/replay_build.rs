// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone Cargo replays without a native adapter need only the engine ABI.
mod shared_abi;

fn main() {
    shared_abi::generate();
}
