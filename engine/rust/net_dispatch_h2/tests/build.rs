// SPDX-License-Identifier: GPL-2.0-or-later
// The dispatch and lifecycle crates each link their own scripted driver table
// and the real target accessors. The engine modules come from tests/replay.rs.
use std::{env, fs, path::PathBuf, process::Command};

fn main() {
    println!("cargo:rerun-if-env-changed=CC");
    println!("cargo:rerun-if-env-changed=CPPFLAGS");
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let mut files = vec!["tests/observer.c", "../net_dgrm_h2_target.c", "../../h2shared/common.c"];
    if cfg!(feature = "net_lifecycle_h2") {
        files.push("../../../common/qsnprint.c");
        if !cfg!(feature = "h2ded_target") {
            files.push("../net_loop_h2_target.c");
        }
    }
    for file in files {
        let obj = out.join(std::path::Path::new(file).file_stem().unwrap()).with_extension("o");
        let dep = obj.with_extension("d");
        let mut cc = Command::new(env::var_os("CC").unwrap_or_else(|| "cc".into()));
        cc.arg(if cfg!(feature = "h2ded_target") { "-DSERVERONLY" } else { "-DGLQUAKE" });
        assert!(cc
            .args(["-std=gnu11", "-O2", "-Wall", "-D_GNU_SOURCE", "-DCARGO_REPLAY"])
            .args(["-ffunction-sections", "-fdata-sections", "-I../../hexen2", "-I../../h2shared", "-I../../../common"])
            .args(env::var("CPPFLAGS").unwrap_or_default().split_whitespace())
            .args(["-MMD", "-MF"]).arg(&dep)
            .args(["-c", file, "-o"]).arg(&obj)
            .status().unwrap().success());
        for path in fs::read_to_string(dep).unwrap().split_whitespace().skip(1).filter(|s| *s != "\\") {
            println!("cargo:rerun-if-changed={path}");
        }
        println!("cargo:rustc-link-arg-tests={}", obj.display());
    }
}
