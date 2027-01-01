// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use std::{env, fs, path::PathBuf, process::Command};

#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    // The wrappers live at the no_std crate root. Take their definitions
    // unchanged rather than implementing a second callback ABI in the test.
    let root = fs::read_to_string("../src/lib.rs").unwrap();
    let mut modules = String::from("include!(\"shared_abi.rs\");\n");
    for start in ["macro_rules! vm_call ", "pub mod vm_callback ", "macro_rules! vm_export "] {
        let def = &root[root.find(start).expect("callback definition")..];
        modules.push_str(&def[..def.find("\n}\n").unwrap() + 3]);
    }
    // Export only inside the host crate: macro_export is not valid for
    // absolute paths into a macro-expanded (include!) definition.
    modules.push_str("pub(crate) use vm_export;\n");
    fs::write(out.join("callbacks.rs"), modules).unwrap();
    for file in ["../src/lib.rs", "tests/build_native.sh", "tests/native.c", "tests/vm_commands.inc",
                 "../vm_disposition.h", "../pr_boundary/tests/disposition.c",
                 "../../../scripts/build-vm-disposition.sh", "../src/host_recovery.rs", "../src/host_create.rs",
                 "../src/host_kill.rs", "../src/player_commands.rs",
                 "../../hexen2/host.c", "../../hexen2/host_lifecycle.inc", "../src/host_fatal.rs",
                 "../../hexenworld/server/sv_main.c", "../../h2shared/common.c", "../../../common/qsnprint.c"] {
        println!("cargo:rerun-if-changed={file}");
    }
    assert!(Command::new("bash").arg("tests/build_native.sh").arg(&out)
        .env_remove("GENERATE").status().unwrap().success());
    println!("cargo:rustc-link-search=native={}", out.display());
}
