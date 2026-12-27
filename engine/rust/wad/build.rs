// SPDX-License-Identifier: GPL-2.0-or-later

fn main() {
    // Only the replay intercepts frees of the static mapping supplied by its FS stub.
    println!("cargo:rustc-link-arg-tests=-Wl,--wrap=free");
}
