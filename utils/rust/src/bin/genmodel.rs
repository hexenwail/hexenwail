// SPDX-License-Identifier: GPL-2.0-or-later
// Alias model compiler, from utils/genmodel and utils/common/{qdir,scriplib}.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
#![forbid(unsafe_code)]

#[path = "genmodel/mdl.rs"]
mod mdl;
#[path = "genmodel/mesh.rs"]
mod mesh;
#[path = "genmodel/model.rs"]
mod model;
#[path = "genmodel/normals.rs"]
mod normals;
#[path = "genmodel/skin.rs"]
mod skin;

use hexen_tools::{atof, atoi, default_extension, open_error};
use mesh::HtrTransform;
use model::{Build, Model, Package, Skin};
use skin::Page;
use std::path::{is_separator, PathBuf, MAIN_SEPARATOR};
use std::{env, fs};

type Point = [f32; 3];
type Result<T, E = String> = std::result::Result<T, E>;
const MAX_TRIANGLES: usize = 2048;
const MAX_VERTS: usize = 2048;
const MAX_FRAMES: usize = 512;
const MAX_SKINS: usize = 100;

fn read_file(path: &str) -> Result<Vec<u8>> {
    fs::read(path).map_err(|e| open_error(path, &e))
}

fn stem(path: &str) -> &str {
    match path.rfind(|c| c == '.' || is_separator(c)) {
        Some(i) if i > 0 && path.as_bytes()[i] == b'.' => &path[..i],
        _ => path,
    }
}

fn qdir() -> Result<String> {
    let mut path = env::current_dir()
        .map_err(|_| "Couldn't determine current directory")?
        .to_string_lossy()
        .into_owned();
    if !path.ends_with(is_separator) {
        path.push(MAIN_SEPARATOR);
    }
    // SetQdirFromPath searches backwards and includes the byte after h2mp.
    let start = path.as_bytes().windows(4).rposition(|s| s.eq_ignore_ascii_case(b"h2mp"))
        .ok_or_else(|| format!("SetQdirFromPath: no 'h2mp' in {path}"))?;
    let end = start + 4 + path[start + 4..].chars().next().unwrap().len_utf8();
    println!("qdir: {}", &path[..end]);
    let slash = path[end..].find(is_separator).ok_or_else(|| format!("No gamedir in {path}"))?;
    println!("gamedir: {}", &path[..end + slash + 1]);
    path.truncate(end);
    Ok(path)
}

// .hc is line-oriented. A semicolon ends even an adjacent token; a hash
// starts a comment only where the reader is looking for a new token.
struct Script<'a> {
    rest: &'a [u8],
    line: usize,
}

impl<'a> Script<'a> {
    fn available(&mut self) -> bool {
        while let Some((&c, rest)) = self.rest.split_first() {
            if c == b'\n' || c == b';' {
                break;
            }
            if (33..=127).contains(&c) {
                return true;
            }
            self.rest = rest;
        }
        false
    }

    fn arg(&mut self) -> Result<&'a str> {
        if !self.available() || self.rest[0] == b'#' {
            return Err(format!("Line {} is incomplete\n", self.line));
        }
        let len = self.rest.iter().take_while(|&&c| (33..=127).contains(&c) && c != b';').count();
        if len >= 128 && len != self.rest.len() {
            return Err(format!("Token too large on line {}\n", self.line));
        }
        let (token, rest) = self.rest.split_at(len);
        self.rest = rest;
        Ok(std::str::from_utf8(token).unwrap())
    }

    fn next(&mut self) -> Result<Option<&'a str>> {
        loop {
            if self.available() && self.rest[0] != b'#' {
                return self.arg().map(Some);
            }
            let Some(newline) = self.rest.iter().position(|&c| c == b'\n') else {
                return Ok(None);
            };
            // The original scanner counts blank lines but consumes the newline
            // after a comment as part of the comment itself.
            self.line += usize::from(newline == 0);
            self.rest = &self.rest[newline + 1..];
        }
    }

    fn point(&mut self) -> Result<Point> {
        Ok([atof(self.arg()?) as f32, atof(self.arg()?) as f32, atof(self.arg()?) as f32])
    }

    fn interval(&mut self, skin: bool) -> Result<f32> {
        if !self.available() {
            return Ok(0.1);
        }
        let token = self.arg()?;
        let value = atof(token) as f32;
        if value <= 0.0 {
            return Err(if skin {
                "Non-positive interval".into()
            } else {
                format!("Non-positive interval {token} {value:.6}")
            });
        }
        Ok(value)
    }
}

struct Compiler {
    output: String,
    optimize: bool,
    directory: String,
    transform: HtrTransform,
    build: Build,
}

impl Compiler {
    fn finish(&mut self) -> Result<()> {
        if self.build.model.frames.is_empty() {
            println!("no frames grabbed, no file generated");
            return Ok(());
        }
        self.build.write(&self.output, self.optimize)
    }

    fn skin(&mut self, script: &mut Script) -> Result<Skin> {
        let path = format!("{}/{}.pcx", self.directory, script.arg()?);
        let interval = script.interval(true)?;
        let page = Page::load(&path)?;
        let [width, height] = self.build.page_scale;
        if page.scale != self.build.page_scale {
            let [sw, sh] = page.scale;
            return Err(format!(
                "Conflicting scale values in {path}.\nBase info: {width}, {height}\nSkin info: {sw}, {sh}"
            ));
        }
        self.build.count_skin()?;
        let pixels = page.crop(self.build.model.dimensions)?;
        Ok(Skin { interval, pixels })
    }

    fn skins(&mut self, script: &mut Script, group: bool) -> Result<()> {
        let package = if group {
            self.build.count_skin()?;
            let mut skins = Vec::new();
            loop {
                match script.next()?.ok_or("End of file during group")? {
                    "$skin" => skins.push(self.skin(script)?),
                    "$skingroupend" => break,
                    _ => return Err("$skin or $skingroupend expected\n".into()),
                }
            }
            if skins.is_empty() {
                return Err("Empty group\n".into());
            }
            Package::Group(skins)
        } else {
            Package::Single(self.skin(script)?)
        };
        self.build.model.skins.push(package);
        Ok(())
    }

    fn frames(&mut self, script: &mut Script, group: bool) -> Result<()> {
        let mut frames = Vec::new();
        if group {
            self.build.count_frame()?;
        }
        loop {
            if group {
                match script.next()?.ok_or("End of file during group")? {
                    "$frame" => (),
                    "$framegroupend" => break,
                    _ => return Err("$frame or $framegroupend expected\n".into()),
                }
            }
            while script.available() {
                let name = script.arg()?;
                let path = format!("{}/{name}", self.directory);
                println!("grabbing {path}");
                let tris = mesh::load(&path, &self.transform)?;
                let base = self.build.model.triangles.len();
                if tris.len() != base {
                    return Err(format!(
                        "Number of triangles doesn't match\nBase frame: {base}, frame {name}: {}\n",
                        tris.len()
                    ));
                }
                let interval = if group { script.interval(false)? } else { 0.1 };
                let frame = self.build.frame(name, &tris, interval)?;
                self.build.count_frame()?;
                if group {
                    frames.push(frame);
                } else {
                    self.build.model.frames.push(Package::Single(frame));
                }
            }
            if !group {
                return Ok(());
            }
        }
        if frames.is_empty() {
            return Err("Empty group\n".into());
        }
        self.build.model.frames.push(Package::Group(frames));
        Ok(())
    }

    fn compile(mut self, root: &str, data: &[u8]) -> Result<()> {
        let mut script = Script { rest: data, line: 1 };
        while let Some(command) = script.next()? {
            match command {
                "$modelname" => {
                    self.finish()?;
                    self.output = script.arg()?.to_owned();
                }
                "$cd" => {
                    if self.build.cd_set {
                        return Err("Two $cd in one model".into());
                    }
                    self.build.cd_set = true;
                    let dir = script.arg()?;
                    let absolute = dir.starts_with(is_separator)
                        || (cfg!(windows) && dir.as_bytes().get(1) == Some(&b':'));
                    self.directory = if absolute { dir.into() } else { format!("{root}{dir}") };
                }
                "$base" => {
                    let name = format!("{}/{}", self.directory, script.arg()?);
                    let page = format!("{}/{}.pcx", self.directory, script.arg()?);
                    self.build.page_scale = Page::load(&page)?.scale;
                    self.build.base(&mesh::load(&name, &self.transform)?)?;
                }
                "$sync" => self.build.model.sync = 0,
                "$origin" => {
                    let [x, y, z] = script.point()?;
                    self.build.adjust = [y, -x, -z];
                }
                "$eyeposition" => {
                    let [x, y, z] = script.point()?;
                    self.build.model.eye = [-y, x, z];
                }
                "$scale" => self.build.scale = atof(script.arg()?) as f32,
                "$flags" => self.build.model.flags = atoi(script.arg()?),
                "$rotatehtr" => self.transform.rotate = script.point()?,
                "$translatehtr" => self.transform.translate = script.point()?,
                "$frame" | "$framegroupstart" => self.frames(&mut script, command != "$frame")?,
                "$skin" | "$skingroupstart" => self.skins(&mut script, command != "$skin")?,
                _ if command.starts_with('$') => return Err(format!("bad command {command}\n")),
                _ => {
                    while script.available() {
                        script.arg()?;
                    }
                }
            }
        }
        self.finish()
    }
}

fn usage() -> ! {
    println!("usage: genmodel [-opt] [-archive path] model.hc");
    std::process::exit(1);
}

fn genmodel() -> Result<()> {
    println!("GENMODEL Version 1.18 (Jan  1 1980)\n");
    let args: Vec<_> = env::args().collect();
    let option = |name: &str| args.iter().skip(1).position(|a| a.eq_ignore_ascii_case(name)).map(|i| i + 1);
    let mut index = 0;
    if let Some(i) = option("-archive") {
        index = i + 1;
        let archive = args.get(index).unwrap_or_else(|| usage());
        println!("Archiving source to: {archive}");
    }
    let opt = option("-opt");
    let name = args.get(index.max(opt.unwrap_or(0)) + 1).unwrap_or_else(|| usage());
    let root = qdir()?;
    if name.len() > 4 && name.as_bytes()[name.len() - 4..].eq_ignore_ascii_case(b".mdl") {
        let model = Model::read(name)?;
        let mut backup = PathBuf::from(stem(name));
        default_extension(&mut backup, ".bak");
        fs::rename(name, backup).map_err(|_| "Could not rename file!\n")?;
        model.write(name, opt.is_some(), None)
    } else {
        let mut path = PathBuf::from(name);
        default_extension(&mut path, ".hc");
        let data = fs::read(&path).map_err(|e| open_error(&path, &e))?;
        let compiler = Compiler {
            output: name.clone(),
            optimize: opt.is_some(),
            directory: String::new(),
            transform: HtrTransform::default(),
            build: Build::default(),
        };
        compiler.compile(&root, &data)
    }
}

fn main() {
    hexen_tools::run(genmodel);
}
