// SPDX-License-Identifier: GPL-2.0-or-later
use std::{env, process::Command};
#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    // Both arms need the engine's typed host_parms declaration.
    println!("cargo:rustc-cfg=feature=\"zone\"");
    let out = env::var("OUT_DIR").unwrap();
    println!("cargo:rerun-if-changed=tests/native.c");
    let native = format!("{out}/native.o");
    assert!(Command::new("cc").args(["-c", "tests/native.c", "-o", &native])
        .status().unwrap().success());
    println!("cargo:rustc-link-arg-tests={native}");
}
