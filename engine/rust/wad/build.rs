// SPDX-License-Identifier: GPL-2.0-or-later
#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    // Only the replay intercepts frees of the static mapping supplied by its FS stub.
    println!("cargo:rustc-link-arg-tests=-Wl,--wrap=free");
}
