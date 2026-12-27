// SPDX-License-Identifier: GPL-3.0-or-later
// The engine archive has a panic handler. Keep it in its own native process.
use std::{env, process::Command};

fn main() {
    for name in ["CC", "VARIANT", "RUST_LIB", "VM_CALLBACKS"] {
        println!("cargo:rerun-if-env-changed={name}");
    }
    for path in ["tests/native.sh", "tests/cases.c", "../../hexen2", "../../h2shared", "../../../common", "../vm_disposition.h", "../pr_boundary/tests/disposition.c", "../../../scripts/build-vm-disposition.sh"] {
        println!("cargo:rerun-if-changed={path}");
    }
    if let Ok(lib) = env::var("RUST_LIB") {
        println!("cargo:rerun-if-changed={lib}");
    } else {
        for path in ["../src", "../Cargo.toml", "../build.rs"] {
            println!("cargo:rerun-if-changed={path}");
        }
    }
    let variant = env::var("VARIANT").unwrap_or_else(|_| "client".into());
    println!("cargo:rustc-env=VARIANT={variant}");
    assert!(Command::new("bash")
        .args(["tests/native.sh", "replay", &variant])
        .arg(env::var_os("OUT_DIR").unwrap())
        .status().unwrap().success());
}
