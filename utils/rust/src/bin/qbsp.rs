// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
#![forbid(unsafe_code)]

#[path = "qbsp/brush.rs"]
mod brush;
#[path = "qbsp/csg.rs"]
mod csg;
#[path = "qbsp/geom.rs"]
mod geom;
#[path = "qbsp/map.rs"]
mod map;
#[path = "qbsp/output.rs"]
mod output;
#[path = "qbsp/portals.rs"]
mod portals;
#[path = "qbsp/tjunc.rs"]
mod tjunc;
#[path = "qbsp/tree.rs"]
mod tree;
#[path = "qbsp/wad.rs"]
mod wad;

use geom::{Cut, SOLID};
use hexen_tools::bsp::*;
use hexen_tools::{atoi, default_extension};
use map::Map;
use portals::Portals;
use std::env;
use std::fs;
use std::path::{Path, PathBuf};
use std::time::Instant;
use tree::Tree;

type Result<T, E = String> = std::result::Result<T, E>;
const USAGE: &str = "usage: qbsp [options] sourcefile [destfile]\noptions: -notjunc -nofill -draw -onlyents -verbose -oldhullsize -proj <projectpath>";

// Map strings and Unix paths may contain bytes outside UTF-8. Preserve
// those bytes in diagnostics as well as in the entity and texture lumps.
fn print_bytes(parts: &[&[u8]]) {
    use std::io::Write;
    let mut out = std::io::stdout().lock();
    for part in parts {
        let _ = out.write_all(part);
    }
    let _ = out.write_all(b"\n");
}

fn print_path(prefix: &str, path: &Path) {
    print_bytes(&[prefix.as_bytes(), path.as_os_str().as_encoded_bytes()]);
}

fn path_error(prefix: &str, path: &Path, suffix: &str) -> String {
    match path.to_str() {
        Some(name) => format!("{prefix}{name}{suffix}"),
        None => hexen_tools::fatal_bytes(&[
            prefix.as_bytes(),
            path.as_os_str().as_encoded_bytes(),
            suffix.as_bytes(),
        ]),
    }
}

#[derive(Default)]
struct Options {
    bsp2: bool,
    watervis: bool,
    notjunc: bool,
    nofill: bool,
    noclip: bool,
    onlyents: bool,
    verbose: bool,
    oldhullsize: bool,
    usehulls: bool,
    hull: usize,
    project: PathBuf,
    source: PathBuf,
    dest: PathBuf,
}

impl Options {
    fn parse() -> Result<Self> {
        let mut opts = Self::default();
        let mut args = env::args_os().skip(1).peekable();
        while args
            .peek()
            .is_some_and(|s| s.as_encoded_bytes().starts_with(b"-"))
        {
            let arg = args.next().unwrap();
            let flag = arg.to_string_lossy();
            let mut value = || {
                args.next()
                    .ok_or_else(|| format!("Missing argument to \"{flag}\""))
            };
            match flag.as_ref() {
                "-bsp2" => opts.bsp2 = true,
                "-draw" => {} // The standalone compiler has no drawing backend.
                "-watervis" => opts.watervis = true,
                "-notjunc" => opts.notjunc = true,
                "-nofill" => opts.nofill = true,
                "-noclip" => opts.noclip = true,
                "-onlyents" => opts.onlyents = true,
                "-verbose" => opts.verbose = true,
                "-oldhullsize" => opts.oldhullsize = true,
                "-usehulls" => opts.usehulls = true,
                "-hullnum" => {
                    let n = atoi(value()?.as_encoded_bytes());
                    if !(0..=5).contains(&n) {
                        return Err(format!("Invalid hull number {n}"));
                    }
                    opts.hull = n as usize;
                }
                "-proj" => opts.project = value()?.into(),
                _ => return Err(path_error("qbsp: Unknown option '", Path::new(&arg), "'")),
            }
        }
        opts.source = args.next().ok_or(USAGE)?.into();
        let dest = args.next();
        if args.next().is_some() {
            return Err(USAGE.into());
        }
        if opts.project.as_os_str().is_empty() {
            opts.project = match opts.source.parent().filter(|p| !p.as_os_str().is_empty()) {
                Some(parent) => parent.to_owned(),
                None => env::current_dir().map_err(|e| e.to_string())?,
            };
        }
        opts.project.push("");
        print_path("Project directory: ", &opts.project);
        opts.dest = match dest {
            Some(path) => PathBuf::from(path).with_extension("bsp"),
            None => {
                let path = opts.source.with_extension("bsp");
                print_path("outputfile: ", &path);
                path
            }
        };
        default_extension(&mut opts.source, ".map");
        Ok(opts)
    }

    fn hull_file(&self, hull: usize) -> PathBuf {
        self.dest.with_extension(format!("h{hull}"))
    }

    fn clean(&self) {
        let _ = fs::remove_file(&self.dest);
        if !self.usehulls && self.hull == 0 {
            for h in 1..=5 {
                let _ = fs::remove_file(self.hull_file(h));
            }
        }
        let _ = fs::remove_file(self.dest.with_extension("prt"));
        let _ = fs::remove_file(self.dest.with_extension("pts"));
    }
}

struct Compiler {
    opts: Options,
    map: Map,
    // Brush planes retain their insertion order across *all* hulls. Only
    // output planes and models are reset between clipping passes.
    planes: Vec<Cut>,
    bsp: Bsp,
    verbose: bool,
}

impl Compiler {
    fn process(&mut self, entity: usize, hull: usize) -> Result<()> {
        let ent = &mut self.map.entities[entity];
        if ent.brushes.is_empty() {
            return Ok(());
        }
        let world = entity == 0;
        if !world {
            if self.verbose {
                if entity == 1 {
                    println!("--- Internal Entities ---");
                }
                ent.print();
            }
            let model = format!("*{}", self.bsp.models.len());
            if hull == 0 {
                println!("MODEL: {model}");
            }
            ent.set(b"model", model);
        }
        if self.verbose {
            println!("--- Brush_LoadEntity ---");
        }
        let (bounds, brushes) = brush::load(
            &self.map,
            entity,
            hull,
            self.opts.oldhullsize,
            &mut self.planes,
        )?;
        if self.verbose {
            println!("{} brushes read", brushes.len());
        }
        if brushes.is_empty() {
            self.map.entities[entity].print();
            return Err("Entity with no valid brushes".into());
        }
        let surfaces = csg::build(brushes, &self.planes, self.verbose)?;
        let mut tree = Tree::build(
            surfaces,
            bounds,
            &self.planes,
            &self.map.texinfo,
            world || hull != 0,
            self.verbose,
        )?;
        if world && !self.opts.nofill {
            let portals = Portals::build(&tree, &mut self.planes, self.verbose)?;
            if portals.fill(
                &mut tree,
                &self.planes,
                &self.map.entities,
                hull,
                &self.opts.dest.with_extension("pts"),
                self.verbose,
            )? {
                drop(portals);
                let mut surfaces = tree.gather(self.planes.len());
                if hull == 0 {
                    csg::merge_all(&mut surfaces, &self.planes);
                }
                tree = Tree::build(
                    surfaces,
                    bounds,
                    &self.planes,
                    &self.map.texinfo,
                    false,
                    self.verbose,
                )?;
                if hull == 0 {
                    Portals::build(&tree, &mut self.planes, self.verbose)?.write(
                        &tree,
                        &self.planes,
                        self.opts.watervis,
                        &self.opts.dest.with_extension("prt"),
                    )?;
                    tjunc::fix(&mut tree, bounds, self.opts.notjunc, self.verbose)?;
                }
            }
        }
        output::model(&tree, &self.planes, &mut self.bsp, hull, self.verbose)
    }

    fn build_hull(&mut self, hull: usize) -> Result<()> {
        self.bsp.planes.clear();
        self.bsp.models.clear();
        self.bsp.clipnodes.clear();
        for entity in 0..self.map.entities.len() {
            self.process(entity, hull)?;
            self.verbose = self.opts.verbose;
        }
        if hull != 0 {
            output::write_hull(&self.bsp, hull, &self.opts.hull_file(hull), self.verbose)?;
        }
        Ok(())
    }

    fn compile(mut self) -> Result<()> {
        if !self.opts.usehulls && !self.opts.noclip {
            println!("building hulls sequentially...");
            for hull in 1..=5 {
                self.build_hull(hull)?;
            }
        }
        self.build_hull(0)?;
        // Even -noclip takes the historical readback path; -usehulls is
        // required to preserve existing .h1 through .h5 files at startup.
        output::read_hulls(&mut self.bsp, &self.opts)?;
        self.bsp.entities = self.map.entity_lump()?;
        self.bsp.texinfo = std::mem::take(&mut self.map.texinfo);
        print_path("--- FinishBSPFile ---\nWriteBSPFile: ", &self.opts.dest);
        self.bsp.textures = wad::textures(&mut self.map, &self.opts.project)?;
        self.bsp.print_sizes();
        self.bsp.write(&self.opts.dest)
    }
}

fn only_entities(mut map: Map, path: &Path, bsp2: bool) -> Result<()> {
    let models = map
        .entities
        .iter_mut()
        .skip(1)
        .filter(|e| !e.brushes.is_empty());
    for (i, ent) in models.enumerate() {
        ent.set(b"model", format!("*{}", i + 1));
    }
    println!("Updating entities lump...");
    let mut bsp = Bsp::load(path)?;
    let old = std::mem::replace(&mut bsp.entities, map.entity_lump()?);
    if bsp.bsp2 != bsp2 {
        // The original writer selects the separate, zero-initialized
        // format-specific arrays by command-line flag, not input version.
        bsp.bsp2 = bsp2;
        bsp.leaves.fill(Leaf::default());
        bsp.nodes.fill(Node::default());
        bsp.clipnodes.fill(ClipNode::default());
        bsp.faces.fill(Face::default());
        bsp.marksurfaces.fill(0);
        bsp.edges.fill([0; 2]);
    }
    bsp.write_with_padding(path, &old, &[], &[])
}

fn qbsp() -> Result<()> {
    println!("---- qbsp ----");
    let opts = Options::parse()?;
    let start = Instant::now();
    if !opts.onlyents {
        opts.clean();
    }
    let map = Map::load(&opts.source)?;
    if opts.onlyents {
        only_entities(map, &opts.dest, opts.bsp2)?;
    } else {
        let bsp = Bsp {
            bsp2: opts.bsp2,
            edges: vec![[0; 2]],
            leaves: vec![Leaf {
                contents: SOLID,
                ..Leaf::default()
            }],
            ..Bsp::default()
        };
        let hull = opts.hull;
        let mut compiler = Compiler {
            opts,
            bsp,
            map,
            planes: Vec::new(),
            verbose: true,
        };
        if hull != 0 {
            return compiler.build_hull(hull);
        }
        compiler.compile()?;
    }
    println!("{:5.1} seconds elapsed", start.elapsed().as_secs_f64());
    Ok(())
}

fn main() {
    hexen_tools::run(qbsp);
}
