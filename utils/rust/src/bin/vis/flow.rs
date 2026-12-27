// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2011-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::geometry::{Point, SeparatorStats, Winding};
use super::{Graph, Options, Portal};
use std::borrow::Cow;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::Mutex;

pub fn contains(mask: &[u64], leaf: usize) -> bool {
    mask[leaf / 64] & (1 << (leaf % 64)) != 0
}

pub fn insert(mask: &mut [u64], leaf: usize) {
    mask[leaf / 64] |= 1 << (leaf % 64);
}

#[derive(Default)]
pub struct Stats {
    pub chains: usize,
    pub separators: SeparatorStats,
    checks: usize,
    tests: usize,
    passes: usize,
    vis_tests: usize,
    might_tests: usize,
}

impl Stats {
    fn merge(&mut self, other: Self) {
        self.chains += other.chains;
        self.separators.tested += other.separators.tested;
        self.separators.rejected += other.separators.rejected;
        self.checks += other.checks;
        self.tests += other.tests;
        self.passes += other.passes;
        self.vis_tests += other.vis_tests;
        self.might_tests += other.might_tests;
    }
}

impl Graph {
    // Flood through mutually facing portals. Only test geometry on edges
    // leading to unreached leaves, rather than building a portal-pair table.
    fn coarse_visibility(&mut self) {
        let mut pending = Vec::new();
        for id in 0..self.portals.len() {
            let base = &self.portals[id];
            let mut mask = vec![0; self.leaves.len().div_ceil(64)];
            insert(&mut mask, base.leaf);
            pending.push(base.leaf);
            let mut count = 0;
            while let Some(leaf) = pending.pop() {
                count += 1;
                for &index in &self.leaves[leaf] {
                    let p = &self.portals[index];
                    if !contains(&mask, p.leaf)
                        && base.plane.in_front(&p.points)
                        && p.plane.flipped().in_front(&base.points)
                    {
                        insert(&mut mask, p.leaf);
                        pending.push(p.leaf);
                    }
                }
            }
            self.portals[id].might = mask;
            self.portals[id].count = count;
        }
    }

    pub fn calculate(&mut self, options: &Options) -> Result<Stats, String> {
        self.coarse_visibility();
        if options.fast {
            return Ok(Stats::default());
        }

        // Small floods finish first, so later flows can usually test against
        // tighter bounds. Preserve file order among equally complex portals.
        let mut order: Vec<_> = (0..self.portals.len()).collect();
        order.sort_unstable_by_key(|&id| (self.portals[id].count, id));
        let next = AtomicUsize::new(0);
        let total = Mutex::new(Stats::default());
        options.threads.run(|number| {
            println!("Begining LeafThread: {number}");
            let mut worker = Worker {
                graph: self,
                options,
                stats: Stats::default(),
                active: vec![false; self.leaves.len()],
                stack: Vec::new(),
                masks: Vec::new(),
                sources: Vec::new(),
            };
            while let Some(&id) = order.get(next.fetch_add(1, Ordering::Relaxed)) {
                worker.flow(id)?;
            }
            println!("Completed LeafThread: {number}");
            total.lock().unwrap().merge(worker.stats);
            Ok(())
        })?;
        let stats = total.into_inner().unwrap();
        if options.verbose {
            println!(
                "portalcheck: {}  portaltest: {}  portalpass: {}",
                stats.checks, stats.tests, stats.passes
            );
            println!(
                "c_vistest: {}  c_mighttest: {}",
                stats.vis_tests, stats.might_tests
            );
        }
        Ok(stats)
    }
}

struct Frame<'a> {
    incoming: &'a Portal,
    exits: std::slice::Iter<'a, usize>,
    pass: Option<Winding<'a>>,
    clipped_source: bool,
}

// Keep the DFS stack off the worker's native stack. Sibling branches reuse
// a candidate bitset, and a source winding stays shared until a split.
struct Worker<'a> {
    graph: &'a Graph,
    options: &'a Options,
    stats: Stats,
    active: Vec<bool>,
    stack: Vec<Frame<'a>>,
    masks: Vec<Vec<u64>>,
    sources: Vec<Vec<Point>>,
}

impl Worker<'_> {
    fn flow(&mut self, id: usize) -> Result<(), String> {
        let base = &self.graph.portals[id];
        let mut visible = vec![0; base.might.len()];
        insert(&mut visible, base.leaf);
        self.stats.chains += 1;
        self.active[base.leaf] = true;
        self.stack.push(Frame {
            incoming: base,
            exits: self.graph.leaves[base.leaf].iter(),
            pass: None,
            clipped_source: false,
        });

        while !self.stack.is_empty() {
            let depth = self.stack.len() - 1;
            let frame = &mut self.stack[depth];
            let Some(&index) = frame.exits.next() else {
                self.active[frame.incoming.leaf] = false;
                if frame.clipped_source {
                    self.sources.pop();
                }
                self.stack.pop();
                continue;
            };
            let portal = &self.graph.portals[index];
            if depth == self.masks.len() {
                self.masks.push(vec![0; visible.len()]);
            }
            let (ancestors, child) = self.masks.split_at_mut(depth);
            let prior = ancestors.last().unwrap_or(&base.might);
            if !contains(prior, portal.leaf) {
                continue;
            }

            // OnceLock publishes only complete results. A concurrent flow
            // that is still working is safely approximated by its flood.
            let test = if let Some(mask) = portal.visible.get() {
                self.stats.vis_tests += 1;
                mask
            } else {
                self.stats.might_tests += 1;
                &portal.might
            };
            let mut more = false;
            for (i, word) in child[0].iter_mut().enumerate() {
                *word = prior[i] & test[i];
                more |= *word & !visible[i] != 0;
            }
            let back = portal.plane.flipped();
            if !more || frame.incoming.plane.parallel(back) {
                continue;
            }
            self.stats.checks += 1;
            let mut target = Cow::Borrowed(portal.points.as_ref());
            if !base.plane.clip(&mut target)? {
                continue;
            }
            let mut clipped_source = false;
            if let Some(pass) = &frame.pass {
                let original = self.sources.last().map_or(base.points.as_ref(), Vec::as_slice);
                let mut source = Cow::Borrowed(original);
                if !frame.incoming.plane.clip(&mut target)? || !back.clip(&mut source)? {
                    continue;
                }
                self.stats.tests += 1;
                let level = self.options.level;
                let gil = self.options.gil;
                let sep = &mut self.stats.separators;
                if (level > 0 && !sep.clip(&source, pass, &mut target, false, gil)?)
                    || (level > 1 && !sep.clip(pass, &source, &mut target, true, gil)?)
                    || (level > 2 && !sep.clip(&target, pass, &mut source, false, gil)?)
                    || (level > 3 && !sep.clip(pass, &target, &mut source, true, gil)?)
                {
                    continue;
                }
                self.stats.passes += 1;
                if let Cow::Owned(points) = source {
                    self.sources.push(points);
                    clipped_source = true;
                }
            }
            if self.active[portal.leaf] {
                return Err("CheckStack: leaf recursion".into());
            }
            self.stats.chains += 1;
            self.active[portal.leaf] = true;
            insert(&mut visible, portal.leaf);
            self.stack.push(Frame {
                incoming: portal,
                exits: self.graph.leaves[portal.leaf].iter(),
                pass: Some(target),
                clipped_source,
            });
        }

        if self.options.verbose {
            let count: u32 = visible.iter().map(|word| word.count_ones()).sum();
            println!(
                "portal:{id:4}  mightsee:{:4}  cansee:{count:4}",
                base.count
            );
        }
        base.visible.set(visible).map_err(|_| "PortalFlow: reflowed".into())
    }
}
