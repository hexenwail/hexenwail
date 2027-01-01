// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// The renderer layouts and callbacks define conflicting C globals. Run them
// in separate executables against the actual no_std engine archive, including
// its panic handler. Keep compilation in --no-run, outside mutant timeouts.
use std::{env, path::PathBuf, process::Command};

#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    for path in [
        "build.rs", "tests", "../Cargo.toml", "../build.rs", "../src", "../../h2shared",
        "../../hexen2", "../../../common",
    ] {
        println!("cargo:rerun-if-changed={path}");
    }
    println!("cargo:rerun-if-env-changed=CC");
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let target = out.join("engine");
    let build = Command::new(env::var_os("CARGO").unwrap())
        .args(["build", "--quiet", "--release", "--offline", "--manifest-path", "../Cargo.toml",
               "--features", "cl_content,strlcpy", "--target-dir"])
        .arg(&target)
        .status().unwrap();
    assert!(build.success(), "building the client content archive");
    let adapters = Command::new("bash")
        .arg("tests/compile.sh")
        .arg(&out)
        .arg(target.join("release/libengine_rs.a"))
        .status().unwrap();
    assert!(adapters.success(), "compiling renderer callbacks");
}
