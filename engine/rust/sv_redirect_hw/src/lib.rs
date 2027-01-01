// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Test-only host. Include at crate scope to initialize the private C call fields
// without a second copy of print_call_t or any changes to the engine module.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
include!("../../src/sv_redirect_hw.rs");

impl Print {
    pub fn new(source: Source) -> Self {
        Self {
            source,
            action: Action::Start,
            flags: 0,
            level: 0,
            developer: 0,
            full_log: 0,
            state: 0,
            threshold: 0,
            count: 0,
            index: 0,
            byte: 0,
            text: ptr::null(),
        }
    }

    pub fn console(flags: u32, developer: i32, full_log: bool) -> Self {
        Self {
            flags,
            developer,
            full_log: full_log.into(),
            ..Self::new(Source::Console)
        }
    }

    pub fn client(level: i32, threshold: i32) -> Self {
        Self { level, threshold, ..Self::new(Source::Client) }
    }

    pub fn broadcast(level: i32, count: i32) -> Self {
        Self { level, count, index: -1, ..Self::new(Source::Broadcast) }
    }

    pub fn command(state: i32) -> Self {
        Self { state, ..Self::new(Source::Command) }
    }

    pub fn lookup(&mut self, clients: &[(i32, i32)]) -> usize {
        let index = self.index as usize;
        (self.state, self.threshold) = clients[index];
        index
    }

    pub fn byte(&self) -> i32 {
        self.byte
    }

    pub fn text(&self) -> *const c_char {
        self.text
    }

    pub fn set_text(&mut self, msg: *const c_char) {
        self.text = msg;
    }
}
