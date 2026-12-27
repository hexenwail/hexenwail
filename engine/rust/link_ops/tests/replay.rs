// SPDX-License-Identifier: GPL-2.0-or-later

use link_ops_rs::link_ops::*;
use std::cell::UnsafeCell;
use std::mem::{align_of, offset_of, size_of};
use std::ptr::null_mut;

const FIXTURE: &str = include_str!("fixtures/link_ops.txt");
const HEAD: usize = 8;
const N: usize = HEAD + 1;
const IDS: &[u8; N + 1] = b"01234567H.";
const GUARD: u32 = 0x5a5a5a5a;

// Embedded, naturally aligned links as in world.c. The last slot is a distinct
// poison target, so untouched pointers must stay dirty, not just non-null.
#[repr(C)]
struct Node {
    id: i32,
    before: u32,
    link: LinkC,
    after: u32,
}

struct Pool([UnsafeCell<Node>; N + 1]);

impl Pool {
    fn new() -> Self {
        Self(std::array::from_fn(|id| {
            UnsafeCell::new(Node {
                id: id as i32,
                before: GUARD,
                link: LinkC { prev: null_mut(), next: null_mut() },
                after: GUARD,
            })
        }))
    }

    fn link(&self, i: usize) -> *mut LinkC {
        unsafe { &raw mut (*self.0[i].get()).link }
    }

    // Initialise in place. No node moves while its pointers are in use; all
    // targets (including the poison slot) are live, writable links in this pool.
    fn reset(&self) {
        let poison = self.link(N);
        for i in 0..=N {
            unsafe { *self.link(i) = LinkC { prev: poison, next: poison } };
        }
    }

    fn index(&self, link: *mut LinkC) -> usize {
        (0..=N).find(|&i| self.link(i) == link).expect("foreign link")
    }

    fn topology(&self) -> [u8; N * 2] {
        let mut pairs = [0; N * 2];
        for i in 0..=N {
            let node = unsafe { &*self.0[i].get() };
            assert_eq!((node.before, node.id, node.after), (GUARD, i as i32, GUARD));
            let prev = self.index(node.link.prev);
            let next = self.index(node.link.next);
            if i == N {
                assert_eq!((prev, next), (N, N), "wrote through poison");
            } else {
                pairs[2 * i] = IDS[prev];
                pairs[2 * i + 1] = IDS[next];
            }
        }
        pairs
    }

    fn check_walk(&self, backwards: bool, expected: &str) {
        let mut ids = expected.bytes();
        let mut cursor = self.link(HEAD);
        for n in 0..=N {
            let link = unsafe { &*cursor };
            cursor = if backwards { link.prev } else { link.next };
            let i = self.index(cursor);
            if i == HEAD {
                if n == 0 {
                    assert_eq!(ids.next(), Some(b'-'));
                }
                break;
            }
            assert_ne!(i, N, "walk reached poison");
            if n == N {
                assert_eq!(ids.next(), Some(b'!'));
                break;
            }
            // Recover the enclosing payload, like STRUCT_FROM_LINK in C.
            let node = unsafe { cursor.byte_sub(offset_of!(Node, link)).cast::<Node>() };
            let id = unsafe { (*node).id };
            assert_eq!(ids.next(), Some(IDS[id as usize]), "walk {expected} at {n}");
        }
        assert_eq!(ids.next(), None, "short walk: expected {expected}");
    }
}

fn id(field: &str) -> usize {
    assert_eq!(field.len(), 1);
    IDS[..N].iter().position(|&c| c == field.as_bytes()[0]).unwrap()
}

#[test]
fn replay_c_fixtures() {
    let pool = Pool::new();
    let (mut resets, mut clears, mut removes, mut befores, mut afters) = (0, 0, 0, 0, 0);
    let (mut forward_cycles, mut backward_cycles) = (0, 0);
    let mut lines = FIXTURE.lines();
    let mut layout = lines.next().unwrap().split_whitespace();
    assert_eq!(layout.next(), Some("layout"));
    let mut units = || layout.next().unwrap().parse::<usize>().unwrap();
    let size = size_of::<*mut LinkC>();
    assert_eq!(LinkC_sizeof(), units() * size);
    assert_eq!(LinkC_alignof(), units() * align_of::<*mut LinkC>());
    assert_eq!(LinkC_offsetof_prev(), units() * size);
    assert_eq!(LinkC_offsetof_next(), units() * size);
    assert_eq!(layout.next(), None);

    for (n, line) in lines.enumerate() {
        if line.starts_with("reset ") {
            pool.reset();
            resets += 1;
            continue;
        }
        let mut fields = line.split_whitespace();
        let op = fields.next().unwrap();
        let node = pool.link(id(fields.next().unwrap()));
        let anchor = fields.next().unwrap();
        assert!(resets > 0);
        // The fixture only names links in this pool. Check the entire graph
        // before following any pointers or allowing the next call to use it.
        unsafe {
            match (op, anchor) {
                ("clear", "-") => {
                    ClearLink(node);
                    clears += 1;
                }
                ("remove", "-") => {
                    RemoveLink(node);
                    removes += 1;
                }
                ("before", a) => {
                    InsertLinkBefore(node, pool.link(id(a)));
                    befores += 1;
                }
                ("after", a) => {
                    InsertLinkAfter(node, pool.link(id(a)));
                    afters += 1;
                }
                _ => panic!("bad operation: {line}"),
            }
        }
        let pairs = pool.topology();
        assert_eq!(
            std::str::from_utf8(&pairs).unwrap(),
            fields.next().unwrap(),
            "line {}: {line}",
            n + 2
        );
        let forward = fields.next().unwrap();
        let backward = fields.next().unwrap();
        pool.check_walk(false, forward);
        pool.check_walk(true, backward);
        assert_eq!(fields.next(), None);
        forward_cycles += usize::from(forward.ends_with('!'));
        backward_cycles += usize::from(backward.ends_with('!'));
    }
    assert!(resets >= 12 && clears >= 23 && removes >= 13);
    assert!(befores >= 38 && afters >= 13);
    assert!(forward_cycles >= 6 && backward_cycles >= 6);
}

// A flat sequence starting with the sentinel defines both edges of every
// active link independently of the splice operations. Also check every slot
// outside the ring: only the removed node may contain stale neighbours.
fn check_order(pool: &Pool, order: &[usize], stale: Option<(usize, u8, u8)>) {
    let mut expected = [b'.'; N * 2];
    for (i, &node) in order.iter().enumerate() {
        expected[2 * node] = IDS[order[(i + order.len() - 1) % order.len()]];
        expected[2 * node + 1] = IDS[order[(i + 1) % order.len()]];
    }
    if let Some((node, prev, next)) = stale {
        expected[2 * node] = prev;
        expected[2 * node + 1] = next;
    }
    assert_eq!(pool.topology(), expected, "order {order:?}, stale {stale:?}");
}

#[test]
fn remove_twice_and_relink_in_every_gap() {
    let pool = Pool::new();
    for len in 1..=HEAD {
        for from in 1..=len {
            for to in 1..=len {
                for before in [false, true] {
                    pool.reset();
                    let mut order = [HEAD, 0, 1, 2, 3, 4, 5, 6, 7];
                    let head = pool.link(HEAD);
                    unsafe { ClearLink(head) };
                    check_order(&pool, &order[..1], None);
                    for i in 1..=len {
                        unsafe { InsertLinkBefore(pool.link(order[i]), head) };
                        check_order(&pool, &order[..=i], None);
                    }
                    let node = order[from];
                    let stale = (node, IDS[order[from - 1]], IDS[order[(from + 1) % (len + 1)]]);
                    order[from..=len].rotate_left(1);
                    for _ in 0..2 {
                        unsafe { RemoveLink(pool.link(node)) };
                        check_order(&pool, &order[..len], Some(stale));
                    }
                    unsafe {
                        if before {
                            InsertLinkBefore(pool.link(node), pool.link(order[to % len]));
                        } else {
                            InsertLinkAfter(pool.link(node), pool.link(order[to - 1]));
                        }
                    }
                    order[to..=len].rotate_right(1);
                    check_order(&pool, &order[..=len], None);
                }
            }
        }
    }
}
