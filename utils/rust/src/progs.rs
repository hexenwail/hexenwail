// SPDX-License-Identifier: GPL-2.0-or-later
// HexenC program records and instruction tables from common/pr_comp.h,
// utils/{hcc,dcc}/{pr_comp,hcc}.c and utils/dcc/dcc.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 1997 Eric Hobbs <elhobbs@comcast.net>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

pub mod opcodes;
pub use opcodes::*;

#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct Statement {
    pub op: u16,
    pub a: i32,
    pub b: i32,
    pub c: i32,
}

#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct Def {
    pub typ: u16,
    pub ofs: i32,
    pub s_name: i32,
}

#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct Function {
    pub first_statement: i32,
    pub parm_start: i32,
    pub locals: i32,
    pub profile: i32,
    pub s_name: i32,
    pub s_file: i32,
    pub numparms: i32,
    pub parm_size: [u8; 8],
}

#[derive(Debug, Default, Clone, PartialEq, Eq)]
pub struct Program {
    pub version: i32,
    pub crc: i32,
    pub entityfields: i32,
    pub statements: Vec<Statement>,
    pub functions: Vec<Function>,
    pub globaldefs: Vec<Def>,
    pub fielddefs: Vec<Def>,
    pub globals: Vec<i32>,
    pub strings: Vec<u8>,
}

const HEADER_SIZE: usize = 15 * 4;
const TAIL_LIMIT: i32 = 262144;
const V6_ERROR: &str = "Can not output version 6 progs: v6 limitations not complied with.";

fn int(b: &[u8]) -> i32 {
    i32::from_le_bytes(b[..4].try_into().unwrap())
}
fn short(b: &[u8]) -> u16 {
    u16::from_le_bytes(b[..2].try_into().unwrap())
}

impl Program {
    /// Calls and returns read three words even for scalars. A trailing builtin
    /// allocates no locals but still needs its entire declared argument range.
    pub fn reserve_global_tail(&mut self) -> Result<(), String> {
        let mut need = self.globals.len() as i32 + 2;
        for f in self.functions.iter().skip(1) {
            let args: i32 = f
                .parm_size
                .iter()
                .take(f.numparms.clamp(0, 8) as usize)
                .map(|&size| i32::from(size))
                .sum();
            need = need.max(f.parm_start.saturating_add(args.max(f.locals)));
        }
        if need > TAIL_LIMIT {
            return Err("Too many registers: no room for the global tail".into());
        }
        self.globals.resize(need as usize, 0);
        Ok(())
    }

    pub fn select_version(&self, requested: i32) -> Result<i32, String> {
        match requested {
            7 => return Ok(7),
            -1 | 6 => (),
            _ => return Err(format!("Unsupported progs version {requested}")),
        }
        if self.globals.len() >= 65536 {
            println!("Too many registers: version 6 output not possible.");
        } else if self.statements.iter().any(|s| {
            [s.a, s.b, s.c]
                .iter()
                .any(|n| !(-32768..=65535).contains(n))
        }) {
            println!("Can't generate v6stmts due to incompatible a/b/c values.");
        } else if self
            .globaldefs
            .iter()
            .chain(&self.fielddefs)
            .any(|d| u16::try_from(d.ofs).is_err())
        {
            println!("Can't generate v6defs due to incompatible ofs values.");
        } else {
            return Ok(6);
        }
        if requested == 6 {
            Err(V6_ERROR.into())
        } else {
            Ok(7)
        }
    }

    pub fn string(&self, ofs: i32) -> &[u8] {
        let tail = self.strings.get(ofs as usize..).unwrap_or_default();
        tail.split(|&b| b == 0).next().unwrap()
    }

    /// The order in the directory is not the physical order. The string table
    /// already includes its alignment bytes, and globals retain raw float bits.
    pub fn encode(&self) -> Result<Vec<u8>, String> {
        let wide = match self.version {
            6 => false,
            7 => true,
            v => return Err(format!("Unsupported progs version {v}")),
        };
        if !wide && self.globals.len() >= 65536 {
            return Err(V6_ERROR.into());
        }
        let stride = if wide { 16 } else { 8 };
        let defsize = if wide { 12 } else { 8 };
        let size = HEADER_SIZE
            + self.strings.len()
            + self.statements.len() * stride
            + self.functions.len() * 36
            + (self.globaldefs.len() + self.fielddefs.len()) * defsize
            + self.globals.len() * 4;
        if size > i32::MAX as usize {
            return Err("Program too large".into());
        }
        let mut out = Vec::with_capacity(size);
        out.resize(HEADER_SIZE, 0);
        let mut header = [0i32; 15];
        header[0] = self.version;
        header[1] = self.crc;
        header[14] = self.entityfields;
        let mut table = |index: usize, offset: usize, count: usize| {
            header[index] = offset as i32;
            header[index + 1] = count as i32;
        };
        table(10, out.len(), self.strings.len());
        out.extend_from_slice(&self.strings);
        table(2, out.len(), self.statements.len());
        for s in &self.statements {
            if wide {
                out.extend([0, 0]);
            }
            out.extend(s.op.to_le_bytes());
            for value in [s.a, s.b, s.c] {
                if wide {
                    out.extend(value.to_le_bytes());
                } else if (-32768..=65535).contains(&value) {
                    out.extend((value as u16).to_le_bytes());
                } else {
                    return Err(V6_ERROR.into());
                }
            }
        }
        table(8, out.len(), self.functions.len());
        for f in &self.functions {
            for value in [
                f.first_statement,
                f.parm_start,
                f.locals,
                f.profile,
                f.s_name,
                f.s_file,
                f.numparms,
            ] {
                out.extend(value.to_le_bytes());
            }
            out.extend(f.parm_size);
        }
        for (index, defs) in [(4, &self.globaldefs), (6, &self.fielddefs)] {
            table(index, out.len(), defs.len());
            for d in defs {
                if wide {
                    out.extend([0, 0]);
                    out.extend(d.typ.to_le_bytes());
                    out.extend(d.ofs.to_le_bytes());
                } else {
                    out.extend(d.typ.to_le_bytes());
                    out.extend(u16::try_from(d.ofs).map_err(|_| V6_ERROR)?.to_le_bytes());
                }
                out.extend(d.s_name.to_le_bytes());
            }
        }
        table(12, out.len(), self.globals.len());
        for value in &self.globals {
            out.extend(value.to_le_bytes());
        }
        for (dest, value) in out[..HEADER_SIZE].chunks_exact_mut(4).zip(header) {
            dest.copy_from_slice(&value.to_le_bytes());
        }
        Ok(out)
    }

    /// DHCC widens *all* v6 operand words as unsigned; individual instructions
    /// interpret their relative branches, not this common directory reader.
    pub fn decode(data: &[u8]) -> Result<Self, String> {
        if data.len() < HEADER_SIZE {
            return Err("Incomplete progs header".into());
        }
        let header: [i32; 15] = std::array::from_fn(|i| int(&data[i * 4..]));
        let wide = match header[0] {
            6 => false,
            7 => true,
            v => return Err(format!("Unsupported progs version {v}")),
        };
        let section = |i: usize, stride: usize| {
            let count = header[i + 1] as usize;
            count
                .checked_mul(stride)
                .and_then(|len| data.get(header[i] as usize..)?.get(..len))
                .ok_or_else(|| format!("Progs section at header word {i} outside file"))
        };
        let records = |i, stride| section(i, stride).map(|part| part.chunks_exact(stride));
        let defs = |i| -> Result<Vec<Def>, String> {
            Ok(records(i, if wide { 12 } else { 8 })?
                .map(|r| Def {
                    typ: short(&r[if wide { 2 } else { 0 }..]),
                    ofs: if wide {
                        int(&r[4..])
                    } else {
                        i32::from(short(&r[2..]))
                    },
                    s_name: int(&r[r.len() - 4..]),
                })
                .collect())
        };
        let statements = records(2, if wide { 16 } else { 8 })?
            .map(|r| {
                let operand = |i: usize| {
                    if wide {
                        int(&r[i * 4..])
                    } else {
                        i32::from(short(&r[i * 2..]))
                    }
                };
                Statement {
                    op: short(&r[if wide { 2 } else { 0 }..]),
                    a: operand(1),
                    b: operand(2),
                    c: operand(3),
                }
            })
            .collect();
        let functions = records(8, 36)?
            .map(|r| Function {
                first_statement: int(r),
                parm_start: int(&r[4..]),
                locals: int(&r[8..]),
                profile: int(&r[12..]),
                s_name: int(&r[16..]),
                s_file: int(&r[20..]),
                numparms: int(&r[24..]),
                parm_size: r[28..].try_into().unwrap(),
            })
            .collect();
        Ok(Self {
            version: header[0],
            crc: header[1],
            entityfields: header[14],
            statements,
            functions,
            globaldefs: defs(4)?,
            fielddefs: defs(6)?,
            strings: section(10, 1)?.to_vec(),
            globals: records(12, 4)?.map(int).collect(),
        })
    }
}
