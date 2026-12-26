// SPDX-License-Identifier: GPL-3.0-or-later
#[path = "../tests/hw_replay_build.rs"]
mod native;
fn main() {
    native::link(if cfg!(feature = "c-oracle") {
        &["../../hexenworld/shared/net_chan.c"]
    } else {
        &["../net_chan_target.c"]
    });
}
