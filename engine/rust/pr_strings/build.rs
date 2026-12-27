// SPDX-License-Identifier: GPL-3.0-or-later
// Both pr_edict.c suites use the production archive and the real C adapters
// in child processes. Keep engine-rs's panic handler outside the test runner.
use std::{env, path::PathBuf, process::Command};

fn main() {
    for key in ["CC", "RUST_LIB"] {
        println!("cargo:rerun-if-env-changed={key}");
    }
    for path in [
        "tests/native.sh", "tests/cases.c", "../../h2shared", "../../hexen2",
        "../../hexenworld/server", "../../hexenworld/shared", "../../../common",
    ] {
        println!("cargo:rerun-if-changed={path}");
    }
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let archive = if let Some(path) = env::var_os("RUST_LIB") {
        let path = PathBuf::from(path);
        println!("cargo:rerun-if-changed={}", path.display());
        path
    } else {
        for path in ["../src", "../Cargo.toml", "../build.rs"] {
            println!("cargo:rerun-if-changed={path}");
        }
        let target = out.join("engine");
        assert!(Command::new(env::var_os("CARGO").unwrap())
            .args(["build", "--release", "--offline", "--features", "pr_exec_live",
                   "--manifest-path", "../Cargo.toml", "--target-dir"])
            .arg(&target).status().unwrap().success());
        target.join("release/libengine_rs.a")
    };
    assert!(Command::new("bash").arg("tests/native.sh").arg(out).arg(archive)
        .status().unwrap().success());
}
