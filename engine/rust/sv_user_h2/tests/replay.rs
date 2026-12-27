// SPDX-License-Identifier: GPL-3.0-or-later
// The child links the shipping archive, including its own panic handler.
use std::{env, fs, process::Command};

fn run(driver: &str, args: &[&str]) -> String {
    let mut command = Command::new("timeout");
    command.arg("30").arg(format!("{}/{driver}", env!("OUT_DIR"))).args(args);
    let child = command.output().expect("launch production replay");
    assert!(child.status.success(), "{driver}: {}\n{}", child.status,
            String::from_utf8_lossy(&child.stderr));
    String::from_utf8(child.stdout).unwrap()
}

// Only replay.sh requests the timing gate. No clock values in the fixtures.
fn timing() {
    if let Some(path) = env::var_os("CPU_FILE") {
        let c: f64 = fs::read_to_string(path).unwrap().trim().parse().unwrap();
        let rust: f64 = run("default", &["--bench"]).trim().parse().unwrap();
        eprintln!("CPU C {c:.6}s Rust {rust:.6}s ({:.3}x)", rust / c);
        assert!(c > 0.0 && rust > 0.0 && rust <= 2.0 * c);
    }
}

#[test]
fn movement() {
    for (name, fixture) in [
        ("default", include_str!(concat!("fixtures/", env!("VARIANT"), "-default.txt"))),
        ("aot", include_str!(concat!("fixtures/", env!("VARIANT"), "-aot.txt"))),
    ] {
        let replay = run(name, &[]);
        let mut rows = replay.lines();
        let mut cases = 0;
        assert_eq!(fixture.lines().count(), 38 + 140);
        for (i, line) in fixture.lines().enumerate() {
            let (kind, width) = if i < 38 { ("edge", 1) } else { ("second", 72) };
            cases += width;
            let mut fields = line.split_ascii_whitespace();
            assert_eq!(fields.next(), Some(kind));
            assert_eq!(fields.next().unwrap().parse::<usize>().unwrap(), cases);
            let got = rows.next().unwrap();
            if got != line {
                panic!("fixture mismatch: {name}, case {cases}\n{got} != {line}");
            }
        }
        assert!(rows.next().is_none());
        eprintln!("{name}: {cases} exact movement and trace cases");
    }
    timing();
}

#[test]
fn noclip() {
    for name in ["default", "aot"] {
        let output = run(name, &["--noclip"]);
        let mut rows = output.lines();
        for alt in 0..=1 {
            for up in -400..=400 {
                let mut fields = rows.next().unwrap().split_ascii_whitespace();
                let [mode, input, x, y, z] = std::array::from_fn(|_| {
                    fields.next().unwrap().parse::<f32>().unwrap()
                });
                assert_eq!([mode, input], [alt as f32, up as f32]);
                assert_eq!([x, y], [0.0, 0.0]);
                let speed = ((1 + alt) * up).clamp(-640, 640) as f32;
                // Normalising a capped float vector can round by one ulp.
                assert!((z - speed).abs() <= 640.0 * f32::EPSILON, "{alt} {up}: {z}");
            }
        }
        assert!(rows.next().is_none());
    }
}
