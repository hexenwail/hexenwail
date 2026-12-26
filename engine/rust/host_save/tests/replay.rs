// SPDX-License-Identifier: GPL-2.0-or-later
// Include in this module to construct the actual private cursor and snapshot
// fields, not copies of their layouts. Exercise the production ABI entry points.
include!("../../src/host_save.rs");

use std::ffi::CString;
use std::ptr::{null, null_mut};
use stream::{Host_GIPStep, Host_ReadSaveTitle, Host_SaveComment, Host_SaveInfo, Host_SaveStep};

const HOSTS: [(i32, &str); 2] = [(1, include_str!("listen.txt")), (0, include_str!("h2ded.txt"))];

extern "C" {
    fn tmpfile() -> *mut c_void;
    fn fclose(file: *mut c_void) -> c_int;
    fn fwrite(data: *const u8, size: usize, n: usize, file: *mut c_void) -> usize;
    fn fread(data: *mut u8, size: usize, n: usize, file: *mut c_void) -> usize;
    fn rewind(file: *mut c_void);
    fn ftell(file: *mut c_void) -> std::ffi::c_long;
}

struct File(*mut c_void);
impl File {
    fn new(bytes: &[u8]) -> Self {
        unsafe {
            let f = Self(tmpfile());
            assert!(!f.0.is_null());
            assert_eq!(fwrite(bytes.as_ptr(), 1, bytes.len(), f.0), bytes.len());
            rewind(f.0);
            f
        }
    }
    fn position(&self) -> usize {
        unsafe { ftell(self.0).try_into().unwrap() }
    }
    fn expect_written(&self, expected: &[u8]) {
        assert_eq!(self.position(), expected.len());
        let mut bytes = vec![0; expected.len()];
        unsafe {
            rewind(self.0);
            assert_eq!(fread(bytes.as_mut_ptr(), 1, bytes.len(), self.0), bytes.len());
        }
        assert_eq!(bytes, expected);
    }
}
impl Drop for File {
    fn drop(&mut self) {
        assert_eq!(unsafe { fclose(self.0) }, 0);
    }
}

fn saved<'a>(host: &'a str, path: &str) -> &'a str {
    let (_, record) = host.split_once(&format!("\nfile {path} ")).unwrap();
    let (size, body) = record.split_once('\n').unwrap();
    &body[..size.parse().unwrap()]
}

fn field<const N: usize>(text: &CStr) -> [c_char; N] {
    let mut bytes = [0; N];
    for (dst, &src) in bytes.iter_mut().zip(text.to_bytes_with_nul()) {
        *dst = src as c_char;
    }
    bytes
}

#[test]
fn slot_snapshots() {
    for (client, host) in HOSTS {
        let info = saved(host, "data/slot/info.dat");
        let mut comment = [0; 40];
        unsafe {
            Host_SaveComment(&mut comment, c"North Gate of the Vale".as_ptr(), c"2026-05-03 14:09:17".as_ptr());
        }
        let sd = Snapshot {
            version: 5,
            comment: comment.map(|b| b as c_char),
            spawn: std::array::from_fn(|i| (i as f32 - 7.0) / 12.0),
            skill: 2,
            map: field(c"keep"),
            time: if client == 1 { 512.0 } else { 512.000029 },
            clients: 3,
            modes: [0.0, 1.0, -1.0, 2.0, if client == 1 { 4.0 } else { 1.0 }],
            masks: [0x80000001, u32::MAX],
            artifact: 7,
            destination: field(c"data/slot"),
            userdir: field(c"data"),
        };
        let f = File::new(&[]);
        unsafe { Host_SaveInfo(f.0, &sd, client) };
        f.expect_written(info.as_bytes());
        let title_file = File::new(info.as_bytes());
        let mut title = [0xa5; 42];
        let mut scratch = [0; 80];
        unsafe {
            assert_eq!(Host_ReadSaveTitle(title_file.0, title.as_mut_ptr().add(1), scratch.as_mut_ptr()), 1);
        }
        assert_eq!(&title[1..41], b"North Gate of the Va 2026-05-03 14:09  \0");
        assert_eq!((title[0], title[41]), (0xa5, 0xa5));
    }
}

fn slot_step(slot: &mut Slot, f: &File) -> Action {
    unsafe { Host_SaveStep(slot, f.0, null()) }
}

#[test]
fn legacy_slot_prefixes() {
    // A save can stop after any field. Only a complete spawn list, skill and
    // map are mandatory. Unassigned masks and selection belong to the session.
    for (client, host) in HOSTS {
        let info = saved(host, "data/slot/info.dat");
        let lines: Vec<_> = info.lines().collect();
        assert_eq!(lines.len(), 29 + client as usize);
        for end in 0..=lines.len() {
            let mut fields = lines[..end].to_vec();
            if end > 0 { fields[0] = "0x5"; }
            if end > 18 { fields[18] = "1.999"; }
            if end > 21 { fields[21] = "99"; }
            let f = File::new(fields.join("\r\n").as_bytes());
            // Zero denotes Begin/Save and valid zero/null scalars in these C PODs.
            let mut slot: Slot = unsafe { std::mem::zeroed() };
            slot.kind = Kind::Load;
            slot.action = Action::OpenRead;
            slot.client = client;
            slot.answer = 1;
            slot.limit = 3;
            slot.masks = [13, 17];
            let action = slot_step(&mut slot, &f);
            if end == 0 { assert!(matches!(action, Action::BadVersion)); continue; }
            if end <= 18 { assert!(matches!(action, Action::Truncated)); continue; }
            assert!(matches!(action, Action::SetSkill));
            assert_eq!(slot.number, 2);
            for name in [c"deathmatch", c"coop", c"teamplay", c"randomclass"] {
                assert!(matches!(slot_step(&mut slot, &f), Action::Reset));
                assert_eq!(unsafe { CStr::from_ptr(slot.cvar) }, name);
            }
            if end == 19 { assert!(matches!(slot_step(&mut slot, &f), Action::Truncated)); continue; }
            if end > 21 {
                assert!(matches!(slot_step(&mut slot, &f), Action::SetClients));
                assert_eq!(slot.number, 3);
            }
            for (i, name, value) in [(22, c"deathmatch", 0.0), (23, c"coop", 1.0),
                                     (25, c"randomclass", 2.0), (26, c"_cl_playerclass", 4.0)] {
                if end <= i || (i == 26 && client == 0) { continue; }
                assert!(matches!(slot_step(&mut slot, &f), Action::SetMode));
                assert_eq!(unsafe { CStr::from_ptr(slot.cvar) }, name);
                assert_eq!(slot.value, value);
            }
            assert!(matches!(slot_step(&mut slot, &f), Action::Masks));
            assert_eq!(slot.map, field(c"keep"));
            assert_eq!(slot.masks, [if end > 27 { 0x80000001 } else { 13 }, if end > 28 { u32::MAX } else { 17 }]);
            if end > 29 {
                assert!(matches!(slot_step(&mut slot, &f), Action::Artifact));
                assert_eq!(slot.number, 7);
            }
            assert!(matches!(slot_step(&mut slot, &f), Action::Close));
        }
    }
}

#[test]
fn hub_stream_boundaries() {
    for (client, host) in HOSTS {
        let map = saved(host, "data/slot/keep.gip");
        let (header, _) = map.split_once("Effects:").unwrap();
        let mut styles = [null(); 256];
        styles[0] = c"bob".as_ptr();
        styles[255] = c"abc".as_ptr();
        let mut comment = field::<40>(c"North_Gate_of_the_Va_2026-05-03_14:09__");
        let mut gip: Gip = unsafe { std::mem::zeroed() };
        gip.client = client;
        gip.phase = Phase::OpenWrite;
        gip.answer = 1;
        gip.skill = 3.0;
        gip.time = 512.000029;
        let out = File::new(&[]);
        let mut step = || unsafe {
            Host_GIPStep(&mut gip, out.0, comment.as_mut_ptr(), c"keep".as_ptr(), styles.as_ptr())
        };
        assert!(matches!(step(), Phase::Header));
        assert!(matches!(step(), Phase::SaveEffects));
        out.expect_written(header.as_bytes());

        for path in ["data/slot/keep.gip", "hub-clients", "override-clients"] {
            let body = saved(host, path);
            let (pages, tail) = body.split_once("Pages: ").unwrap();
            let count: usize = tail.lines().next().unwrap().parse().unwrap();
            let pos = pages.len() + 7 + tail.split_inclusive('\n').take(count + 1).map(str::len).sum::<usize>();
            let blocks = &body[pos..];
            let f = File::new(blocks.as_bytes());
            let mut buffer = [0xa5u8; 32770];
            let mut len = 0;
            for entry in blocks.split_inclusive('}') {
                if entry.trim().is_empty() { break; }
                let (number, block) = entry.trim_start().split_once('\n').unwrap();
                gip.phase = Phase::LoadPages;
                let mut next = || unsafe {
                    Host_GIPStep(&mut gip, f.0, buffer.as_mut_ptr().add(1).cast(), null(), null())
                };
                if client == 1 { assert!(matches!(next(), Phase::ResetDropped)); }
                assert!(matches!(next(), Phase::Token));
                assert_eq!(gip.number, number.parse::<i32>().unwrap());
                assert_eq!(&buffer[1..=block.len()], block.as_bytes());
                assert_eq!(buffer[1 + block.len()], 0);
                len += entry.len();
                assert_eq!(f.position(), len);
            }
            assert!(len > 0 && blocks[len..].trim().is_empty());
            assert_eq!((buffer[0], buffer[32769]), (0xa5, 0xa5));
        }
    }
}

#[test]
fn vm_block_limits() {
    // The stream stops at the first closing brace, zero or EOF. The VM, not
    // the stream reader, decides whether the opening token is a brace.
    for n in [0, 1, 1023, 32765, 32766, 32767, 32768] {
        for suffix in ["}next", "\0next", ""] {
            let input = format!("0x3\r\n{}{suffix}", "x".repeat(n));
            let f = File::new(input.as_bytes());
            let mut g: Gip = unsafe { std::mem::zeroed() };
            g.phase = Phase::LoadPages;
            let mut buf = [0xa5u8; 32770];
            let phase = unsafe { Host_GIPStep(&mut g, f.0, buf.as_mut_ptr().add(1).cast(), null(), null()) };
            assert_eq!(g.number, 3);
            let size = n + usize::from(suffix.starts_with('}'));
            if size >= 32767 {
                assert!(matches!(phase, Phase::BlockOverflow));
                assert_eq!(f.position(), 5 + 32767);
            } else {
                assert!(matches!(phase, Phase::Token));
                assert_eq!(f.position(), 5 + n + usize::from(!suffix.is_empty()));
                assert_eq!(&buf[1..1 + size], &input.as_bytes()[5..5 + size]);
                assert_eq!(buf[1 + size], 0);
                g.answer = if size == 0 { 0 } else { -1 };
                let verdict = unsafe { Host_GIPStep(&mut g, f.0, null_mut(), null(), null()) };
                if size == 0 { assert!(matches!(verdict, Phase::Close)); }
                else { assert!(matches!(verdict, Phase::BadBrace)); }
            }
            assert_eq!((buf[0], buf[32769]), (0xa5, 0xa5));
        }
    }
}

#[test]
fn menu_title_and_comment_widths() {
    for length in 0..=84 {
        let text: String = "Go North ".chars().cycle().take(length).collect();
        let level = CString::new(text.as_bytes()).unwrap();
        let mut comment = [0xa5; 42];
        unsafe {
            Host_SaveComment(comment.as_mut_ptr().add(1).cast(), level.as_ptr(), c"2026-05-03 14:09:17".as_ptr());
        }
        let expected = format!("{text:20.20} 2026-05-03 14:09  \0").replace(' ', "_");
        assert_eq!(&comment[1..41], expected.as_bytes());
        assert_eq!((comment[0], comment[41]), (0xa5, 0xa5));
        assert_eq!(level.as_bytes(), text.as_bytes());
        let f = File::new(format!("5\n{}\n!", text.replace(' ', "_")).as_bytes());
        let mut scratch = [0u8; 82];
        let mut title = [0xa5u8; 42];
        unsafe {
            assert_eq!(Host_ReadSaveTitle(f.0, title.as_mut_ptr().add(1), scratch.as_mut_ptr().add(1).cast()), 1);
        }
        let want = if length == 0 { "!" } else { &text[..length.min(39)] };
        assert_eq!(&title[1..=want.len()], want.as_bytes());
        assert_eq!(title[1 + want.len()], 0);
        assert_eq!((title[0], title[41]), (0xa5, 0xa5));
        assert_eq!(f.position(), if length == 0 { 4 } else if length > 79 { 81 } else { 3 + length });
    }
}

#[test]
fn slot_admission_and_web_commit() {
    let f = File::new(&[]);
    for (client, host) in HOSTS {
        let mut slot: Slot = unsafe { std::mem::zeroed() };
        slot.client = client;
        slot.limit = 1;
        for name in [c".slot", c"slot..1", c"slot/../other"] {
            slot.name = name.as_ptr();
            slot.action = Action::GetName;
            assert!(matches!(slot_step(&mut slot, &f), Action::Invalid));
        }
        slot.name = c"slot".as_ptr();
        slot.action = Action::GetName;
        assert!(matches!(slot_step(&mut slot, &f), Action::Health));
        slot.answer = 1;
        assert!(matches!(slot_step(&mut slot, &f), Action::Dead));
        slot.action = Action::Health;
        slot.value = 1.0;
        if client == 1 {
            assert!(matches!(slot_step(&mut slot, &f), Action::Saving));
            assert!(matches!(slot_step(&mut slot, &f), Action::Wait));
        }
        assert!(matches!(slot_step(&mut slot, &f), Action::SaveLevel));
        if client == 0 { continue; }
        // The synchronous submitter translates these statuses to distinct
        // warnings; path overflow alone returns without console output.
        for (action, answer, code, warning) in [
            (Action::CopyOut, 1, 1, Some("Warning: save copy failed.")),
            (Action::InfoPath, 1, 2, None),
            (Action::OpenWrite, 0, 3, Some("Warning: could not write info.dat.")),
            (Action::Write, 1, 4, Some("Warning: save write error.")),
        ] {
            slot.kind = Kind::Commit;
            slot.action = action;
            slot.answer = answer;
            assert!(matches!(slot_step(&mut slot, &f), Action::Failed));
            assert_eq!(slot.number, code);
            if let Some(warning) = warning { assert!(host.contains(warning)); }
        }
    }
}

fn gip_step(g: &mut Gip, f: &File) -> Phase {
    // Model can advance directly to the next block if no correction is needed.
    let mut block = std::mem::MaybeUninit::<[c_char; 32768]>::uninit();
    unsafe { Host_GIPStep(g, f.0, block.as_mut_ptr().cast(), null(), null()) }
}

#[test]
fn hub_client_selection() {
    for (client, host) in HOSTS {
        for (path, skip_first) in [("hub-clients", false), ("override-clients", true)] {
            let mut g: Gip = unsafe { std::mem::zeroed() };
            g.phase = Phase::BeginEdicts;
            g.mode = 1;
            g.client = client;
            g.index = 1;
            g.limit = 4;
            let out = File::new(&[]);
            let active = [true, false, true];
            let mut cursor = 0;
            let mut phase = gip_step(&mut g, &out);
            for ent in 1..4 {
                assert!(matches!(phase, Phase::Inspect));
                assert_eq!(g.index, ent);
                g.answer = i32::from(skip_first && ent == 1);
                g.free = i32::from(!active[cursor]);
                phase = gip_step(&mut g, &out);
                if matches!(phase, Phase::WriteEdict) { phase = gip_step(&mut g, &out); }
                if matches!(phase, Phase::Advance) {
                    cursor += 1;
                    phase = gip_step(&mut g, &out);
                }
            }
            assert!(matches!(phase, Phase::Finish));
            assert_eq!(cursor, 3 - usize::from(skip_first));
            let mut expected = String::new();
            for line in saved(host, path).lines().skip(1) {
                if line.parse::<u32>().is_ok() {
                    expected.push_str(line);
                    expected.push('\n');
                }
            }
            out.expect_written(expected.as_bytes());
        }
    }
}

#[test]
fn hub_resume_modes() {
    for (client, _) in HOSTS {
        for mode in 0..=3 {
            let mut g: Gip = unsafe { std::mem::zeroed() };
            let f = File::new(&[]);
            g.client = client;
            g.mode = mode;
            g.phase = Phase::OpenRead;
            let missing = gip_step(&mut g, &f);
            if mode == 2 { assert!(matches!(missing, Phase::Missing)); }
            else { assert!(matches!(missing, Phase::Failed)); }
            g.phase = Phase::ParseEdict;
            g.number = 1;
            g.limit = 2;
            if mode != 0 { assert!(matches!(gip_step(&mut g, &f), Phase::Restored)); }
            assert!(matches!(gip_step(&mut g, &f), Phase::Link));
            g.model = 7;
            g.value = 15.0;
            assert!(matches!(gip_step(&mut g, &f), Phase::Model));
            g.answer = 9;
            assert!(matches!(gip_step(&mut g, &f), Phase::Correct));
            assert_eq!(g.corrected, 1);
            if mode != 0 && mode != 3 { continue; }
            g.phase = Phase::LoadClients;
            g.answer = 0;
            g.time = 512.0;
            g.old_time = 12.125;
            assert!(matches!(gip_step(&mut g, &f), Phase::StartClients));
            assert_eq!(g.value, if mode == 3 { 0.0 } else { 499.875 });
            g.phase = Phase::Execute;
            g.index = 2;
            g.limit = 3;
            if client == 1 {
                assert!(matches!(gip_step(&mut g, &f), Phase::Inventory));
            } else {
                assert!(matches!(gip_step(&mut g, &f), Phase::Page));
                // Page 0 belongs to another player. The first free one wins.
                assert!(matches!(gip_step(&mut g, &f), Phase::Page));
                g.free = 1;
                assert!(matches!(gip_step(&mut g, &f), Phase::Claim));
                assert_eq!(g.number, 1);
            }
        }
    }
}
