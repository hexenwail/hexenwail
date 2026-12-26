// SPDX-License-Identifier: GPL-2.0-or-later
// From utils/light/entities.c and entities.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::trace::{normalize, sub, Vec3};
use hexen_tools::{atof, atoi, parse, parse_float};
use std::borrow::Cow;
use std::collections::HashMap;

pub struct Light {
    pub origin: Vec3,
    pub level: f64,
    pub style: u8,
    pub spot: Option<Spot>,
}

pub struct Spot {
    pub direction: Vec3,
    pub cutoff: f64,
}

#[derive(Default)]
struct Entity<'a> {
    pairs: Vec<(&'a [u8], Cow<'a, [u8]>)>,
    classname: &'a [u8],
    target: &'a [u8],
    targetname: &'a [u8],
    origin: Vec3,
    angle: f32,
    level: i32,
    style: u8,
}

impl<'a> Entity<'a> {
    fn read(data: &mut &'a [u8]) -> Result<Self, String> {
        const EOF: &str = "LoadEntities: EOF without closing brace";
        let mut entity = Self::default();
        loop {
            let key = parse(data)?.ok_or(EOF)?;
            if key == b"}" {
                break;
            }
            let value = parse(data)?.ok_or(EOF)?;
            if value.starts_with(b"}") {
                return Err("LoadEntities: closing brace without data".into());
            }
            entity.pairs.push((key, Cow::Borrowed(value)));
            match key {
                b"classname" => entity.classname = value,
                b"target" => entity.target = value,
                b"targetname" => entity.targetname = value,
                b"origin" => {
                    let mut rest = value;
                    for coord in &mut entity.origin {
                        *coord = parse_float(&mut rest).ok_or("LoadEntities: not 3 values for origin")?;
                    }
                }
                b"style" => {
                    let style = atoi(value);
                    if !(0..=254).contains(&style) {
                        return Err(format!("Bad light style {style} (must be 0-254)"));
                    }
                    entity.style = style as u8;
                }
                b"angle" => entity.angle = atof(value) as f32,
                _ if key.starts_with(b"light") => entity.level = atoi(value),
                _ => (),
            }
        }
        Ok(entity)
    }

    fn set_style(&mut self, style: u8) {
        self.style = style;
        let value = Cow::Owned(style.to_string().into_bytes());
        if let Some(pair) = self.pairs.iter_mut().rev().find(|(k, _)| *k == b"style") {
            pair.1 = value;
        } else {
            self.pairs.push((b"style", value));
        }
    }
}

pub struct Entities<'a> {
    list: Vec<Entity<'a>>,
    styles: usize,
    pub lights: Vec<Light>,
}

impl<'a> Entities<'a> {
    pub fn load(mut data: &'a [u8]) -> Result<Self, String> {
        let mut list = Vec::new();
        let mut styles = HashMap::new();
        let mut targets = HashMap::new();
        while let Some(token) = parse(&mut data)? {
            if !token.starts_with(b"{") {
                return Err(format!(
                    "LoadEntities: found {} when expecting {{",
                    String::from_utf8_lossy(token)
                ));
            }
            if list.len() == 1024 {
                return Err("LoadEntities: MAX_MAP_ENTITIES".into());
            }
            let mut ent = Entity::read(&mut data)?;
            if !ent.targetname.is_empty() {
                targets.entry(ent.targetname).or_insert(list.len());
            }
            if ent.classname.starts_with(b"light") {
                if ent.level == 0 {
                    ent.level = 300;
                }
                if !ent.targetname.is_empty() && ent.style == 0 {
                    let next = 32 + styles.len() as u8;
                    let style = *styles.entry(ent.targetname).or_insert(next);
                    if style >= 64 {
                        return Err("Too many switchable light styles".into());
                    }
                    ent.set_style(style);
                }
            }
            list.push(ent);
        }
        println!("{} entities read", list.len());

        // Match in entity order, propagating a switchable light's style
        // back to its trigger, including triggers which aren't lights.
        let mut lights = Vec::new();
        for i in 0..list.len() {
            let mut spot = None;
            let ent = &list[i];
            if !ent.target.is_empty() {
                if let Some(&index) = targets.get(ent.target) {
                    let target = &list[index];
                    if ent.level != 0 {
                        let angle = if ent.angle == 0.0 { 20.0 } else { f64::from(ent.angle / 2.0) };
                        spot = Some(Spot {
                            direction: normalize(sub(target.origin, ent.origin)),
                            cutoff: -(angle * std::f64::consts::PI / 180.0).cos(),
                        });
                    }
                    let style = target.style;
                    if style != 0 {
                        list[i].set_style(style);
                    }
                } else {
                    let [x, y, z] = ent.origin.map(|v| v as i32);
                    println!(
                        "WARNING: entity at ({x},{y},{z}) ({}) has unmatched target",
                        String::from_utf8_lossy(ent.classname)
                    );
                }
            }
            let ent = &list[i];
            if ent.level != 0 {
                lights.push(Light {
                    origin: ent.origin,
                    level: f64::from(ent.level),
                    style: ent.style,
                    spot,
                });
            }
        }
        Ok(Self { list, styles: styles.len(), lights })
    }

    pub fn write(&self, out: &mut Vec<u8>) -> Result<(), String> {
        println!("{} switchable light styles", self.styles);
        for ent in &self.list {
            if ent.pairs.is_empty() {
                continue;
            }
            out.extend_from_slice(b"{\n");
            // The old linked list prepended pairs and formatted each line
            // in a 128-byte buffer (including the terminating NUL).
            for (key, value) in ent.pairs.iter().rev() {
                let start = out.len();
                out.push(b'"');
                out.extend_from_slice(key);
                out.extend_from_slice(b"\" \"");
                out.extend_from_slice(value);
                out.extend_from_slice(b"\"\n");
                out.truncate(start + 127);
            }
            out.extend_from_slice(b"}\n");
            if out.len() > 81920 {
                return Err("Entity text too long".into());
            }
        }
        out.push(0);
        Ok(())
    }
}
