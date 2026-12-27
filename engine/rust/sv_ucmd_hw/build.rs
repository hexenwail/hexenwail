// SPDX-License-Identifier: GPL-3.0-or-later
// Keep engine-rs and its no_std panic handler in a separate process.
use std::{env, process::Command};

fn main() {
    for key in ["CC", "RUST_LIB", "VARIANT", "VM_CALLBACKS"] {
        println!("cargo:rerun-if-env-changed={key}");
    }
    for path in [
        "tests/native.sh",
        "tests/cases.c",
        "../sv_ucmd_hw_target.c",
        "../../hexenworld/server",
        "../../hexenworld/shared",
        "../../h2shared",
        "../../../common",
        "../sv_main_hw/tests/vm_fault.h",
        "../vm_disposition.h",
        "../pr_boundary/tests/disposition.c",
        "../../../scripts/build-vm-disposition.sh",
    ] {
        println!("cargo:rerun-if-changed={path}");
    }
    if let Ok(lib) = env::var("RUST_LIB") {
        println!("cargo:rerun-if-changed={lib}");
    } else {
        for path in ["../src", "../Cargo.toml", "../build.rs"] {
            println!("cargo:rerun-if-changed={path}");
        }
    }
    assert!(Command::new("bash")
        .arg("tests/native.sh")
        .arg(env::var_os("OUT_DIR").unwrap())
        .status()
        .unwrap()
        .success());
}
