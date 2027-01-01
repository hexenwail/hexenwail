// SPDX-License-Identifier: GPL-2.0-or-later
// Both pr_cmds replays run fresh native processes, so VM exits and callback
// cancellation never cross a Rust test frame. Never build the oracle here.
use std::{env, fs, process::Command};

#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    println!("cargo:rerun-if-env-changed=CC");
    for path in [
        "tests/build.sh",
        "tests/cases.c",
        "../src",
        "../../hexen2",
        "../../hexenworld/server",
        "../../hexenworld/shared",
        "../../h2shared",
        "../../../common",
    ] {
        println!("cargo:rerun-if-changed={path}");
    }
    for entry in fs::read_dir("..").unwrap() {
        let path = entry.unwrap().path();
        if path.extension().is_some_and(|ext| ext == "h") {
            println!("cargo:rerun-if-changed={}", path.display());
        }
    }
    if env!("CARGO_PKG_NAME") == "pr-builtins-replay" {
        for path in ["../Cargo.toml", "../build.rs", "../mathlib/src"] {
            println!("cargo:rerun-if-changed={path}");
        }
    } else {
        shared_abi::generate();
        println!("cargo:rerun-if-changed=tests/native.rs");
    }
    assert!(Command::new("bash")
        .args(["tests/build.sh", "production"])
        .arg(env::var_os("OUT_DIR").unwrap())
        .status()
        .unwrap()
        .success());
}
