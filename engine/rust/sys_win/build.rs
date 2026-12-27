// SPDX-License-Identifier: GPL-2.0-or-later
use std::{env, fs, process::Command};

fn main() {
    let (target, dir) = match (cfg!(feature = "h2ded_target"), cfg!(feature = "hwsv_target")) {
        (false, false) => ("CLIENT", "../../hexen2"),
        (true, false) => ("H2DED", "../../hexen2/server"),
        (false, true) => ("HWSV", "../../hexenworld/server"),
        (true, true) => panic!("select only one server"),
    };
    let out = env::var("OUT_DIR").unwrap();
    let adapter = format!("{dir}/sys_win.c");
    for path in ["tests/native.c", "tests/process.h", "../sys_win_target.h", &adapter] {
        println!("cargo:rerun-if-changed={path}");
    }
    // Search the fixture headers before the engine's own directory. The
    // adapter still includes sys_win_target.h, including its SDK layout probes.
    for header in ["quakedef", "winquake", "sys_sdl", "debuglog", "windows"] {
        fs::write(format!("{out}/{header}.h"), "").unwrap();
    }
    fs::copy(adapter, format!("{out}/system_under_test.c")).unwrap();
    let object = format!("{out}/native.o");
    assert!(Command::new("cc")
        .args(["-std=c11", "-fshort-wchar", "-O2", "-Wall", "-Werror",
            "-Wno-unused-function", "-Wno-unused-variable", "-I", &out, "-I", dir,
            &format!("-D{target}"), "-c", "tests/native.c", "-o", &object])
        .status().unwrap().success());
    println!("cargo:rustc-link-arg-tests={object}");
}
