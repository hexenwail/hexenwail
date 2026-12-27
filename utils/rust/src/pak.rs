// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-2001 Id Software, Inc.
// Copyright (C) 2010 Ozkan Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//! PACK directory reader (utils/pak/pakfile.c). Validate the entire directory
//! before exposing any entry. Payloads are streamed from the same file handle.
use std::{
    fs::File,
    io::{Read, Seek, SeekFrom},
    path::Path,
};

pub struct Pak {
    pub file: File,
    pub size: u64,
    directory: Vec<u8>,
}

pub struct Entry<'a> {
    pub name: &'a [u8],
    pub offset: u64,
    pub len: u64,
}
fn word(b: &[u8]) -> i32 {
    i32::from_le_bytes(b[..4].try_into().unwrap())
}
impl Pak {
    pub fn open(path: &Path) -> Result<Self, String> {
        let name = path.display();
        let mut file = File::open(path).map_err(|e| crate::open_error(path, &e))?;
        let mut header = [0; 12];
        file.read_exact(&mut header)
            .map_err(|_| format!("Cannot read packfile header in {name}."))?;
        if &header[..4] != b"PACK" {
            return Err(format!("{name} is not a packfile."));
        }
        let offset = word(&header[4..]);
        let len = word(&header[8..]);
        let size = file
            .metadata()
            .map_err(|_| format!("Cannot determine size of {name}."))?
            .len();
        if offset < 12 || len < 0 || len % 64 != 0 || offset as u64 + len as u64 > size {
            return Err(format!(
                "Invalid directory in {name} (offset {offset}, length {len}, file size {size})."
            ));
        }
        if len == 0 {
            return Err(format!("{name} has no files."));
        }
        file.seek(SeekFrom::Start(offset as u64))
            .map_err(|_| format!("Cannot seek to directory in {name}."))?;
        let mut directory = vec![0; len as usize];
        for (i, entry) in directory.chunks_exact_mut(64).enumerate() {
            file.read_exact(entry)
                .map_err(|_| format!("Cannot read directory entry {i} in {name}."))?;
            let pos = word(&entry[56..]);
            let length = word(&entry[60..]);
            if entry[0] == 0 || pos < 0 || length < 0 || pos as u64 + length as u64 > size {
                return Err(format!("Invalid directory entry {i} in {name}."));
            }
        }
        Ok(Self {
            file,
            size,
            directory,
        })
    }
    pub fn crc(&self) -> u16 {
        crate::crc16(&self.directory)
    }
    pub fn entries(&self) -> impl ExactSizeIterator<Item = Entry<'_>> {
        self.directory.chunks_exact(64).map(|entry| Entry {
            name: entry[..56].split(|&b| b == 0).next().unwrap(),
            offset: word(&entry[56..]) as u64,
            len: word(&entry[60..]) as u64,
        })
    }
}
