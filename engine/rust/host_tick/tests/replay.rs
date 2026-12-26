// SPDX-License-Identifier: GPL-3.0-or-later
// Inputs from engine/tests/host_serverframe_test.c and clocks.inc.
// Copyright (C) 2026 Hexenwail contributors.
use std::fmt::Write;
include!("../../src/host_tick.rs");

// Match C %a exactly. The input corpus has normal finite clocks and +0.
fn hex(x: f64) -> String {
    if x.to_bits() == 0 {
        return "0x0p+0".into();
    }
    assert!(x.is_normal());
    let sign = if x < 0. { "-" } else { "" };
    let exp = ((x.to_bits() >> 52) & 2047) as i32 - 1023;
    let frac = format!(".{:013x}", x.to_bits() & ((1 << 52) - 1));
    format!(
        "{sign}0x1{}p{exp:+}",
        frac.trim_end_matches('0').trim_end_matches('.')
    )
}

#[derive(Default)]
struct Host {
    dedicated: bool,
    split: bool,
    active: bool,
    paused: bool,
    toggle: bool,
    menu: bool,
    clients: i32,
    now: f64,
    last: f64,
    accum: f64,
    predict: f64,
    frame: f64,
    qc: f32,
    disconnect: char,
    failure: char,
    after: usize,
    line: String,
}
impl Host {
    fn drive(&mut self, plan: Plan) -> bool {
        use Action::*;
        let mut s = Schedule {
            plan,
            render: self.frame,
            saved: 0.,
            remaining: 0.,
            dedicated: self.dedicated.into(),
            split: self.split.into(),
            action: Begin,
        };
        let mut result = 0;
        for _ in 0..1024 {
            let action = unsafe {
                Host_NextTick(
                    &mut s,
                    &mut self.frame,
                    self.active.into(),
                    self.paused.into(),
                    self.clients,
                    result,
                )
            };
            result = 0;
            let op = match action {
                Begin => panic!("internal action"),
                Done => return false,
                Cancelled => return true,
                FrameTime | SubstepTime => {
                    self.qc = self.frame as f32;
                    continue;
                }
                LocalCommand | RemoteCommand => 'D',
                Clear => 'C',
                Accept => 'A',
                Clients => 'R',
                KeyDest => 'K',
                Gates => 'G',
                Physics => 'P',
                Fixtures => 'F',
                Trace => 'T',
                Stats => 'U',
                Send => 'S',
                Autosave => 'B',
            };
            write!(
                self.line,
                " {op}({},{})",
                hex(self.frame),
                hex(self.qc.into())
            )
            .unwrap();
            if op == self.disconnect {
                self.active = false;
            }
            if op == 'K' {
                result = (!self.menu).into();
            }
            if op == 'R' && self.toggle {
                self.paused = !self.paused;
            }
            if op == self.failure {
                if self.after == 0 {
                    result = 1;
                } else {
                    self.after -= 1;
                }
            }
        }
        panic!("scheduler did not terminate")
    }
    fn clock(
        &mut self,
        delta: f32,
        fixed: f32,
        scale: f32,
        rate: f32,
        cap: f32,
        demo: i32,
        sync: i32,
    ) -> String {
        let step = Host_PhysInterval(rate);
        let last = if self.dedicated {
            self.line = format!("h2ded sys_ticrate={}", hex(1. / f64::from(rate)));
            std::ptr::null_mut()
        } else {
            self.line = format!(
                "listen sv_physfps={} interval={}",
                hex(rate.into()),
                hex(step)
            );
            &mut self.last
        };
        let accepted = unsafe {
            Host_FilterTime(
                &mut self.now,
                last,
                &mut self.frame,
                delta,
                fixed,
                scale,
                cap,
                demo,
                sync,
            )
        };
        let mut cancelled = false;
        if accepted != 0 {
            let plan = if self.dedicated {
                Plan { ticks: 0, step: 0. }
            } else {
                let p = unsafe {
                    Host_PlanTicks(
                        &mut self.accum,
                        self.frame,
                        step,
                        (fixed > 0.).into(),
                        &mut self.predict,
                    )
                };
                write!(self.line, " ticks={} step={}", p.ticks, hex(p.step)).unwrap();
                p
            };
            cancelled = self.drive(plan);
        }
        if !self.dedicated {
            write!(
                self.line,
                " last={} accum={} predict={}",
                hex(self.last),
                hex(self.accum),
                hex(self.predict)
            )
            .unwrap();
        }
        write!(self.line," delta={} fixed={} scale={} accepted={accepted} now={} host={} qc={} active={} paused={} cancelled={}",hex(delta.into()),hex(fixed.into()),hex(scale.into()),hex(self.now),hex(self.frame),hex(self.qc.into()),self.active as u8,self.paused as u8,cancelled as u8).unwrap();
        std::mem::take(&mut self.line)
    }
}

#[test]
fn replay_c_fixtures() {
    let mut dict = Vec::new();
    let mut records = include_str!("fixtures/host_tick.txt").lines();
    let mut index = 0;
    let mut check = |line: String| {
        index += 1;
        let want = records
            .next()
            .unwrap()
            .split_ascii_whitespace()
            .map(|token| {
                if let Ok(id) = token.parse::<usize>() {
                    dict[id - 1]
                } else {
                    dict.push(token);
                    token
                }
            })
            .collect::<Vec<_>>()
            .join(" ");
        assert_eq!(line, want, "trace {index}");
    };
    for (dedicated, split) in [(false, false), (true, false), (false, true)] {
        let cases: &[(i32, i32, i32, i32, i32)] = if dedicated {
            &[
                (20, 1, 1, 0, 0),
                (20, 1, 0, 1, 0),
                (20, 2, 0, 0, 0),
                (20, 2, 0, 1, 0),
                (40, 2, 0, 1, 1),
            ]
        } else if split {
            &[
                (100, 1, 0, 0, 0),
                (20, 1, 1, 0, 0),
                (10, 1, 0, 0, 0),
                (10, 2, 1, 1, 0),
                (10, 2, 1, 0, 1),
                (12, 2, 0, 0, 0),
            ]
        } else {
            &[
                (72, 1, 0, 0, 0),
                (72, 1, 1, 0, 0),
                (72, 1, 0, 1, 0),
                (72, 2, 1, 0, 0),
                (72, 2, 1, 1, 0),
                (100, 2, 0, 0, 1),
            ]
        };
        for (i, &(hz, clients, menu, paused, toggle)) in
            [(10, 2, 0, 0, 0); 2].iter().chain(cases).enumerate()
        {
            let frame = 1. / f64::from(hz);
            let mut h = Host {
                dedicated,
                split,
                clients,
                menu: menu != 0,
                paused: paused != 0,
                toggle: toggle != 0,
                active: true,
                frame,
                qc: -1.,
                failure: match i {
                    0 => 'R',
                    1 => 'P',
                    _ => '\0',
                },
                line: format!(
                    "{hz}Hz clients={clients} menu={menu} paused={paused} toggle={toggle}:"
                ),
                ..Host::default()
            };
            let cancelled = h.drive(Plan {
                ticks: 1,
                step: frame,
            });
            assert_eq!(cancelled, i < 2);
            assert_eq!(
                h.frame,
                if cancelled && split {
                    f64::from(frame as f32)
                } else {
                    frame
                }
            );
            check(h.line);
        }
        let mut h = Host {
            dedicated,
            split,
            clients: 1,
            active: true,
            frame: -1.,
            qc: -1.,
            ..Host::default()
        };
        let rate = if dedicated { 20. } else { 72. };
        for (dt, demo, sync) in [(0.0002, 0, 1), (0.002, 0, 1), (0.002, 1, 1), (0.002, 0, 0)] {
            check(h.clock(dt, 0., 0., rate, 72., demo, sync));
        }
        for i in 0..120 {
            check(h.clock(
                1. / if i % 2 == 1 { 60. } else { 144. },
                0.,
                0.,
                rate,
                0.,
                0,
                1,
            ));
        }
        for (dt, fixed, scale) in [
            (0.5, 0., 3.),
            (0.01, 0.01, 0.25),
            (0.03, 0.25, 1.5),
            (0.05, 1.25, 0.),
        ] {
            check(h.clock(dt, fixed, scale, rate, 0., 0, 0));
        }
        h.active = false;
        check(h.clock(0.05, 0., 0., rate, 0., 0, 0));
        if dedicated {
            continue;
        }
        h.active = true;
        for (dt, hz) in [(0.1, 1.), (0.1, 999.), (0.025, 80.), (0.05, 59.94)] {
            check(h.clock(dt, 0., 0., hz, 0., 0, 0));
        }
        for op in ['D', 'B'] {
            h.disconnect = op;
            check(h.clock(0.05, 0., 0., rate, 0., 0, 0));
            h.active = true;
        }
        h.disconnect = '\0';
        let p = unsafe { Host_PlanTicks(&mut h.accum, 0., 1. / 72., 1, &mut h.predict) };
        check(format!(
            "sv_physfps={} zero ticks={} step={} accum={} predict={}",
            hex(72.),
            p.ticks,
            hex(p.step),
            hex(h.accum),
            hex(h.predict)
        ));
        for op in ['R', 'P'] {
            h.failure = op;
            h.after = 1;
            check(h.clock(0.05, 0.25, 0., rate, 0., 0, 0));
            h.failure = '\0';
            check(h.clock(0.05, 0., 0., rate, 0., 0, 0));
        }
    }
    assert_eq!(index, 432);
    assert!(records.next().is_none());
}

#[test]
fn tick_conservation() {
    for rate in 10..=250 {
        let interval = 1. / f64::from(rate);
        let (mut accum, mut remainder, mut elapsed, mut simulated) = (0., 0., 0., 0.);
        for i in 1..=240 {
            let dt = 1. / f64::from(30 + i % 120);
            let p = unsafe { Host_PlanTicks(&mut accum, dt, interval, 0, &mut remainder) };
            simulated += f64::from(p.ticks) * p.step;
            elapsed += dt;
            assert_eq!(p.step, interval);
            assert_eq!(accum, remainder);
            assert!((0.0..interval).contains(&accum));
            assert!((simulated + accum - elapsed).abs() < 1e-11);
        }
        for (dt, n) in [
            (0.001, 1),
            (0.01, 1),
            (0.1, 1),
            (0.2, 2),
            (0.25, 3),
            (0.3, 3),
            (1., 10),
            (50., 10),
            (1e12, 10),
        ] {
            let saved = accum;
            let p = unsafe { Host_PlanTicks(&mut accum, dt, interval, 1, &mut remainder) };
            assert_eq!((p.ticks, accum, remainder), (n, saved, 0.));
            assert_eq!(p.step, dt / f64::from(n));
        }
    }
}
