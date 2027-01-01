// SPDX-License-Identifier: GPL-2.0-or-later
use std::{env, fs, path::PathBuf, process::Command};
#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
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
    let deps = fs::read_to_string(out.join("observer.d")).unwrap();
    for path in deps.split_whitespace().skip(1).filter(|&s| s != "\\") {
        println!("cargo:rerun-if-changed={path}");
    }
    println!("cargo:rustc-link-arg-tests={}", out.join("observer.o").display());
}
