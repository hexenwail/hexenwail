// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone replay crates compile selected engine modules against C oracles.
// Use the production ABI without linking a second engine or panic runtime.
use std::{env, fs, path::PathBuf};

pub fn generate() {
    println!("cargo:rerun-if-changed=../src/lib.rs");
    println!("cargo:rustc-check-cfg=cfg(feature, values(\"cfgfile\", \"cl_demo\", \"cl_entities\", \"cl_parse_h2\", \"mathlib\", \"net_dispatch_h2\", \"platform_web_soft\", \"silent_client\", \"sv_ents_hw\", \"sv_input_h2\", \"sv_main_init\", \"sv_main_sound\", \"sv_multicast_hw\", \"sv_phys\", \"sv_ucmd_hw\", \"sv_user_h2\", \"sv_user_hw\"))");
    let root = fs::read_to_string("../src/lib.rs").unwrap();
    let (_, abi) = root.split_once("// BEGIN shared replay ABI\n").unwrap();
    let (abi, _) = abi.split_once("// END shared replay ABI").unwrap();
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    fs::write(out.join("shared_abi.rs"), abi).unwrap();
}
