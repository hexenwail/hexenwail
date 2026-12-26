// SPDX-License-Identifier: GPL-3.0-or-later
// Link only the selected transport. The codec is identical in both runs.
mod table {
    include!("../build.rs");
    pub fn generate() {
        main()
    }
}
fn main() {
    table::generate();
    println!("cargo:rerun-if-changed=../build.rs");
    println!("cargo:rerun-if-env-changed=CC");
    let out = std::path::PathBuf::from(std::env::var_os("OUT_DIR").unwrap());
    let files = if cfg!(feature = "c-oracle") {
        &["../../hexenworld/shared/net_udp.c"][..]
    } else {
        &["../net_udp_socket_target.c", "../net_udp_hw_target.c"][..]
    };
    for file in files
        .iter()
        .chain(["tests/observer.c", "../../../common/qsnprint.c"].iter())
    {
        let obj = out
            .join(std::path::Path::new(file).file_stem().unwrap())
            .with_extension("o");
        let mut cmd =
            std::process::Command::new(std::env::var_os("CC").unwrap_or_else(|| "cc".into()));
        let dep = obj.with_extension("d");
        assert!(cmd
            .args([
                "-O1",
                "-DH2W",
                "-DSERVERONLY",
                "-I../../hexenworld/server",
                "-I../../hexenworld/shared",
                "-I../../h2shared",
                "-I../../../common",
                "-MMD",
                "-MF"
            ])
            .arg(&dep)
            .args(["-c", file, "-o"])
            .arg(&obj)
            .status()
            .unwrap()
            .success());
        for path in std::fs::read_to_string(dep)
            .unwrap()
            .split_whitespace()
            .skip(1)
            .filter(|&s| s != "\\")
        {
            println!("cargo:rerun-if-changed={path}");
        }
        println!("cargo:rustc-link-arg-tests={}", obj.display());
    }
}
