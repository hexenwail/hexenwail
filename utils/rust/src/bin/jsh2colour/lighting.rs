// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997 Id Software, Inc.
// Modifications by Kevin Shanahan, 1999-2000; MH, 2001; Juraj Styk, 2002; O.Sezer, 2012.
// Copyright (C) 2026 Hexenwail contributors.

use super::colours::Texture;
use super::entities::{Light, World};
use super::samples::Grid;
use super::threads::Threads;
use super::trace::{dot, normalize, sub, Trace};
use super::Point;
use hexen_tools::bsp::{Bsp, Face};
use std::sync::atomic::{AtomicI32, Ordering};

pub struct Scene<'a> {
    pub bsp: &'a Bsp,
    pub trace: Trace<true>,
    pub threads: Threads,
    pub extra: bool,
    pub range: f32,
}

impl Light {
    fn scaled_distance(&self, distance: f64) -> f64 {
        match self.formula {
            0 => f64::from(self.attenuation) * distance,
            // These falloffs never reach zero. Preserve only the sign for culling.
            1..=3 if distance <= 0.0 => -0.25,
            1..=3 => 0.25,
            _ => 1.0,
        }
    }

    fn reaches(&self, grid: &Grid) -> bool {
        let dist = self.scaled_distance(dot(self.origin, grid.normal) - grid.dist);
        dist > 0.0 && dist <= f64::from(self.intensity.unsigned_abs())
    }

    fn brightness(&self, trace: &Trace<true>, point: Point) -> Option<f64> {
        let distance = trace.cast_ray(self.origin, point);
        if self.scaled_distance(distance) < 0.0 {
            return None;
        }
        let d = f64::from(self.attenuation) * distance;
        let value = f64::from(self.intensity);
        Some(match self.formula {
            0 if value > 0.0 => (value - d).max(0.0),
            0 => (value + d).min(0.0),
            1 => value * 128.0 / d,
            2 => value * 16384.0 / (d * d),
            3 => value,
            _ => 1.0,
        })
    }
}

impl Scene<'_> {
    /// Each face contributes once to each ordinary light it reaches, including
    /// the near-white [1, 1, 1] contribution of an unlisted texture. Integer
    /// addition commutes; the worker join publishes the completed sums.
    pub fn tint(&self, world: &mut World, textures: &[Texture<'_>]) -> Result<(), String> {
        let lights: Vec<_> = world.lights.iter_mut().filter(|l| l.texture_lit)
            .map(|light| (light.colour.map(AtomicI32::new), light)).collect();
        self.threads.map(self.bsp.faces.len(), |i| println!("Begining TestLightThread: {i}"), |i| {
            let face = &self.bsp.faces[i];
            let tex = &textures[face.texinfo as usize];
            if tex.name.starts_with(b"sky") {
                return Ok(());
            }
            let grid = Grid::new(self.bsp, face, &self.trace, world.offsets[i], self.extra, false)?;
            for (sum, light) in &lights {
                if !light.reaches(&grid) {
                    continue;
                }
                let threshold = f64::from(light.intensity / 3);
                if grid.points.iter().any(|&p| {
                    light.brightness(&self.trace, p).is_some_and(|v| v >= threshold)
                }) {
                    for (component, add) in sum.iter().zip(tex.colour) {
                        component.fetch_add(add, Ordering::Relaxed);
                    }
                }
            }
            Ok(())
        })?;
        for (sum, light) in lights {
            light.colour = sum.map(AtomicI32::into_inner);
        }
        Ok(())
    }

    pub fn render(&self, world: &World) -> Result<Vec<[u8; 3]>, String> {
        let faces = &self.bsp.faces;
        let maps = self.threads.map(faces.len(), |i| println!("Begining ColorLightThread: {i}"), |i| {
            let face = &faces[i];
            if face.lightofs == -1 || self.bsp.texinfo[face.texinfo as usize].flags & 1 != 0 {
                return Ok(None);
            }
            let grid = Grid::new(self.bsp, face, &self.trace, world.offsets[i], self.extra, true)?;
            let mut maps = Maps::default();
            for light in &world.lights {
                if light.reaches(&grid) {
                    maps.add(light, &grid, &self.trace);
                }
            }
            if let Some(minimum) = world.minimum {
                maps.apply_minimum(minimum, grid.points.len());
            }
            maps.encode(face, &grid, self.extra, self.range)
        })?;
        Ok(store(self.bsp, maps))
    }
}

impl World {
    pub fn normalize_colours(&mut self) -> Result<(), String> {
        println!("\nChecking all light sources for potential effectiveness...");
        let mut total = 0;
        for light in &mut self.lights {
            let [r, g, b] = light.colour;
            if r == g && g == b {
                light.colour = [255, 225, 200];
                continue;
            }
            total += 1;
            let max = r.max(g).max(b).max(0);
            if max != 255 && max != 0 {
                light.colour = light.colour.map(|c| c.wrapping_mul(275) / max);
            }
        }
        println!("- {} extra light sources were colored by texture lighting", total - self.num_coloured);
        println!("- A total of {total} light sources out of {} have now been colored", self.num_lights);
        if total < self.num_lights / 4 {
            println!("num_colors < num_lights / 4, don't expect a good result");
        }
        if total == 0 {
            return Err("This BSP contains no light color modifying data!".into());
        }
        Ok(())
    }
}

#[derive(Default, Clone, Copy)]
struct Sample {
    intensity: f64,
    colour: Point,
}

#[derive(Default)]
struct Maps {
    styles: [i32; 4],
    count: usize,
    samples: [Vec<Sample>; 4],
}

impl Maps {
    fn add(&mut self, light: &Light, grid: &Grid, trace: &Trace<true>) {
        let slot = self.styles[..self.count].iter().position(|&s| s == light.style)
            .unwrap_or(self.count);
        let samples = &mut self.samples[slot];
        if slot == self.count {
            if samples.is_empty() {
                samples.resize(grid.points.len(), Sample::default());
            } else {
                // Tyrlite resets the base lightmap only when retrying a style
                // that did not hit, even with four samples per texel (-extra).
                samples[..grid.width * grid.height].fill(Sample::default());
            }
        }
        let mut hit = false;
        for (&point, sample) in grid.points.iter().zip(samples) {
            let Some(brightness) = light.brightness(trace, point) else { continue };
            let incoming = normalize(sub(light.origin, point));
            let [x, y, z] = incoming;
            if light.direction.is_some_and(|[a, b, c]| (a * x + c * z) + b * y > light.cutoff) {
                continue;
            }
            // Preserve the release tool's grouping: the rounded sums and
            // reciprocal matter even for the brightest channel after scaling.
            let [nx, ny, nz] = grid.normal;
            let cosine_offset = (x * nx + y * ny) + (z * nz - 1.0);
            let add = brightness * (1.0 + 0.5 * cosine_offset);
            sample.intensity = (sample.intensity + add).min(255.0);
            hit |= sample.intensity.abs() >= 2.0;
            let scale = add * (1.0 / 255.0);
            for (c, value) in sample.colour.iter_mut().zip(light.colour) {
                *c += scale * f64::from(value);
            }
        }
        if hit && slot == self.count {
            // The last slot is reserved for minimum lighting.
            if slot == self.styles.len() - 1 {
                println!("WARNING: Too many light styles on a face");
            } else {
                self.styles[slot] = light.style;
                self.count += 1;
            }
        }
    }

    fn apply_minimum(&mut self, (level, colour): (f64, Point), size: usize) {
        if let Some(slot) = self.styles[..self.count].iter().position(|&s| s == 0) {
            let minimum = colour.map(|c| c * (level * (1.0 / 255.0)));
            for sample in &mut self.samples[slot] {
                for (value, min) in sample.colour.iter_mut().zip(minimum) {
                    *value = value.max(min);
                }
            }
        } else {
            let minimum = colour.map(|c| level * (c * (1.0 / 255.0)));
            let samples = &mut self.samples[self.count];
            samples.clear();
            samples.resize(size, Sample { intensity: 0.0, colour: minimum });
            self.styles[self.count] = 0;
            self.count += 1;
        }
    }

    fn encode(&self, face: &Face, grid: &Grid, extra: bool, range: f32) -> Result<Option<FaceLit>, String> {
        let styles = &self.styles[..self.count];
        if styles.contains(&255) {
            return Err("Wrote empty lightmap".into());
        }
        let slots = face.styles.iter().take_while(|&&s| s != 255);
        let size = grid.width * grid.height;
        let mut result = FaceLit { size, mask: 0, pixels: Vec::new() };
        for (k, &style) in slots.enumerate() {
            let Some(slot) = styles.iter().position(|&s| s == i32::from(style)) else { continue };
            let samples = &self.samples[slot];
            result.mask |= 1 << k;
            result.pixels.reserve(size);
            if extra {
                let w = grid.width * 2;
                for rows in samples.chunks_exact(w * 2) {
                    for s in (0..w).step_by(2) {
                        let average = std::array::from_fn(|c| {
                            let diagonal = rows[s].colour[c] + rows[w + s + 1].colour[c];
                            let opposite = rows[s + 1].colour[c] + rows[w + s].colour[c];
                            (diagonal + opposite) * 0.25
                        });
                        result.pixels.push(rgb(average, range));
                    }
                }
            } else {
                result.pixels.extend(samples.iter().map(|s| rgb(s.colour, range)));
            }
        }
        Ok((result.mask != 0).then_some(result))
    }
}

fn rgb(colour: Point, range: f32) -> [u8; 3] {
    let scaled = colour.map(|c| (c * f64::from(range)).max(0.0));
    let max = scaled[0].max(scaled[1]).max(scaled[2]);
    // Scale all channels together to preserve hue under bright lights.
    let factor = if max > 255.0 { 255.0 / max } else { 1.0 };
    scaled.map(|c| (c * factor) as u8)
}

struct FaceLit {
    size: usize,
    mask: u8,
    pixels: Vec<[u8; 3]>, // Only the lit slots, in BSP style order.
}

/// The next distinct lightofs bounds the current face. Shared offsets use
/// face order, so the higher face wins on exactly the samples it wrote.
fn store(bsp: &Bsp, maps: Vec<Option<FaceLit>>) -> Vec<[u8; 3]> {
    let mut output: Vec<_> = bsp.lighting.iter().map(|&grey| [grey; 3]).collect();
    let mut order: Vec<_> = bsp.faces.iter().enumerate()
        .map(|(i, face)| (face.lightofs as usize, i))
        .filter(|&(offset, _)| offset < output.len()).collect();
    order.sort_unstable();
    let mut end = output.len();
    for group in order.chunk_by(|a, b| a.0 == b.0).rev() {
        let start = group[0].0;
        for &(_, i) in group {
            let Some(map) = &maps[i] else { continue };
            let mut src = map.pixels.chunks_exact(map.size);
            for (slot, target) in output[start..end].chunks_mut(map.size).take(4).enumerate() {
                if map.mask & (1 << slot) != 0 {
                    target.copy_from_slice(&src.next().unwrap()[..target.len()]);
                }
            }
        }
        end = start;
    }
    output
}
