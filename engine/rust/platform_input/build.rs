// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use std::{env, fs, path::PathBuf, process::Command};

#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    println!("cargo:rerun-if-env-changed=CC");
    println!("cargo:rerun-if-env-changed=AR");
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    println!("cargo:rustc-link-search=native={}", out.display());
    fs::create_dir_all(out.join("emscripten")).unwrap();
    fs::write(out.join("emscripten/emscripten.h"), "#define EMSCRIPTEN_KEEPALIVE\n").unwrap();
    for (test, defines) in [
        ("desktop", ["-DGLQUAKE", "-DGL_DLSYM"]),
        ("web", ["-DWEBQUAKE", "-DWEBSOFT"]),
    ] {
        let object = out.join(test).with_extension("o");
        let deps = object.with_extension("d");
        let status = Command::new(env::var_os("CC").unwrap_or_else(|| "cc".into()))
            .args(["-std=gnu11", "-O2", "-Wall", "-Werror", "-Wno-unused-function",
                   "-ffunction-sections", "-fdata-sections", "-DSDLQUAKE", "-DNO_SPLASHES",
                   "-I../../../common", "-I../../hexen2", "-I../../h2shared",
                   "-I../../../oslibs/windows/SDL3/include", "-I"])
            .arg(&out).args(defines).args(["-MMD", "-MF"]).arg(&deps)
            .args(["-c", "tests/client.c", "-o"]).arg(&object).status().unwrap();
        assert!(status.success(), "compiling {test} input client");
        let headers = fs::read_to_string(deps).unwrap();
        for file in headers.split_once(':').unwrap().1.split_whitespace().filter(|s| *s != "\\") {
            println!("cargo:rerun-if-changed={file}");
        }
        // Each test executable needs one variant of the same client symbols.
        let status = Command::new(env::var_os("AR").unwrap_or_else(|| "ar".into()))
            .arg("crs").arg(out.join(format!("libinput_{test}.a"))).arg(&object)
            .status().unwrap();
        assert!(status.success(), "archiving {test} input client");
    }
}
