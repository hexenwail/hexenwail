// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997 Id Software, Inc.
// Modifications by Kevin Shanahan, 1999-2000; MH, 2001; Juraj Styk, 2002; O.Sezer, 2012.
// Copyright (C) 2026 Hexenwail contributors.

mod orange;

use super::trace::{normalize, sub};
use super::{Colour, Point};
use hexen_tools::{atof, atoi, bsp::Bsp, parse, parse_float};
use std::collections::HashMap;
use std::f64::consts::PI;

#[derive(Default)]
pub struct Light {
    pub origin: Point,
    pub intensity: i32,
    pub style: i32,
    pub colour: Colour,
    pub texture_lit: bool,
    pub direction: Option<Point>,
    pub cutoff: f64,
    pub formula: i32,
    pub attenuation: f32,
}

pub struct World {
    pub lights: Vec<Light>,
    pub num_lights: usize,
    pub num_coloured: usize,
    pub minimum: Option<(f64, Point)>,
    pub offsets: Vec<Point>,
}

#[derive(Default)]
struct Entity<'a> {
    class: &'a [u8],
    target: &'a [u8],
    name: &'a [u8],
    model: &'a [u8],
    light: Light,
}

fn vector(mut value: &[u8], key: &[u8]) -> Result<Point, String> {
    let mut result = [0.0; 3];
    for v in &mut result {
        *v = parse_float(&mut value).ok_or_else(|| {
            format!("LoadEntities: not 3 values for {}", String::from_utf8_lossy(key))
        })?;
    }
    Ok(result)
}


fn token<'a>(data: &mut &'a [u8]) -> Result<&'a [u8], String> {
    parse(data)?.ok_or_else(|| "LoadEntities: EOF without closing brace".into())
}

impl World {
    pub fn load(bsp: &Bsp, distance: f32) -> Result<Self, String> {
        let mut data = bsp.entities.as_slice();
        let mut entities = Vec::new();
        let mut names = HashMap::new();
        let mut switch_styles = HashMap::new();
        let mut minimum = 0;
        let mut minimum_colour = [255.0; 3];
        let mut num_lights = 0;
        let mut num_coloured = 0;
        while let Some(open) = parse(&mut data)? {
            if !open.starts_with(b"{") {
                return Err(format!("LoadEntities: found {} when expecting {{", String::from_utf8_lossy(open)));
            }
            if entities.len() == 1024 {
                return Err("LoadEntities: MAX_MAP_ENTITIES".into());
            }
            let mut ent = Entity::default();
            let light = &mut ent.light;
            let mut message = 0;
            let mut netname = &[][..];
            let mut angle = 0.0f32;
            loop {
                let key = token(&mut data)?;
                if key == b"}" {
                    break;
                }
                let value = token(&mut data)?;
                if value.starts_with(b"}") {
                    return Err("LoadEntities: closing brace without data".into());
                }
                match key {
                    b"classname" => ent.class = value,
                    b"model" => ent.model = value,
                    b"target" => ent.target = value,
                    b"targetname" => ent.name = value,
                    b"message" => message = atoi(value),
                    b"netname" => netname = value,
                    b"origin" => light.origin = vector(value, key)?,
                    b"angle" => angle = atof(value) as f32,
                    b"wait" => light.attenuation = atof(value) as f32,
                    b"delay" => light.formula = atoi(value),
                    b"style" => {
                        light.style = atoi(value);
                        if !(0..=254).contains(&light.style) {
                            return Err(format!("Bad light style {} (must be 0-254)", light.style));
                        }
                    }
                    b"mangle" => {
                        let [yaw, pitch, _] = vector(value, key)?.map(|a| a * PI / 180.0);
                        light.direction = Some([
                            yaw.cos() * pitch.cos(), yaw.sin() * pitch.cos(), pitch.sin(),
                        ]);
                    }
                    b"_color" => light.colour = vector(value, b"color")?.map(|v| v as i32),
                    b"_minlight_color" => minimum_colour = vector(value, key)?,
                    // Sun fields are parsed but do not contribute to a .lit.
                    b"_sun_mangle" | b"_sunlight_color" => { vector(value, key)?; }
                    _ if key.starts_with(b"light") || key.starts_with(b"_light") => {
                        light.intensity = atof(value) as i32;
                    }
                    _ => (),
                }
            }
            if ent.class.starts_with(b"light") {
                num_lights += 1;
                if light.intensity == 0 {
                    light.intensity = 300;
                }
                if light.attenuation <= 0.0 {
                    light.attenuation = 1.0;
                }
                if !(0..=3).contains(&light.formula) {
                    light.formula = 0;
                }
                light.texture_lit = ent.class == b"light" || ent.class.starts_with(b"light_fluor");
                light.colour = if let Some(colour) = orange::fire_colour(ent.class) {
                    num_coloured += 1;
                    colour
                } else {
                    [0; 3]
                };
                if !ent.name.is_empty() && light.style == 0 {
                    let next = 32 + switch_styles.len() as i32;
                    light.style = *switch_styles.entry(ent.name).or_insert(next);
                }
            } else if ent.class == b"worldspawn" {
                if !netname.is_empty() {
                    println!("Map name : \"{}\"\n", String::from_utf8_lossy(netname));
                } else if message > 0 {
                    println!("Map name : at line {message} in strings.txt\n");
                } else {
                    println!("Map name : -- unknown --\n");
                }
                if light.intensity > 0 && minimum == 0 {
                    minimum = light.intensity;
                    println!("using minlight value {minimum} from worldspawn.");
                } else if minimum != 0 {
                    println!("Using minlight value {minimum} from command line.");
                }
            }
            if !ent.name.is_empty() {
                names.entry(ent.name).or_insert(entities.len());
            }
            light.attenuation *= distance;
            let degrees = if angle == 0.0 { 20.0 } else { angle / 2.0 };
            light.cutoff = -(f64::from(degrees) * PI / 180.0).cos();
            entities.push(ent);
        }
        println!("{} entities read, {num_lights} are lights.", entities.len());

        // Match in entity order: a switch inherits the current style of its first target.
        for i in 0..entities.len() {
            let ent = &entities[i];
            if ent.target.is_empty() {
                continue;
            }
            if let Some(&j) = names.get(ent.target) {
                let target = &entities[j].light;
                let style = target.style;
                let direction = normalize(sub(target.origin, ent.light.origin));
                entities[i].light.direction = Some(direction);
                if style != 0 {
                    entities[i].light.style = style;
                }
            } else {
                let [x, y, z] = ent.light.origin.map(|v| v as i32);
                println!("WARNING: entity at ({x},{y},{z}) ({}) has unmatched target", String::from_utf8_lossy(ent.class));
            }
        }
        let mut offsets = vec![[0.0; 3]; bsp.faces.len()];
        for (i, model) in bsp.models.iter().enumerate().skip(1) {
            let name = format!("*{i}");
            let ent = entities.iter().find(|e| e.model == name.as_bytes()).ok_or_else(|| {
                format!("FindFaceOffsets: Couldn't find entity for model {name}.\n")
            })?;
            if ent.class.starts_with(b"rotate_") {
                let start = model.firstface as usize;
                let count = model.numfaces as usize;
                offsets.get_mut(start..).and_then(|faces| faces.get_mut(..count))
                    .ok_or_else(|| format!("FindFaceOffsets: bad face range for model {name}"))?
                    .fill(ent.light.origin);
            }
        }
        // Some non-light entities carry an explicit light, including worldspawn.
        let lights = entities.into_iter().map(|e| e.light).filter(|l| l.intensity != 0).collect();
        let minimum = (minimum != 0).then_some((f64::from(minimum), minimum_colour));
        Ok(Self { lights, num_lights, num_coloured, minimum, offsets })
    }
}
