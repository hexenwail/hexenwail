// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// The port exports main and owns exit/atexit. Link it into child processes,
// not libtest. A compiler/linker failure must fail cargo test --no-run.
use std::{env, process::Command};

fn main() {
    println!("cargo:rerun-if-env-changed=SYS_UNIX_ENGINE");
    println!("cargo:rerun-if-env-changed=CC");
    let engine = env::var("SYS_UNIX_ENGINE").unwrap_or_else(|_| "..".into());
    for path in ["src", "build.rs", "Cargo.toml"] {
        println!("cargo:rerun-if-changed={engine}/{path}");
    }
    for path in [
        "tests/build.sh",
        "tests/process.c",
        "../sys_unix_target.c",
        "../sys_target.h",
        "../sys_unix_dir.c",
        "../../../common",
        "../../h2shared",
        "../../hexen2",
        "../../hexenworld/shared",
        "../../hexenworld/server",
    ] {
        println!("cargo:rerun-if-changed={path}");
    }
    let suite = if cfg!(feature = "wasm") { "wasm" } else { "native" };
    let status = Command::new("bash")
        .args(["tests/build.sh", "replay"])
        .arg(env::var_os("OUT_DIR").unwrap())
        .arg(suite)
        .status()
        .expect("build Unix processes");
    assert!(status.success(), "failed to build {suite} processes");
}
