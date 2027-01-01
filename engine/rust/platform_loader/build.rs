// SPDX-License-Identifier: GPL-3.0-or-later
use std::{env, path::PathBuf, process::Command};

#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    // Mutants compile a private copy of the Rust source against these same C adapters.
    let root = PathBuf::from(env::var_os("LOADER_ROOT").unwrap_or_else(|| "../../..".into()));
    let out = env::var("OUT_DIR").unwrap();
    let feature = if cfg!(feature = "platform_vulkan") { "platform_vulkan" } else { "platform_loader" };
    println!("cargo:rerun-if-env-changed=LOADER_ROOT");
    println!("cargo:rerun-if-changed=tests/native.sh");
    for path in ["tools/platform_loader", "scripts/gl_loader_test.c", "engine/h2shared", "engine/hexen2", "common"] {
        println!("cargo:rerun-if-changed={}", root.join(path).display());
    }
    assert!(Command::new("bash")
        .args(["tests/native.sh", "cargo", feature, &out])
        .status().unwrap().success());
    println!("cargo:rustc-link-search=native={out}");
    println!("cargo:rustc-link-lib=static=loader");
}
