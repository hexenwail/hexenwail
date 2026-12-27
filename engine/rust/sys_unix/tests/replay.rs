// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use std::collections::{BTreeMap, HashSet};
use std::fs::{self, File};
use std::os::unix::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::{self, Command};
use std::sync::atomic::{AtomicUsize, Ordering};

#[cfg(not(feature = "wasm"))]
const RECORDS: &str = include_str!("fixtures/native.txt");
#[cfg(feature = "wasm")]
const RECORDS: &str = include_str!("fixtures/wasm.txt");

struct Sandbox(PathBuf);

impl Sandbox {
    fn new() -> Self {
        static NEXT: AtomicUsize = AtomicUsize::new(0);
        let path = std::env::temp_dir().canonicalize().unwrap().join(format!(
            "unix-{}-{}", process::id(), NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        fs::create_dir(&path).unwrap();
        Self(path)
    }

    fn run(&self, target: &str, scenario: &str, args: &[&str], status: i32) -> Vec<u8> {
        let out = Path::new(env!("OUT_DIR"));
        let mut command = if target == "wasm" {
            let mut node = Command::new("node");
            node.arg(out.join("wasm.js")).arg(scenario);
            node
        } else {
            let mut native = Command::new(out.join(target));
            native.arg0("hexenwail")
                .env("UNIX_SCENARIO", scenario)
                .env("HOME", self.0.join("profile"))
                .env("XDG_DATA_HOME", self.0.join("profile/xdg"));
            native
        };
        if scenario == "properties" {
            command.stdin(File::open(self.0.join("stdin")).unwrap());
        }
        // One shared file description, like the recorder's >trace 2>&1. Separate
        // pipes lose ordering between logs, fatal output and atexit callbacks.
        let trace = self.0.join("trace");
        let file = File::create(&trace).unwrap();
        let result = command.args(args).current_dir(&self.0)
            .env("LC_ALL", "C").env("TZ", "UTC")
            .stdout(file.try_clone().unwrap()).stderr(file)
            .status().unwrap();
        let bytes = fs::read(trace).unwrap();
        assert_eq!(result.code(), Some(status), "{target} {scenario}: {result}\n{}",
                   String::from_utf8_lossy(&bytes));
        bytes
    }
}

impl Drop for Sandbox {
    fn drop(&mut self) {
        fs::remove_dir_all(&self.0).unwrap();
    }
}

fn userdir(scenario: &str) -> &'static str {
    if cfg!(target_os = "macos") {
        "Library/Application Support/Hexen2"
    } else {
        match scenario {
            "legacy" => ".hexen2",
            "relative" => ".local/share/hexen2",
            _ => "xdg/hexen2",
        }
    }
}

#[test]
fn foreground() {
    let mut counts = BTreeMap::new();
    let mut seen = HashSet::new();
    let long = "0".repeat(4100);
    let limit = if cfg!(any(target_os = "macos", target_os = "freebsd", target_os = "netbsd",
                            target_os = "openbsd", target_os = "dragonfly")) { 1024 } else { 4096 } - 50;
    for record in RECORDS.strip_prefix("@@").unwrap().split("@@") {
        let (header, expected) = record.split_once('\n').unwrap();
        assert!(seen.insert(header), "duplicate {header}");
        let mut fields = header.split('|');
        let target = fields.next().unwrap();
        let scenario = fields.next().unwrap();
        let status: i32 = fields.next().unwrap().parse().unwrap();
        let args: Vec<_> = fields.map(|s| if s == "<long>" { long.as_str() } else { s }).collect();
        counts.entry(target).or_insert([0, 0])[status as usize] += 1;
        let dir = Sandbox::new();
        let actual = dir.run(target, scenario, &args, status);
        let user = dir.0.join("profile").join(userdir(scenario));
        if expected.contains("<userdir>") {
            assert!(user.is_dir(), "{header} did not create {}", user.display());
        }
        if scenario == "explicit" {
            assert!(dir.0.join(args[1]).is_dir(), "{header}");
        }
        let expected = expected.replace("<limit>", &limit.to_string())
            .replace("<userdir>", user.to_str().unwrap())
            .replace("<cwd>", dir.0.to_str().unwrap());
        let raw = expected.split_once("<89>").map(|(before, after)| {
            [before.as_bytes(), &[0x89], after.as_bytes()].concat()
        });
        assert!(actual == raw.as_deref().unwrap_or(expected.as_bytes()),
                "{header}\nexpected:\n{expected}\nactual:\n{}", String::from_utf8_lossy(&actual));
    }
    #[cfg(not(feature = "wasm"))]
    assert_eq!(counts, BTreeMap::from([
        ("client", [14, 10]), ("web", [11, 5]), ("h2ded", [14, 10]), ("hwsv", [17, 10]),
    ]));
    #[cfg(feature = "wasm")]
    assert_eq!(counts, BTreeMap::from([("wasm", [2, 1])]));
}

#[test]
#[cfg(not(feature = "wasm"))]
fn stdin_and_short_reads() {
    use std::fmt::Write;
    // Every valid length, erase at zero, edit, mixed line endings. Only the
    // world server keeps a separator, even when the input separator was CR.
    let mut input = String::new();
    let mut plain = String::new();
    let mut world = String::new();
    let mut text = String::new();
    for len in 0..=255 {
        let end = if len % 2 == 0 { '\r' } else { '\n' };
        write!(input, "\x08ab\x08\x08{text}{end}").unwrap();
        writeln!(plain, "input[{len}] {text}|").unwrap();
        writeln!(world, "input[{}] {text}\n|", len + 1).unwrap();
        text.push((b'a' + (len % 26) as u8) as char);
    }
    for target in ["client", "web", "h2ded", "hwsv"] {
        let dir = Sandbox::new();
        fs::write(dir.0.join("stdin"), &input).unwrap();
        // Stat a nonempty file, then open a shorter one at the host boundary.
        fs::write(dir.0.join("short"), [1; 17]).unwrap();
        fs::write(dir.0.join("empty"), []).unwrap();
        let trace = String::from_utf8(dir.run(target, "properties", &["-heapsize", "128"], 0)).unwrap();
        let (_, lines) = trace.split_once("short read 1\n").expect("short read must fail");
        assert!(lines.starts_with(if target == "hwsv" { &world } else { &plain }), "{target}");
        assert_eq!(fs::metadata(dir.0.join("short-copy")).unwrap().len(), 0);
        assert_eq!(fs::read(dir.0.join("short")).unwrap(), [1; 17]);
    }
}
