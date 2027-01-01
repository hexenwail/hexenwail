// SPDX-License-Identifier: GPL-2.0-or-later
#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    // This host always compiles msg_io, including with a C sizebuf.
    println!("cargo:rustc-cfg=feature=\"msg_io\"");
}
