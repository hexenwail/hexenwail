// SPDX-License-Identifier: GPL-2.0-or-later
#[path = "../../src/strlcpy.rs"]
mod strlcpy;
#[path = "host.rs"]
mod zone;
const CLIENT: bool = true;
const FIXTURE: &str = include_str!("fixtures/client.txt");
mod replay;
