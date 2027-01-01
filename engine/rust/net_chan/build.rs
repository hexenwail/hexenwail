// SPDX-License-Identifier: GPL-3.0-or-later
#[path = "../tests/hw_replay_build.rs"]
mod native;
#[path = "../tests/shared_abi.rs"]
mod shared_abi;

fn main() {
    shared_abi::generate();
    native::link(if cfg!(feature = "c-oracle") {
        &["../../hexenworld/shared/net_chan.c"]
    } else {
        &[]
    });
}
