// SPDX-License-Identifier: GPL-3.0-or-later
// Link only the selected transport. The codec is identical in both runs.
#[path = "../tests/hw_replay_build.rs"]
mod native;
mod table {
    include!("../build.rs");
    pub fn generate() {
        main()
    }
}
fn main() {
    table::generate();
    println!("cargo:rerun-if-changed=../build.rs");
    let files = if cfg!(feature = "c-oracle") {
        &["../../hexenworld/shared/net_udp.c"][..]
    } else {
        &["../net_udp_socket_target.c", "../net_udp_hw_target.c"][..]
    };
    native::link(files);
}
