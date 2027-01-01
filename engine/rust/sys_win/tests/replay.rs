// SPDX-License-Identifier: GPL-2.0-or-later
// Compile the shipping implementation and its actual C layouts, not a model.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
#[path = "../../src/cvar.rs"]
pub mod cvar;
#[path = "../../src/sys_start.rs"]
mod sys_start;
#[path = "../../src/sys_win.rs"]
pub mod sys_win;
#[path = "../../src/win_path.rs"]
mod win_path;
const CLIENT: bool = !cfg!(any(feature = "hwsv_target", feature = "h2ded_target"));
#[path = "../../src/host_args.rs"]
mod host_args;
#[path = "../../src/zone.rs"]
pub mod zone;

use std::collections::HashSet;
use std::ffi::{c_char, CString};
use std::fmt::Write;
use std::process::Command;
use std::ptr::null_mut;

extern "C" {
    fn run_process(name: *const c_char) -> !;
}

fn escape(bytes: &[u8]) -> String {
    let mut text = String::with_capacity(bytes.len());
    for &byte in bytes {
        match byte {
            b'\\' => text.push_str("\\\\"),
            b'\n' => text.push_str("\\n"),
            b' '..=b'~' => text.push(byte as char),
            _ => write!(text, "\\x{byte:02x}").unwrap(),
        }
    }
    text
}

#[test]
fn process_traces() {
    // One process per invocation: no reused statics, intercepted exits or
    // simulated atexit callbacks. The native adapter routes C stdout to stderr.
    const CHILD: &str = "SYS_WIN_REPLAY_CASE";
    if let Ok(name) = std::env::var(CHILD) {
        let name = CString::new(name).unwrap();
        unsafe { run_process(name.as_ptr()) }
    }
    let (records, count, failures) = if cfg!(feature = "h2ded_target") {
        (include_str!("fixtures/h2ded.txt"), 25, 9)
    } else if cfg!(feature = "hwsv_target") {
        (include_str!("fixtures/hwsv.txt"), 24, 9)
    } else {
        (include_str!("fixtures/client.txt"), 31, 13)
    };
    let exe = std::env::current_exe().unwrap();
    let mut seen = HashSet::new();
    let mut failed = 0;
    for line in records.lines() {
        let (name, rest) = line.split_once(' ').unwrap();
        let (status, expected) = rest.split_once(' ').unwrap();
        let scenario = match name {
            "input-signed" if c_char::MIN == 0 => continue,
            "input-unsigned" if c_char::MIN != 0 => continue,
            "input-signed" | "input-unsigned" => "input",
            other => other,
        };
        assert!(seen.insert(scenario), "duplicate {name}");
        let output = Command::new(&exe)
            .args(["--exact", "process_traces", "--nocapture"])
            .env(CHILD, scenario)
            .output()
            .unwrap();
        let code = status.parse::<i32>().unwrap();
        assert_eq!(output.status.code(), Some(code), "{name}: {}", escape(&output.stderr));
        assert_eq!(escape(&output.stderr), expected, "{name}");
        failed += usize::from(code == 1);
    }
    assert_eq!(seen.len(), count);
    assert_eq!(failed, failures);
}

#[test]
fn argv_packing() {
    // Independent size/content model from the UTF-8 strings, including empty
    // arguments, spaces, the two-byte UTF-8 boundary and an exact final NUL.
    let args = ["relative.exe", "", "D:\\Jeux é", "\u{7f}\u{80}\u{7ff}", "two words"];
    let wide = args.map(|s| s.encode_utf16().chain([0]).collect::<Vec<_>>());
    let pointers = wide.each_ref().map(|s| s.as_ptr());
    let mut bytes = Vec::new();
    let mut offsets = vec![0];
    for arg in args {
        bytes.extend_from_slice(arg.as_bytes());
        bytes.push(0);
        offsets.push(bytes.len());
    }
    for count in -1..=args.len() as i32 {
        for limit in -1..=args.len() as i32 + 1 {
            let n = count.min(limit).max(0) as usize;
            let need = offsets[n];
            assert_eq!(unsafe { sys_win::Sys_ArgvUTF8Size(count, pointers.as_ptr(), limit) }, need);
            for cap in 0..=need + 2 {
                let mut storage = [0xa5u8; 64];
                let sentinel = storage.as_mut_ptr().cast::<c_char>();
                let buf = sentinel.wrapping_add(1);
                let mut argv = [sentinel; 8];
                let result = unsafe {
                    sys_win::Sys_ArgvToUTF8(count, pointers.as_ptr(), limit, argv[1..].as_mut_ptr(), buf, cap)
                };
                let full = offsets[1..=n].iter().take_while(|&&end| end <= cap).count();
                assert_eq!(result, if full == n { n as i32 } else { -1 });
                assert_eq!(argv[0], sentinel);
                for i in 0..full {
                    assert_eq!(argv[i + 1], buf.wrapping_add(offsets[i]));
                }
                assert_eq!(&storage[1..1 + offsets[full]], &bytes[..offsets[full]]);
                assert_eq!(storage[0], 0xa5);
                assert!(storage[1 + cap.min(need)..].iter().all(|&b| b == 0xa5));
                if full == n {
                    assert_eq!(argv[n + 1], null_mut());
                }
                assert!(argv[1 + full + usize::from(full == n)..].iter().all(|&p| p == sentinel));
            }
        }
    }
    assert_eq!(pointers, wide.each_ref().map(|s| s.as_ptr()));
    for (arg, units) in args.iter().zip(wide) {
        assert!(units.into_iter().eq(arg.encode_utf16().chain([0])));
    }
}
