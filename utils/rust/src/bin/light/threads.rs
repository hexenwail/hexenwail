// SPDX-License-Identifier: GPL-2.0-or-later
// From utils/common/threads.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2011-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use std::sync::Mutex;
use std::thread;

pub struct Threads {
    pub count: usize,
    pub stack_size: usize,
}

impl Threads {
    pub fn new(requested: i32, stack_size: usize) -> Self {
        let count = if requested < 0 {
            thread::available_parallelism().map_or(1, usize::from)
        } else {
            requested as usize
        };
        let count = count.clamp(1, 32);
        let stack_size = if stack_size == 0 { 0x100000 } else { stack_size };
        println!("Setup for {count} threads, {stack_size:#x} stack size");
        Self { count, stack_size }
    }

    pub fn run(&self, work: impl Fn(usize) -> Result<(), String> + Sync) -> Result<(), String> {
        if self.count == 1 {
            return work(0);
        }
        thread::scope(|scope| {
            let mut workers = Vec::with_capacity(self.count);
            let work = &work;
            for id in 0..self.count {
                let worker = thread::Builder::new()
                    .stack_size(self.stack_size)
                    .spawn_scoped(scope, move || work(id))
                    .map_err(|e| format!("Could not start thread: {e}"))?;
                workers.push(worker);
            }
            for worker in workers {
                worker.join().map_err(|_| "Worker thread panicked")??;
            }
            Ok(())
        })
    }

    // Claim one output slot at a time, without holding the dispatch lock
    // during the work. Results always follow input order, not scheduling.
    pub fn map<T: Send>(
        &self,
        count: usize,
        start: impl Fn(usize) + Sync,
        work: impl Fn(usize) -> Result<T, String> + Sync,
    ) -> Result<Vec<T>, String> {
        if self.count == 1 {
            start(0);
            return (0..count).map(work).collect();
        }
        let mut output: Vec<Option<T>> = (0..count).map(|_| None).collect();
        let pending = Mutex::new(output.iter_mut().enumerate());
        self.run(|id| {
            start(id);
            loop {
                let Some((index, slot)) = pending.lock().unwrap().next() else {
                    return Ok(());
                };
                *slot = Some(work(index)?);
            }
        })?;
        Ok(output.into_iter().flatten().collect())
    }
}
