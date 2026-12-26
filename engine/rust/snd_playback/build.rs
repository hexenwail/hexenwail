// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use std::{env, fs, path::PathBuf, process::Command};

fn main() {
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    println!("cargo:rerun-if-env-changed=CC");
    for source in ["tests/client.c", "../../h2shared/common.c", "../../../common/qsnprint.c"] {
        let obj = out.join(source.rsplit('/').next().unwrap()).with_extension("o");
        let dep = obj.with_extension("d");
        let status = Command::new(env::var_os("CC").unwrap_or_else(|| "cc".into()))
            .args(["-std=gnu11", "-O2", "-fwrapv", "-ffp-contract=off", "-ffunction-sections",
                   "-fdata-sections", "-DWEBQUAKE", "-DWEBSOFT", "-I../../../common", "-I../../hexen2",
                   "-I../../h2shared", "-I..", "-MMD", "-MF"])
            .arg(&dep).args(["-c", source, "-o"]).arg(&obj).status().unwrap();
        assert!(status.success(), "compiling {source}");
        let deps = fs::read_to_string(dep).unwrap();
        for path in deps.split_once(':').unwrap().1.split_whitespace().filter(|p| *p != "\\") {
            println!("cargo:rerun-if-changed={path}");
        }
        println!("cargo:rustc-link-arg-tests={}", obj.display());
    }
}
