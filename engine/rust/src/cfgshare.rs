// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

// A mod above Portals keeps its own file but must never inherit an old
// portals/config.cfg. Timestamps are unreliable after IndexedDB restores.
fn portals(dir: &[u8]) -> bool {
    dir.eq_ignore_ascii_case(b"portals")
}

fn config(name: &[u8]) -> bool {
    name.eq_ignore_ascii_case(b"config.cfg")
}

fn inherited(path: &[u8]) -> bool {
    path.rsplit(|&c| c == b'/' || c == b'\\')
        .nth(1)
        .is_some_and(portals)
}

fn read_base(dir: &[u8], have_base: bool, stale: bool) -> bool {
    have_base && (portals(dir) || stale)
}

#[cfg(not(test))]
pub(crate) unsafe fn shared_config_path(
    name: *const core::ffi::c_char,
    write: bool,
    out: &mut [core::ffi::c_char],
) -> bool {
    use crate::fs_bases::{MAKEPATH_BASEDIR, MAKEPATH_USERBASE};
    use crate::quakefs::{
        file_from_pak, fs_gamedir_nopath, FS_LastFileSource, FS_MakePath_BUF, FS_OpenFile_Silent,
        FS_ENT_FILE,
    };
    use core::ffi::{c_char, CStr};
    use core::ptr::null_mut;
    extern "C" {
        fn Sys_FileType(path: *const c_char) -> i32;
        fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    }
    if !cfg!(feature = "net_loop_h2") || name.is_null() || !config(CStr::from_ptr(name).to_bytes())
    {
        return false;
    }
    let dir = CStr::from_ptr((&raw const fs_gamedir_nopath).cast()).to_bytes();
    if write && !portals(dir) {
        return false;
    }
    let mut path = [0; crate::quakestore::PATH_MAX];
    let mut error = 0;
    let file = c"data1/config.cfg".as_ptr();
    FS_MakePath_BUF(
        MAKEPATH_USERBASE,
        &mut error,
        path.as_mut_ptr(),
        path.len(),
        file,
    );
    if error != 0 {
        return false;
    }
    if !write {
        // The user copy wins; only then try the install directory. A fresh
        // install with neither must still run the ordinary searchpath lookup.
        if Sys_FileType(path.as_ptr()) & FS_ENT_FILE == 0 {
            FS_MakePath_BUF(
                MAKEPATH_BASEDIR,
                &mut error,
                path.as_mut_ptr(),
                path.len(),
                file,
            );
            if error != 0 || Sys_FileType(path.as_ptr()) & FS_ENT_FILE == 0 {
                return false;
            }
        }
        let own = if FS_OpenFile_Silent(name, null_mut(), null_mut()) >= 0 && file_from_pak == 0 {
            CStr::from_ptr(FS_LastFileSource())
        } else {
            c""
        };
        let stale = inherited(own.to_bytes());
        if !read_base(dir, true, stale) {
            return false;
        }
        if stale {
            CON_Printf(
                2,
                c"%s: reading %s, the base game's; %s is no longer used\n".as_ptr(),
                name,
                path.as_ptr(),
                own.as_ptr(),
            );
        }
    }
    crate::strlcpy::q_strlcpy(out.as_mut_ptr(), path.as_ptr(), out.len());
    true
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn exact_names_only() {
        for dir in ["portals", "PORTALS", "Portals"] {
            assert!(portals(dir.as_bytes()));
        }
        for dir in ["data1", "sot", "portalsx", "portal", ""] {
            assert!(!portals(dir.as_bytes()));
        }
        for name in ["config.cfg", "CONFIG.CFG"] {
            assert!(config(name.as_bytes()));
        }
        for name in [
            "autoexec.cfg",
            "default.cfg",
            "config.cfg.bak",
            "myconfig.cfg",
            "",
        ] {
            assert!(!config(name.as_bytes()));
        }
    }

    #[test]
    fn only_direct_parent_counts() {
        for path in [
            "/home/u/.hexen2/portals/config.cfg",
            "/opt/hexen2/Portals/config.cfg",
            r"C:\Games\Hexen2\portals\config.cfg",
            r"C:/Games/Hexen2\PORTALS/config.cfg",
            "portals/config.cfg",
        ] {
            assert!(inherited(path.as_bytes()), "{path}");
        }
        for path in [
            "data1/config.cfg",
            "mymod/config.cfg",
            "/home/u/portalsx/config.cfg",
            "/home/u/xportals/config.cfg",
            "/portals/sub/config.cfg",
            "config.cfg",
            "",
        ] {
            assert!(!inherited(path.as_bytes()), "{path}");
        }
    }

    #[test]
    fn installed_base_overrides_stale_inheritance_but_not_a_mod() {
        for source in [
            "/u/.hexen2/portals/config.cfg",
            "/opt/hexen2/portals/config.cfg",
            "/u/.hexen2/data1/config.cfg",
            "/u/.hexen2/mymod/config.cfg",
            "",
        ] {
            let path = source.as_bytes();
            for dir in ["portals", "Portals", "mymod", "data1"] {
                assert!(!read_base(dir.as_bytes(), false, inherited(path)));
                let expected = matches!(dir, "portals" | "Portals") || source.contains("/portals/");
                assert_eq!(
                    read_base(dir.as_bytes(), true, inherited(path)),
                    expected,
                    "{dir}: {source}"
                );
            }
        }
    }
}
