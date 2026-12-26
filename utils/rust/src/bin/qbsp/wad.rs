// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::map::Map;
use super::Result;
use hexen_tools::open_error;
use std::collections::HashMap;
use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::Path;

const READ_FAILURE: &str = "File read failure";

struct Lump {
    file: usize,
    offset: u32,
    size: usize,
}

#[derive(Default)]
struct Wads {
    files: Vec<File>,
    lumps: HashMap<[u8; 16], Lump>,
}

fn name_key(name: &[u8]) -> [u8; 16] {
    let mut key = [0; 16];
    for (out, &c) in key.iter_mut().zip(name) {
        if c == 0 {
            break;
        }
        *out = c.to_ascii_uppercase();
    }
    key
}

fn uint(bytes: &[u8]) -> u32 {
    u32::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]])
}

impl Wads {
    fn load(&mut self, path: &Path) -> Result<()> {
        let mut file = File::open(path).map_err(|e| open_error(path, &e))?;
        let mut header = [0; 12];
        file.read_exact(&mut header).map_err(|_| READ_FAILURE)?;
        if &header[..4] != b"WAD2" {
            return Err(super::path_error(
                "TEX_InitFromWad: ",
                path,
                " isn't a wadfile",
            ));
        }
        let count = uint(&header[4..]) as usize;
        let offset = uint(&header[8..]) as u64;
        let size = file.metadata().map_err(|_| READ_FAILURE)?.len();
        if offset + count as u64 * 32 > size {
            return Err(READ_FAILURE.into());
        }
        file.seek(SeekFrom::Start(offset))
            .map_err(|_| READ_FAILURE)?;
        let mut directory = vec![0; count * 32];
        file.read_exact(&mut directory).map_err(|_| READ_FAILURE)?;
        // Within one WAD the first entry wins; later WADs take priority.
        for entry in directory.chunks_exact(32).rev() {
            self.lumps.insert(
                name_key(&entry[16..]),
                Lump {
                    file: self.files.len(),
                    offset: uint(entry),
                    size: uint(&entry[4..]) as usize,
                },
            );
        }
        self.files.push(file);
        super::print_path("Loaded wadfile ", path);
        Ok(())
    }
}

pub fn textures(map: &mut Map, project: &Path) -> Result<Vec<u8>> {
    let mut wads = Wads::default();
    if let Some(world) = map.entities.first() {
        for item in world.value(b"wad").split(|&c| c == b';') {
            let space = |c: &u8| matches!(*c, b' ' | b'\t');
            let Some(start) = item.iter().position(|c| !space(c)) else {
                continue;
            };
            let end = item.iter().rposition(|c| !space(c)).unwrap() + 1;
            let path = &item[start..end];
            #[cfg(unix)]
            let path = {
                use std::os::unix::ffi::OsStrExt;
                project.join(std::ffi::OsStr::from_bytes(path))
            };
            #[cfg(not(unix))]
            let path = project.join(String::from_utf8_lossy(path).as_ref());
            wads.load(&path)?;
        }
    }
    if wads.files.is_empty() {
        println!("WARNING: no wadfile specified");
        return Ok(Vec::new());
    }
    let base = map.names.len();
    for i in 0..base {
        if !map.names[i].starts_with(b"+") || map.names[i].len() < 2 {
            continue;
        }
        let mut name = map.names[i].clone();
        for &frame in b"0123456789ABCDEFGHIJ" {
            name[1] = frame;
            if wads.lumps.contains_key(&name_key(&name)) {
                map.miptex(&name)?;
            }
        }
    }
    println!("added {} texture frames", map.names.len() - base);
    let mut data = vec![0; 4 * (1 + map.names.len())];
    data[..4].copy_from_slice(&(map.names.len() as i32).to_le_bytes());
    for (i, name) in map.names.iter().enumerate() {
        let mut offset = -1i32;
        if let Some(lump) = wads.lumps.get(&name_key(name)) {
            let start = data.len();
            if start + lump.size >= 0x200000 {
                return Err("Textures exceeded MAX_MAP_MIPTEX".into());
            }
            if lump.size > 0 {
                offset = start as i32;
                let file = &mut wads.files[lump.file];
                file.seek(SeekFrom::Start(lump.offset as u64))
                    .map_err(|_| READ_FAILURE)?;
                data.resize(start + lump.size, 0);
                file.read_exact(&mut data[start..])
                    .map_err(|_| READ_FAILURE)?;
            }
        } else {
            super::print_bytes(&[b"WARNING: texture ", name, b" not found"]);
        }
        data[4 + i * 4..8 + i * 4].copy_from_slice(&offset.to_le_bytes());
    }
    Ok(data)
}
