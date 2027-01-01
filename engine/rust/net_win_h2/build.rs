// SPDX-License-Identifier: GPL-3.0-or-later
// The engine's native socket bridge, with the deterministic Winsock API
// below it. Neither of the original drivers is linked into the replay.
use std::{env, path::Path, process::Command};
#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    let out = env::var_os("OUT_DIR").unwrap();
    let includes = ["tests", "../../hexen2", "../../h2shared", "../../../common"];
    for dir in includes {
        println!("cargo:rerun-if-changed={dir}");
    }
    for source in ["tests/scenarios.c", "../net_udp_socket_target.c", "../net_udp_h2_target.c"] {
        let object = Path::new(&out).join(Path::new(source).file_name().unwrap()).with_extension("o");
        let mut cc = Command::new("cc");
        cc.args(["-std=gnu11", "-O1", "-Wall", "-fno-strict-aliasing", "-D_GNU_SOURCE"]);
        for dir in includes {
            cc.arg("-I").arg(dir);
        }
        cc.arg(if cfg!(feature = "h2ded_target") { "-DSERVERONLY" } else { "-DGLQUAKE" });
        if cfg!(feature = "winsock2") {
            cc.arg("-D_USE_WINSOCK2");
        }
        if source != "tests/scenarios.c" {
            cc.arg("-DTEST_SOCKET_TARGET");
        }
        assert!(cc.arg("-c").arg(source).arg("-o").arg(&object).status().unwrap().success());
        println!("cargo:rerun-if-changed={source}");
        println!("cargo:rustc-link-arg={}", object.display());
    }
}
