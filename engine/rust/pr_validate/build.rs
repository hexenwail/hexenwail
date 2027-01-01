// SPDX-License-Identifier: GPL-2.0-or-later
// Link the engine's variadic formatter, not the C validators.
use std::{env, path::PathBuf, process::Command};

#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    let object = PathBuf::from(env::var_os("OUT_DIR").unwrap()).join("qsnprint.o");
    let source = "../../../common/qsnprint.c";
    println!("cargo:rerun-if-changed={source}");
    assert!(Command::new(env::var_os("CC").unwrap_or_else(|| "cc".into()))
        .args(["-std=gnu11", "-c", source, "-o"]).arg(&object)
        .status().unwrap().success());
    println!("cargo:rustc-link-arg-tests={}", object.display());
}
