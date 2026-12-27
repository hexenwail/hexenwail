// SPDX-License-Identifier: GPL-2.0-or-later
// Convert Hexen II indexed pictures and texture archives to PCX and TGA.
// Copyright (C) 2002-2007 Forest Hale
// Copyright (C) 2007-2012 O.Sezer
// Copyright (C) 2026 Hexenwail contributors.
#![forbid(unsafe_code)]

use hexen_tools::{open_error, os_error};
use std::env;
use std::fs::{self, File};
use std::io::{self, BufWriter, Write};
use std::path::{Path, PathBuf};

const OUTPUT: &str = "outfiles";
type Palette = [u8; 768];
// Hexen II palette, Copyright (C) Raven Software.
const HEXEN_PALETTE: &Palette = include_bytes!("../../../texutils/palette/palette.lmp");

fn load(path: &Path) -> Result<Vec<u8>, String> {
    fs::read(path).map_err(|e| open_error(path, &e))
}

fn output(stem: &[u8], suffix: &str) -> Result<File, String> {
    let mut path = PathBuf::from(OUTPUT);
    #[cfg(unix)]
    {
        use std::os::unix::ffi::OsStrExt;
        path.push(std::ffi::OsStr::from_bytes(stem));
    }
    #[cfg(not(unix))]
    path.push(String::from_utf8_lossy(stem).as_ref());
    path.as_mut_os_string().push(suffix);
    File::create(&path).map_err(|e| open_error(&path, &e))
}

struct Image<'a> {
    width: usize,
    height: usize,
    pixels: &'a [u8],
}

impl<'a> Image<'a> {
    fn new(width: i32, height: i32, pixels: &'a [u8]) -> Option<Self> {
        if width <= 0 || height <= 0 {
            return None;
        }
        let (width, height) = (width as usize, height as usize);
        let pixels = pixels.get(..width.checked_mul(height)?)?;
        Some(Self { width, height, pixels })
    }

    fn pcx(&self, out: &mut impl Write, palette: &Palette) -> io::Result<()> {
        let mut header = [0; 128];
        header[..4].copy_from_slice(&[10, 5, 1, 8]);
        header[8..10].copy_from_slice(&((self.width - 1) as u16).to_le_bytes());
        header[10..12].copy_from_slice(&((self.height - 1) as u16).to_le_bytes());
        header[12..14].copy_from_slice(&(self.width as u16).to_le_bytes());
        header[14..16].copy_from_slice(&(self.height as u16).to_le_bytes());
        header[65] = 1;
        let stride = self.width.next_multiple_of(2) as u16;
        header[66..68].copy_from_slice(&stride.to_le_bytes());
        header[68] = 2;
        out.write_all(&header)?;
        for mut row in self.pixels.chunks_exact(self.width) {
            while let Some(&pixel) = row.first() {
                let count = row.iter().take(63).take_while(|&&p| p == pixel).count();
                if count > 1 || pixel >= 0xc0 {
                    out.write_all(&[0xc0 | count as u8])?;
                }
                out.write_all(&[pixel])?;
                row = &row[count..];
            }
            if self.width & 1 != 0 {
                out.write_all(&[0])?;
            }
        }
        out.write_all(&[12])?;
        out.write_all(palette)
    }

    fn tga(&self, out: &mut impl Write, palette: &Palette) -> io::Result<()> {
        let alpha = self.pixels.contains(&255);
        let mut header = [0; 18];
        header[2] = 10; // RLE truecolor, bottom left origin
        header[12..14].copy_from_slice(&(self.width as u16).to_le_bytes());
        header[14..16].copy_from_slice(&(self.height as u16).to_le_bytes());
        header[16] = if alpha { 32 } else { 24 };
        header[17] = if alpha { 8 } else { 0 };
        out.write_all(&header)?;
        for mut row in self.pixels.chunks_exact(self.width).rev() {
            while !row.is_empty() {
                // Packets never cross a row. A raw packet stops before the
                // first repeated pair entirely within its 128-pixel window.
                let window = &row[..row.len().min(128)];
                let repeated = window.get(1) == Some(&window[0]);
                let count = if repeated {
                    window.iter().take_while(|&&p| p == window[0]).count()
                } else {
                    window.windows(2).position(|p| p[0] == p[1]).unwrap_or(window.len())
                };
                out.write_all(&[((repeated as u8) << 7) | (count - 1) as u8])?;
                for &pixel in &window[..if repeated { 1 } else { count }] {
                    if pixel == 255 {
                        out.write_all(&[0; 4])?;
                    } else {
                        let i = pixel as usize * 3;
                        let bgra = [palette[i + 2], palette[i + 1], palette[i], 255];
                        out.write_all(&bgra[..3 + alpha as usize])?;
                    }
                }
                row = &row[count..];
            }
        }
        Ok(())
    }

    fn save(&self, stem: &[u8], palette: &Palette) -> Result<(), String> {
        let mut pcx = BufWriter::new(output(stem, ".pcx")?);
        self.pcx(&mut pcx, palette).and_then(|_| pcx.flush()).map_err(|_| "File write failure")?;
        let mut tga = BufWriter::new(output(stem, ".tga")?);
        self.tga(&mut tga, palette).and_then(|_| tga.flush()).map_err(|_| "File write failure")?;
        Ok(())
    }
}

fn int(bytes: &[u8], offset: usize) -> i32 {
    i32::from_le_bytes(bytes[offset..offset + 4].try_into().unwrap())
}

fn lmp(path: &Path, stem: &[u8], palette: &Palette) -> Result<(), String> {
    if stem == b"palette" {
        return Ok(());
    }
    let data = load(path)?;
    let name = path.display();
    let (width, height, pixels) = if stem == b"conchars" {
        // The standalone Hexen II console font has no picture header.
        (256, 128, &data[..])
    } else if data.len() >= 8 {
        (int(&data, 0), int(&data, 4), &data[8..])
    } else {
        println!("Skipping \"{name}\": incomplete LMP picture header");
        return Ok(());
    };
    // PCX requires an even 16-bit stride. Retain the original TGA size limit.
    if let Some(image) = Image::new(width, height, pixels).filter(|image| {
        width <= 65534 && height <= 65535 && image.pixels.len() <= (i32::MAX as usize - 18) / 5
    }) {
        image.save(stem, palette)
    } else {
        println!("Skipping \"{name}\": invalid LMP picture [{width}x{height}] with {} bytes", pixels.len());
        Ok(())
    }
}

fn mip(path: &Path, stem: &[u8], palette: &Palette, wal: bool) -> Result<(), String> {
    let data = load(path)?;
    let name = path.display();
    let (dims, kind) = if wal { (40, "Hexen II HWAL") } else { (16, "MIPTEX") };
    if data.len() < dims + 8 || (wal && !data.starts_with(b"HWAL\x01\0\0\0")) {
        println!("LoadMIP: \"{name}\" is not a {kind} file");
        return Ok(());
    }
    let width = int(&data, dims);
    let height = int(&data, dims + 4);
    // Four mip offsets follow the dimensions. The full-size image starts
    // immediately after them in both standalone formats.
    let image = data.get(dims + 24..).and_then(|pixels| Image::new(width, height, pixels));
    if let Some(image) = image.filter(|_| (width | height) & 15 == 0) {
        image.save(stem, palette)
    } else {
        println!("LoadMIP: \"{name}\" [{width}x{height}] is not a {kind} file");
        Ok(())
    }
}

fn lump(entry: &[u8], wad: &[u8], palette: &Palette) -> Result<(), String> {
    let name = entry[16..32].split(|&c| c == 0).next().unwrap();
    let label = String::from_utf8_lossy(name);
    if entry[13] != 0 {
        println!("lump \"{label}\" is compressed, compression is unsupported");
        return Ok(());
    }
    let mut clean = [0; 16];
    let stem = &mut clean[..name.len()];
    stem.copy_from_slice(name);
    stem.make_ascii_lowercase();
    if stem.first() == Some(&b'*') {
        stem[0] = b'_';
    }
    let kind = entry[12];
    let font_height = match &*stem {
        b"conchars" => Some(128),
        b"tinyfont" => Some(32),
        _ => None,
    };
    if font_height.is_none() && !matches!(kind, 64 | 66 | 68) {
        let description = match kind {
            0 => "NONE",
            1 => "LABEL",
            65 => "QTEX",
            67 => "SOUND",
            _ => "UNKNOWN",
        };
        println!("encountered lump type '{description}' named \"{label}\"");
        return Ok(());
    }
    // A WAD entry names a file, never a path outside the output directory.
    if stem.contains(&b'/') || (cfg!(windows) && (stem.contains(&b'\\') || stem.contains(&b':'))) {
        println!("Skipping invalid lump name \"{label}\"");
        return Ok(());
    }
    let start = int(entry, 0) as usize;
    let size = int(entry, 4) as usize;
    let Some(data) = wad.get(start..).and_then(|bytes| bytes.get(..size)) else {
        println!("Skipping incomplete lump \"{label}\"");
        return Ok(());
    };
    let (suffix, image) = if let Some(height) = font_height {
        (".bin", Image::new(128, height, data))
    } else if kind == 64 {
        (".bin", None)
    } else {
        let (suffix, description, header, dims) = if kind == 66 {
            (".lmp", "qpic", 8, 0)
        } else {
            (".mip", "MIPTEX", 40, 16)
        };
        if data.len() < dims + 8 {
            println!("Skipping incomplete lump \"{label}\"");
            return Ok(());
        }
        let width = int(data, dims);
        let height = int(data, dims + 4);
        let image = data.get(header..).and_then(|pixels| Image::new(width, height, pixels));
        let Some(image) = image else {
            println!("\"{label}\" [{width}x{height}] is not a valid {description}");
            return Ok(());
        };
        (suffix, Some(image))
    };
    output(stem, suffix)?.write_all(data).map_err(|_| "File write failure")?;
    if let Some(image) = image {
        image.save(stem, palette)?;
    } else if font_height.is_some() {
        println!("Skipping incomplete lump \"{label}\"");
    }
    Ok(())
}

fn wad(path: &Path, palette: &Palette) -> Result<(), String> {
    let data = load(path)?;
    let name = path.display();
    if data.len() < 12 || !data.starts_with(b"WAD2") {
        println!("ConvertWAD: \"{name}\" is not a WAD2 file");
        return Ok(());
    }
    let count = int(&data, 4);
    let offset = int(&data, 8) as usize;
    println!("ConvertWAD: converting \"{name}\" ({count} lumps)");
    let directory = data.get(offset..).unwrap_or_default();
    if count < 0 || count as usize > directory.len() / 32 {
        println!("ConvertWAD: \"{name}\" is not a WAD2 file");
        return Ok(());
    }
    for entry in directory.chunks_exact(32).take(count as usize) {
        lump(entry, &data, palette)?;
    }
    Ok(())
}

fn usage() {
    println!("LMP2PCX v1.02 by Forest \"LordHavoc\" Hale.\n\
        Adapted to Hexen II for the Hammer of Thyrion project by O.Sezer\n\
        Converts all lmp, mip, wal and wad files in current directory to\n\
        pcx and tga files. New files are placed in \"{OUTPUT}\" directory\n\
        The palette will be loaded from palette.lmp file if found in the\n\
        currect directory, otherwise the embedded hexen2 palette will be\n\
        used.\n\
        Usage: lmp2pcx [-lmp] [-wad] [-mip] [-wal] [-all]");
}

fn lmp2pcx() -> Result<(), String> {
    const EXTENSIONS: [&[u8]; 4] = [b".lmp", b".mip", b".wal", b".wad"];
    let mut enabled = [false; 4];
    for arg in env::args_os().skip(1) {
        match arg.as_encoded_bytes() {
            b"-all" => enabled.fill(true),
            b"-lmp" => enabled[0] = true,
            b"-mip" => enabled[1] = true,
            b"-wal" => enabled[2] = true,
            b"-wad" => enabled[3] = true,
            b"-h" | b"--help" => return Ok(usage()),
            _ => {
                usage();
                return Err(format!("Unknown option \"{}\"", arg.to_string_lossy()));
            }
        }
    }
    if !enabled.contains(&true) {
        enabled.fill(true);
    }
    let palette_path = Path::new("palette.lmp");
    let custom;
    let palette = if palette_path.is_file() {
        custom = load(palette_path)?;
        let palette: &Palette = custom.as_slice().try_into().map_err(|_| "palette.lmp has invalid size.")?;
        println!("Using palette from palette.lmp.");
        palette
    } else {
        println!("Using embedded hexen2 palette.");
        HEXEN_PALETTE
    };
    if let Err(e) = fs::create_dir(OUTPUT) {
        if e.kind() != io::ErrorKind::AlreadyExists || !Path::new(OUTPUT).is_dir() {
            return Err(format!("Unable to create directory {OUTPUT}: {}", os_error(&e)));
        }
    }
    // Preserve format order when several inputs share an output name.
    for (extension, selected) in EXTENSIONS.into_iter().zip(enabled) {
        if !selected {
            continue;
        }
        for entry in fs::read_dir(".").map_err(|_| "Couldn't determine current directory")? {
            let name = entry.map_err(|_| "File read failure")?.file_name();
            let path = Path::new(&name);
            let bytes = name.as_encoded_bytes();
            let Some(split) = bytes.len().checked_sub(extension.len()) else { continue };
            let (stem, suffix) = bytes.split_at(split);
            if suffix != extension && !(cfg!(windows) && suffix.eq_ignore_ascii_case(extension)) {
                continue;
            }
            if !path.is_file() {
                continue;
            }
            match extension {
                b".lmp" => lmp(path, stem, palette)?,
                b".mip" | b".wal" => mip(path, stem, palette, extension == b".wal")?,
                b".wad" => wad(path, palette)?,
                _ => unreachable!(),
            }
        }
    }
    Ok(())
}

fn main() {
    hexen_tools::run(lmp2pcx);
}
