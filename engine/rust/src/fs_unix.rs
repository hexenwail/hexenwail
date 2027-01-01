// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#[cfg(any(feature = "sys_unix", feature = "sys_files"))]
extern "C" {
    // The target adapter reads libc's struct stat, including Emscripten's
    // 64-bit time_t on a 32-bit target. Both outputs are optional.
    pub(crate) fn HW_UnixStat(path: crate::Text, size: *mut i64, modified: *mut i64) -> core::ffi::c_int;
}

#[cfg(any(feature = "sys_unix", feature = "quakefs"))]
pub(crate) mod dir {
    use crate::{Handle, Text};
    use core::ffi::{c_int, CStr};
    use core::ptr::{from_mut, null_mut};

    extern "C" {
        fn HW_UnixOpenDir(path: Text) -> Handle;
        fn HW_UnixReadDir(dir: Handle, error: *mut c_int) -> Text;
        fn HW_UnixCloseDir(dir: Handle);
    }

    pub(crate) struct Directory(Handle);

    impl Directory {
        pub(crate) fn open(path: &CStr) -> Option<Self> {
            // SAFETY: path is live and terminated for opendir.
            let dir = unsafe { HW_UnixOpenDir(path.as_ptr()) };
            (!dir.is_null()).then(|| Self(dir))
        }

        // Only the case cache asks the shim to clear and report errno at EOF.
        pub(crate) fn next(&mut self, error: Option<&mut c_int>) -> Option<&CStr> {
            // SAFETY: the exclusive borrow prevents concurrent reads or close;
            // the optional error slot is writable for the duration of the call.
            let name = unsafe { HW_UnixReadDir(self.0, error.map_or(null_mut(), from_mut)) };
            // SAFETY: d_name is terminated and valid until the next directory call.
            (!name.is_null()).then(|| unsafe { CStr::from_ptr(name) })
        }
    }

    impl Drop for Directory {
        fn drop(&mut self) {
            // SAFETY: open transferred a non-null handle, closed here exactly once.
            unsafe { HW_UnixCloseDir(self.0) }
        }
    }
}
