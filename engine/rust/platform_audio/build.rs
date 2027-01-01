// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use std::{env, fs, path::PathBuf, process::Command};

#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    println!("cargo:rerun-if-env-changed=CC");
    let mut cc = Command::new(env::var_os("CC").unwrap_or_else(|| "cc".into()));
    cc.args(["-std=gnu11", "-O2", "-ffunction-sections", "-fdata-sections", "-DSDLQUAKE",
             "-DNO_SPLASHES", "-I../../../common", "-I../../hexen2", "-I../../h2shared",
             "-I../../../oslibs/windows/SDL3/include", "-Itests"]);
    if env::var_os("CARGO_FEATURE_PLATFORM_ALSA").is_some() {
        cc.args(["-DGLQUAKE", "-DGL_DLSYM"]);
        println!("cargo:rustc-link-arg-tests=-Wl,--wrap=dlopen,--wrap=dlclose,--wrap=dlsym,--wrap=dlerror");
    } else {
        cc.args(["-DWEBQUAKE", "-DWEBSOFT", "-DNO_ALSA_AUDIO"]);
    }
    let obj = out.join("client.o");
    let dep = out.join("client.d");
    let status = cc.args(["-MMD", "-MF"]).arg(&dep).args(["-c", "tests/client.c", "-o"])
        .arg(&obj).status().unwrap();
    assert!(status.success(), "compiling audio adapters");
    let deps = fs::read_to_string(dep).unwrap();
    for path in deps.split_once(':').unwrap().1.split_whitespace().filter(|p| *p != "\\") {
        println!("cargo:rerun-if-changed={path}");
    }
    println!("cargo:rustc-link-arg-tests=-Wl,--wrap=calloc,--wrap=free");
    println!("cargo:rustc-link-arg-tests={}", obj.display());
}
