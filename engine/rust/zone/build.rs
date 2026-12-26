// SPDX-License-Identifier: GPL-2.0-or-later
use std::{env, process::Command};

fn main() {
    let out = env::var("OUT_DIR").unwrap();
    println!("cargo:rustc-link-search=native={out}");
    for path in ["../zone_target.c", "../../h2shared/zone_target.h", "tests/native.c"] {
        println!("cargo:rerun-if-changed={path}");
    }
    for (arm, define) in [("client", "-DGLQUAKE"), ("serveronly", "-DSERVERONLY")] {
        let object = format!("{out}/{arm}.o");
        assert!(Command::new("cc")
            .args(["-c", "-I../../h2shared", define, "../zone_target.c", "-o", &object])
            .status().unwrap().success());
        assert!(Command::new("ar")
            .args(["crs", &format!("{out}/libzone_{arm}.a"), &object])
            .status().unwrap().success());
    }
    let native = format!("{out}/native.o");
    assert!(Command::new("cc").args(["-c", "tests/native.c", "-o", &native])
        .status().unwrap().success());
    println!("cargo:rustc-link-arg-tests={native}");
}
