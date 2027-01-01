// SPDX-License-Identifier: GPL-2.0-or-later
use std::{env, fs, process::Command};

#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    let target = match (cfg!(feature = "h2ded_target"), cfg!(feature = "hwsv_target")) {
        (false, false) => "CLIENT",
        (true, false) => "H2DED",
        (false, true) => "HWSV",
        (true, true) => panic!("select only one server"),
    };
    let out = env::var("OUT_DIR").unwrap();
    let adapter = "../sys_win_target.c";
    for path in ["tests/native.c", "tests/process.h", "../sys_target.h", adapter] {
        println!("cargo:rerun-if-changed={path}");
    }
    for header in ["quakedef", "winquake", "windows"] {
        fs::write(format!("{out}/{header}.h"), "").unwrap();
    }
    fs::copy(adapter, format!("{out}/system_under_test.c")).unwrap();
    let object = format!("{out}/native.o");
    assert!(Command::new("cc")
        .args(["-std=c11", "-fshort-wchar", "-O2", "-Wall", "-Werror",
            "-Wno-unused-function", "-Wno-unused-variable", "-I", &out, "-I", "..",
            &format!("-D{target}"), "-c", "tests/native.c", "-o", &object])
        .status().unwrap().success());
    println!("cargo:rustc-link-arg-tests={object}");
}
