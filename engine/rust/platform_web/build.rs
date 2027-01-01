// SPDX-License-Identifier: GPL-2.0-or-later
use std::{env, process::Command};

#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    for path in [
        "tests/build.sh",
        "../src",
        "../../../tools/platform_web",
        "../../h2shared",
        "../../hexen2",
        "../../tests/launcherenv_test.c",
        "../../../common",
        "../../../oslibs/windows/SDL3/include",
    ] {
        println!("cargo:rerun-if-changed={path}");
    }
    for key in ["CC", "WEB_RUST"] {
        println!("cargo:rerun-if-env-changed={key}");
    }
    let rust = env::var_os("WEB_RUST").unwrap_or_else(|| "engine/rust".into());
    let status = Command::new("bash")
        .current_dir("../../..")
        .arg("engine/rust/platform_web/tests/build.sh")
        .arg(env::var_os("OUT_DIR").unwrap())
        .arg(rust)
        .status()
        .unwrap();
    assert!(status.success());
}
