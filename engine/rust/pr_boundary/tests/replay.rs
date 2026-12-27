// SPDX-License-Identifier: GPL-2.0-or-later
use std::{
    env, fs,
    path::PathBuf,
    process::{Command, Stdio},
};

// The engine writes fatal text to both streams; keep their common file
// description, so writes retain the same ordering as the native console.
fn trace(dir: &std::path::Path, target: &str, case: &str) -> (i32, String) {
    let file = dir.join("trace");
    let out = fs::File::create(&file).unwrap();
    let status = Command::new(dir.join(target))
        .arg(case)
        .stdout(Stdio::from(out.try_clone().unwrap()))
        .stderr(Stdio::from(out))
        .status()
        .unwrap();
    (
        status.code().expect("host crashed"),
        fs::read_to_string(file).unwrap(),
    )
}

#[test]
fn host_dispositions() {
    let dir = PathBuf::from(env::var_os("VM_BIN").unwrap());
    for (target, records, count) in [
        ("listen", include_str!("fixtures/listen.txt"), 14),
        ("h2ded", include_str!("fixtures/h2ded.txt"), 12),
        ("hwsv", include_str!("fixtures/hwsv.txt"), 11),
    ] {
        let list = fs::read_to_string(dir.join(format!("{target}.cases"))).unwrap();
        let mut actual = String::new();
        assert_eq!(list.lines().count(), count);
        for case in list.lines() {
            let (code, log) = trace(&dir, target, case);
            let success = matches!(case, "resume" | "image") || case.ends_with("-ok");
            assert_eq!(
                code,
                if success || target == "listen" { 0 } else { 77 },
                "{target} {case}: {log}"
            );
            let mut events = log.lines().filter(|s| s.get(1..8) == Some(" image="));
            assert!(events.next().unwrap().starts_with("W image=101 "));
            let mut resumed = false;
            let mut fault = false;
            let mut terminal = false;
            for event in events {
                assert!(!terminal, "event after disposition: {event}");
                match event.as_bytes()[0] {
                    b'R' => {
                        assert!(
                            !fault
                                && !resumed
                                && event.starts_with("R image=101 fn=1 ")
                                && event.contains("stack=1/1 slot=11 ")
                        );
                        resumed = true;
                    }
                    b'H' => {
                        assert!(!resumed && !fault);
                        fault = true;
                    }
                    b'D' => {
                        assert!(resumed && event.contains("stack=0/0 slot=-11 ret=11 "));
                        terminal = true;
                    }
                    b'X' | b'J' => {
                        assert!(fault);
                        terminal = true;
                    }
                    _ => {}
                }
            }
            assert!(terminal && resumed == success, "{target} {case}: {log}");
            actual.push_str(&format!("case {case} {code}\n"));
            actual.push_str(&log);
        }
        assert_eq!(actual, records, "{target}");
    }
}
