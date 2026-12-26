// SPDX-License-Identifier: GPL-3.0-or-later
// Fresh globals per scenario. Never compare an aborted child or empty trace.
pub fn capture(cases: &[&str]) -> Vec<u8> {
    let mut capture = Vec::new();
    for &case in cases {
        let child = std::process::Command::new(std::env::current_exe().unwrap())
            .env("HW_NETWORK_CASE", case)
            .output()
            .unwrap();
        assert!(
            child.status.success(),
            "{case}: {} {}",
            child.status,
            String::from_utf8_lossy(&child.stderr)
        );
        assert!(child
            .stdout
            .starts_with(format!("case {case}\n").as_bytes()));
        capture.extend(child.stdout);
    }
    capture
}
#[cfg(not(feature = "c-oracle"))]
pub fn compare(capture: &[u8], oracle: &str) {
    let text = std::str::from_utf8(capture).unwrap();
    assert_eq!(text.lines().count(), oracle.lines().count());
    for (i, (got, want)) in text.lines().zip(oracle.lines()).enumerate() {
        assert_eq!(got, want, "line {}", i + 1);
    }
}
