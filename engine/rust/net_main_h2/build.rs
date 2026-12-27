// SPDX-License-Identifier: GPL-2.0-or-later
use std::{env, fs, path::PathBuf, process::Command};

fn main() {
    println!("cargo:rerun-if-env-changed=CC");
    println!("cargo:rerun-if-env-changed=CPPFLAGS");
    println!("cargo:rerun-if-changed=tests/driver.sh");
    let variant = if cfg!(feature = "h2ded_target") { "h2ded" } else { "client" };
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    assert!(Command::new("bash")
        .args(["tests/driver.sh", "cargo", variant])
        .arg(&out)
        .status()
        .unwrap()
        .success());
    for name in ["observer", "net_dgrm_h2_target"] {
        let deps = fs::read_to_string(out.join(name).with_extension("d")).unwrap();
        for path in deps.split_whitespace().skip(1).filter(|&s| s != "\\") {
            println!("cargo:rerun-if-changed={path}");
        }
        println!("cargo:rustc-link-arg-tests={}", out.join(name).with_extension("o").display());
    }
}
