// SPDX-License-Identifier: GPL-2.0-or-later
// The no_std engine archive owns its panic handler. Run each renderer as a
// separate process, keeping Host_Error/longjmp wholly in the native adapter.
use std::{env, process::Command};

fn main() {
    println!("cargo:rerun-if-env-changed=CC");
    for path in [
        "tests/build.sh",
        "tests/cases.c",
        "../Cargo.toml",
        "../build.rs",
        "../src",
        "../../hexenworld/shared/hufffreq.h",
        "../../hexen2",
        "../../h2shared",
        "../../../common",
    ] {
        println!("cargo:rerun-if-changed={path}");
    }
    assert!(Command::new("bash")
        .args(["tests/build.sh", "production"])
        .arg(env::var_os("OUT_DIR").unwrap())
        .status()
        .unwrap()
        .success());
}
