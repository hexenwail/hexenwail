// SPDX-License-Identifier: GPL-3.0-or-later
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

// Compile the production module directly, including its private predicates.
#[path = "../../src/platform_loader.rs"]
mod loader;

mod replay {
    use super::loader::{bare_name, desktop_43};
    use core::{ffi::{c_char, c_int, CStr}, ptr::null};
    use std::{cell::RefCell, ffi::CString};

    extern "C" {
        fn loader_gl_cases() -> c_int;
        #[cfg(feature = "platform_vulkan")]
        fn loader_vk_cases() -> c_int;
    }

    thread_local! {
        static RECORDS: RefCell<String> = const { RefCell::new(String::new()) };
    }

    /// # Safety
    /// `line` points to a live, terminated trace record.
    #[no_mangle]
    unsafe extern "C" fn loader_record(line: *const c_char) {
        // SAFETY: the fixture keeps the complete record live until return.
        let line = unsafe { CStr::from_ptr(line) }.to_str().unwrap();
        RECORDS.with_borrow_mut(|text| {
            text.push_str(line);
            text.push('\n');
        });
    }

    fn compare(expected: impl Iterator<Item = &'static str>, counts: &[(&str, usize)]) {
        let text = RECORDS.take();
        let mut actual = text.lines();
        for (i, line) in expected.enumerate() {
            assert_eq!(actual.next(), Some(line), "record {}", i + 1);
        }
        assert_eq!(actual.next(), None);
        for &(kind, count) in counts {
            assert_eq!(text.lines().filter(|s| s.starts_with(kind)).count(), count, "{kind}");
        }
    }

    #[test]
    fn gl() {
        assert_eq!(unsafe { loader_gl_cases() }, 0);
        let gpu = cfg!(feature = "platform_vulkan");
        let lines = include_str!("fixtures/platform_vulkan.txt").lines();
        compare(lines.filter(|s| gpu || !s.starts_with("probe ")), &[
            ("open ", 9), ("core ", 82), ("restart ", 1), ("optional ", 91),
            ("probe ", if gpu { 8 } else { 0 }),
        ]);
    }

    #[cfg(feature = "platform_vulkan")]
    #[test]
    fn vulkan() {
        assert_eq!(unsafe { loader_vk_cases() }, 0);
        compare(include_str!("fixtures/vk.txt").lines(), &[("vk ", 28)]);
    }

    #[test]
    fn version_threshold() {
        for major in -1..=7 {
            for minor in -1..=15 {
                let supported = major > 4 || (major == 4 && minor >= 3);
                for text in [format!("{major}.{minor}"), format!("\t{major:+}.{minor:03}.2 vendor")] {
                    let version = CString::new(text).unwrap();
                    assert_eq!(unsafe { desktop_43(version.as_ptr()) }, Some(supported), "{version:?}");
                }
            }
        }
        for text in [c"", c"4.", c"4 .3", c"GL 4.3", c"4.-"] {
            assert_eq!(unsafe { desktop_43(text.as_ptr()) }, None);
        }
        assert_eq!(unsafe { desktop_43(null()) }, None);
    }

    #[test]
    fn explicit_paths() {
        // A path component or drive prefix must never trigger a basedir retry.
        for prefix in ["", "dir/", "./", "../", "/", "C:", "C:\\", "dir\\"] {
            for leaf in ["libGL.so", "sub/gl.dll", "driver:1", "lib\\GL"] {
                let name = format!("{prefix}{leaf}");
                let component = std::path::Path::new(&name).file_name().unwrap();
                assert_eq!(bare_name(name.as_bytes()), component == name.as_str(), "{name}");
            }
        }
    }
}
