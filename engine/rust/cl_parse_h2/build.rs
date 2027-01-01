// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// The production Rust dispatcher links only the replay host, never original.c.
use std::{env, path::PathBuf, process::Command};

#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let cc = env::var_os("CC").unwrap_or_else(|| "cc".into());
    println!("cargo:rerun-if-env-changed=CC");
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rustc-link-search=native={}", out.display());
    for (test, target) in [("gl", "-DGLQUAKE"), ("web", "-DWEBSOFT")] {
        let mut ar = Command::new("ar");
        ar.arg("crs").arg(out.join(format!("libparse_{test}.a")));
        for src in ["tests/packets.c", "tests/callbacks.c"] {
            let stem = std::path::Path::new(src).file_stem().unwrap().to_str().unwrap();
            let obj = out.join(format!("{test}-{stem}.o"));
            let mut command = Command::new(&cc);
            command.args(["-std=gnu11", "-O2", "-Wall", "-Werror", "-I../../../common",
                          "-I../../h2shared", "-I../../hexen2", "-I..", "-DTRACE_PARSER", target]);
            command.arg("-Wextra");
            let status = command.args(["-MMD", "-c", src, "-o"]).arg(&obj).status().unwrap();
            assert!(status.success(), "compiling {src} for {target}");
            let deps = std::fs::read_to_string(obj.with_extension("d")).unwrap();
            for dep in deps.split_once(": ").unwrap().1.split_whitespace().filter(|s| *s != "\\") {
                println!("cargo:rerun-if-changed={dep}");
            }
            ar.arg(obj);
        }
        assert!(ar.status().unwrap().success());
    }
}
