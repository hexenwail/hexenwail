// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/msg_io.rs"]
mod msg_io;
#[path = "../../src/physent.rs"]
mod physent;
#[path = "../../src/sizebuf.rs"]
mod sizebuf;

// Keep the replay inside the production module so it can exercise the
// private prediction cursor without exporting engine-only test accessors.
mod predictor {
    include!("../../src/cl_predict_hw.rs");

    #[cfg(test)]
    mod replay {
        include!("../tests/replay.rs");
    }
}
