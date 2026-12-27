// SPDX-License-Identifier: GPL-2.0-or-later
// Native observer, layout checks and the production socket/loopback adapters.
use std::{env, fs, path::PathBuf, process::Command};

fn main() {
    println!("cargo:rerun-if-env-changed=CC");
    println!("cargo:rerun-if-env-changed=CPPFLAGS");
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let dedicated = cfg!(feature = "h2ded_target");
    if !dedicated {
        println!("cargo:rustc-cfg=feature=\"net_loop_h2\"");
    }
    for file in [
        "tests/observer.c",
        "../net_udp_h2_target.c",
        "../net_udp_socket_target.c",
        "../net_loop_h2_target.c",
    ] {
        if dedicated && file == "../net_loop_h2_target.c" {
            continue;
        }
        let obj = out.join(std::path::Path::new(file).file_stem().unwrap()).with_extension("o");
        let dep = obj.with_extension("d");
        let mut cc = Command::new(env::var_os("CC").unwrap_or_else(|| "cc".into()));
        if dedicated {
            cc.args(["-DSERVERONLY", "-I../../hexen2/server"]);
        } else {
            cc.arg("-DGLQUAKE");
        }
        assert!(cc
            .args(["-std=gnu11", "-O1", "-D_GNU_SOURCE=1", "-I../../hexen2", "-I../../h2shared", "-I../../../common"])
            .args(env::var("CPPFLAGS").unwrap_or_default().split_whitespace())
            .args(["-MMD", "-MF"])
            .arg(&dep)
            .args(["-c", file, "-o"])
            .arg(&obj)
            .status()
            .unwrap()
            .success());
        for path in fs::read_to_string(dep).unwrap().split_whitespace().skip(1).filter(|&s| s != "\\") {
            println!("cargo:rerun-if-changed={path}");
        }
        println!("cargo:rustc-link-arg-tests={}", obj.display());
    }
}
