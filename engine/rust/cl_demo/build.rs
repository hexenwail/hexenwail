// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// The two test binaries need different client layouts. Both link only the
// shipping dispatcher, the test callbacks and the real common/path helpers.
use std::{env, path::PathBuf, process::Command};

fn main() {
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let cc = env::var_os("CC").unwrap_or_else(|| "cc".into());
    println!("cargo:rerun-if-env-changed=CC");
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rustc-link-search=native={}", out.display());
    println!("cargo:rustc-link-arg=-Wl,--wrap=FS_OpenFileHandle,--wrap=FS_MakePath_BUF");
    for (name, flags) in [("demo_gl", ["-DGLQUAKE", "-DH2W_INTEGRATED"]),
                          ("demo_web", ["-DWEBSOFT", "-DWEBQUAKE"])] {
        let mut ar = Command::new("ar");
        ar.arg("crs").arg(out.join(format!("lib{name}.a")));
        for src in ["tests/session.c", "../cl_demo_target.c", "../../h2shared/common.c", "../../../common/qsnprint.c"] {
            let obj = out.join(PathBuf::from(src).file_stem().unwrap()).with_extension("o");
            let status = Command::new(&cc)
                .args(["-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-D_GNU_SOURCE", "-DCARGO_REPLAY",
                       "-ffunction-sections", "-fdata-sections", "-I../../hexen2", "-I../../h2shared",
                       "-I../../../common", "-MMD", "-c"])
                .args(flags).arg(src).arg("-o").arg(&obj).status().unwrap();
            assert!(status.success(), "compiling {src} for {name}");
            let deps = std::fs::read_to_string(obj.with_extension("d")).unwrap();
            for dep in deps.split_once(": ").unwrap().1.split_whitespace().filter(|s| *s != "\\") {
                println!("cargo:rerun-if-changed={dep}");
            }
            ar.arg(obj);
        }
        assert!(ar.status().unwrap().success());
    }
}
