// SPDX-License-Identifier: GPL-2.0-or-later
// Each server layout needs its own symbols, static globals and process.
use std::{env, process::Command};

fn main() {
    println!("cargo:rerun-if-env-changed=CC");
    for path in [
        "tests/native.sh", "tests/gen_fixtures.c", "../src", "../../h2shared",
        "../Cargo.toml", "../build.rs",
        "../../hexen2", "../../hexenworld", "../../../common", "../sv_main/tests/sv_main_inv_h2.c",
    ] {
        println!("cargo:rerun-if-changed={path}");
    }
    assert!(Command::new("bash")
        .args(["tests/native.sh", "replay"])
        .arg(env::var_os("OUT_DIR").unwrap())
        .status().unwrap().success());
}
