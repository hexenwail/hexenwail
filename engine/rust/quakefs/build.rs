// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use std::{env, process::Command};

#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    let arm = if cfg!(feature = "h2w") {
        "h2w"
    } else if cfg!(feature = "serveronly") {
        "serveronly"
    } else {
        "client"
    };
    println!("cargo:rustc-env=QF_ARM={arm}");
    println!("cargo:rerun-if-changed=tests/native.sh");
    assert!(Command::new("bash")
        .args(["tests/native.sh", arm])
        .arg(env::var_os("OUT_DIR").unwrap())
        .status()
        .unwrap()
        .success());
}
