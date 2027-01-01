// SPDX-License-Identifier: GPL-3.0-or-later
#[path = "../tests/shared_abi.rs"]
mod shared_abi;

// Generate hufffreq.rs from the same C header and parser as the engine.
mod table {
    include!("../build.rs");
    pub fn generate() {
        main()
    }
}

fn main() {
    shared_abi::generate();
    table::generate();
    println!("cargo:rerun-if-changed=../build.rs");
}
