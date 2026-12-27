// SPDX-License-Identifier: GPL-2.0-or-later
// HexenC program records and instruction tables from common/pr_comp.h,
// utils/{hcc,dcc}/{pr_comp,hcc}.c and utils/dcc/dcc.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 1997 Eric Hobbs <elhobbs@comcast.net>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//! Wire numbers are shared, but DHCC uses different operator names and types.

const SPECIAL_ASSIGN_OP: i32 = 500;
pub const OP_DONE: u16 = 0;
pub const OP_MUL_F: u16 = 1;
pub const OP_MUL_V: u16 = 2;
pub const OP_MUL_FV: u16 = 3;
pub const OP_MUL_VF: u16 = 4;
pub const OP_DIV_F: u16 = 5;
pub const OP_ADD_F: u16 = 6;
pub const OP_ADD_V: u16 = 7;
pub const OP_SUB_F: u16 = 8;
pub const OP_SUB_V: u16 = 9;
pub const OP_EQ_F: u16 = 10;
pub const OP_EQ_V: u16 = 11;
pub const OP_EQ_S: u16 = 12;
pub const OP_EQ_E: u16 = 13;
pub const OP_EQ_FNC: u16 = 14;
pub const OP_NE_F: u16 = 15;
pub const OP_NE_V: u16 = 16;
pub const OP_NE_S: u16 = 17;
pub const OP_NE_E: u16 = 18;
pub const OP_NE_FNC: u16 = 19;
pub const OP_LE: u16 = 20;
pub const OP_GE: u16 = 21;
pub const OP_LT: u16 = 22;
pub const OP_GT: u16 = 23;
pub const OP_LOAD_F: u16 = 24;
pub const OP_LOAD_V: u16 = 25;
pub const OP_LOAD_S: u16 = 26;
pub const OP_LOAD_ENT: u16 = 27;
pub const OP_LOAD_FLD: u16 = 28;
pub const OP_LOAD_FNC: u16 = 29;
pub const OP_ADDRESS: u16 = 30;
pub const OP_STORE_F: u16 = 31;
pub const OP_STORE_V: u16 = 32;
pub const OP_STORE_S: u16 = 33;
pub const OP_STORE_ENT: u16 = 34;
pub const OP_STORE_FLD: u16 = 35;
pub const OP_STORE_FNC: u16 = 36;
pub const OP_STOREP_F: u16 = 37;
pub const OP_STOREP_V: u16 = 38;
pub const OP_STOREP_S: u16 = 39;
pub const OP_STOREP_ENT: u16 = 40;
pub const OP_STOREP_FLD: u16 = 41;
pub const OP_STOREP_FNC: u16 = 42;
pub const OP_RETURN: u16 = 43;
pub const OP_NOT_F: u16 = 44;
pub const OP_NOT_V: u16 = 45;
pub const OP_NOT_S: u16 = 46;
pub const OP_NOT_ENT: u16 = 47;
pub const OP_NOT_FNC: u16 = 48;
pub const OP_IF: u16 = 49;
pub const OP_IFNOT: u16 = 50;
pub const OP_CALL0: u16 = 51;
pub const OP_CALL1: u16 = 52;
pub const OP_CALL2: u16 = 53;
pub const OP_CALL3: u16 = 54;
pub const OP_CALL4: u16 = 55;
pub const OP_CALL5: u16 = 56;
pub const OP_CALL6: u16 = 57;
pub const OP_CALL7: u16 = 58;
pub const OP_CALL8: u16 = 59;
pub const OP_STATE: u16 = 60;
pub const OP_GOTO: u16 = 61;
pub const OP_AND: u16 = 62;
pub const OP_OR: u16 = 63;
pub const OP_BITAND: u16 = 64;
pub const OP_BITOR: u16 = 65;
pub const OP_MULSTORE_F: u16 = 66;
pub const OP_MULSTORE_V: u16 = 67;
pub const OP_MULSTOREP_F: u16 = 68;
pub const OP_MULSTOREP_V: u16 = 69;
pub const OP_DIVSTORE_F: u16 = 70;
pub const OP_DIVSTOREP_F: u16 = 71;
pub const OP_ADDSTORE_F: u16 = 72;
pub const OP_ADDSTORE_V: u16 = 73;
pub const OP_ADDSTOREP_F: u16 = 74;
pub const OP_ADDSTOREP_V: u16 = 75;
pub const OP_SUBSTORE_F: u16 = 76;
pub const OP_SUBSTORE_V: u16 = 77;
pub const OP_SUBSTOREP_F: u16 = 78;
pub const OP_SUBSTOREP_V: u16 = 79;
pub const OP_FETCH_GBL_F: u16 = 80;
pub const OP_FETCH_GBL_V: u16 = 81;
pub const OP_FETCH_GBL_S: u16 = 82;
pub const OP_FETCH_GBL_E: u16 = 83;
pub const OP_FETCH_GBL_FNC: u16 = 84;
pub const OP_CSTATE: u16 = 85;
pub const OP_CWSTATE: u16 = 86;
pub const OP_THINKTIME: u16 = 87;
pub const OP_BITSET: u16 = 88;
pub const OP_BITSETP: u16 = 89;
pub const OP_BITCLR: u16 = 90;
pub const OP_BITCLRP: u16 = 91;
pub const OP_RAND0: u16 = 92;
pub const OP_RAND1: u16 = 93;
pub const OP_RAND2: u16 = 94;
pub const OP_RANDV0: u16 = 95;
pub const OP_RANDV1: u16 = 96;
pub const OP_RANDV2: u16 = 97;
pub const OP_SWITCH_F: u16 = 98;
pub const OP_SWITCH_V: u16 = 99;
pub const OP_SWITCH_S: u16 = 100;
pub const OP_SWITCH_E: u16 = 101;
pub const OP_SWITCH_FNC: u16 = 102;
pub const OP_CASE: u16 = 103;
pub const OP_CASERANGE: u16 = 104;

#[derive(Clone, Copy, Debug)]
pub struct Opcode {
    pub name: &'static str,
    pub opname: &'static str,
    pub priority: i32,
    pub right_associative: bool,
    // ev_void through ev_pointer in pr_comp.h order.
    pub type_a: i32,
    pub type_b: i32,
    pub type_c: i32,
    pub token: i32,
}
macro_rules! op {
    ($name:expr, $op:expr, $priority:expr, $right:expr, $a:expr, $b:expr, $c:expr, $token:expr) => {
        Opcode {
            name: $name,
            opname: $op,
            priority: $priority,
            right_associative: $right,
            type_a: $a,
            type_b: $b,
            type_c: $c,
            token: $token,
        }
    };
}

#[rustfmt::skip]
pub static HCC_OPS:[Opcode; 105] = [
    op!("<DONE>", "DONE", -1, false, 4, 5, 0, 0),
    op!("*", "MUL_F", 2, false, 2, 2, 2, 1),
    op!("*", "MUL_V", 2, false, 3, 3, 2, 1),
    op!("*", "MUL_FV", 2, false, 2, 3, 3, 1),
    op!("*", "MUL_VF", 2, false, 3, 2, 3, 1),
    op!("/", "DIV", 2, false, 2, 2, 2, 2),
    op!("+", "ADD_F", 3, false, 2, 2, 2, 3),
    op!("+", "ADD_V", 3, false, 3, 3, 3, 3),
    op!("-", "SUB_F", 3, false, 2, 2, 2, 4),
    op!("-", "SUB_V", 3, false, 3, 3, 3, 4),
    op!("==", "EQ_F", 4, false, 2, 2, 2, 5),
    op!("==", "EQ_V", 4, false, 3, 3, 2, 5),
    op!("==", "EQ_S", 4, false, 1, 1, 2, 5),
    op!("==", "EQ_E", 4, false, 4, 4, 2, 5),
    op!("==", "EQ_FNC", 4, false, 6, 6, 2, 5),
    op!("!=", "NE_F", 4, false, 2, 2, 2, 6),
    op!("!=", "NE_V", 4, false, 3, 3, 2, 6),
    op!("!=", "NE_S", 4, false, 1, 1, 2, 6),
    op!("!=", "NE_E", 4, false, 4, 4, 2, 6),
    op!("!=", "NE_FNC", 4, false, 6, 6, 2, 6),
    op!("<=", "LE", 4, false, 2, 2, 2, 7),
    op!(">=", "GE", 4, false, 2, 2, 2, 8),
    op!("<", "LT", 4, false, 2, 2, 2, 9),
    op!(">", "GT", 4, false, 2, 2, 2, 10),
    op!(".", "INDIRECT", 1, false, 4, 5, 2, 11),
    op!(".", "INDIRECT", 1, false, 4, 5, 3, 11),
    op!(".", "INDIRECT", 1, false, 4, 5, 1, 11),
    op!(".", "INDIRECT", 1, false, 4, 5, 4, 11),
    op!(".", "INDIRECT", 1, false, 4, 5, 5, 11),
    op!(".", "INDIRECT", 1, false, 4, 5, 6, 11),
    op!(".", "ADDRESS", 1, false, 4, 5, 7, 11),
    op!("=", "STORE_F", 5, true, 2, 2, 2, 12),
    op!("=", "STORE_V", 5, true, 3, 3, 3, 12),
    op!("=", "STORE_S", 5, true, 1, 1, 1, 12),
    op!("=", "STORE_ENT", 5, true, 4, 4, 4, 12),
    op!("=", "STORE_FLD", 5, true, 5, 5, 5, 12),
    op!("=", "STORE_FNC", 5, true, 6, 6, 6, 12),
    op!("=", "STOREP_F", 5, true, 7, 2, 2, 12),
    op!("=", "STOREP_V", 5, true, 7, 3, 3, 12),
    op!("=", "STOREP_S", 5, true, 7, 1, 1, 12),
    op!("=", "STOREP_ENT", 5, true, 7, 4, 4, 12),
    op!("=", "STOREP_FLD", 5, true, 7, 5, 5, 12),
    op!("=", "STOREP_FNC", 5, true, 7, 6, 6, 12),
    op!("<RETURN>", "RETURN", -1, false, 0, 0, 0, 13),
    op!("!", "NOT_F", -1, false, 2, 0, 2, 14),
    op!("!", "NOT_V", -1, false, 3, 0, 2, 14),
    op!("!", "NOT_S", -1, false, 3, 0, 2, 14),
    op!("!", "NOT_ENT", -1, false, 4, 0, 2, 14),
    op!("!", "NOT_FNC", -1, false, 6, 0, 2, 14),
    op!("<IF>", "IF", -1, false, 2, 2, 0, 15),
    op!("<IFNOT>", "IFNOT", -1, false, 2, 2, 0, 16),
    op!("<CALL0>", "CALL0", -1, false, 6, 0, 0, 17),
    op!("<CALL1>", "CALL1", -1, false, 6, 0, 0, 18),
    op!("<CALL2>", "CALL2", -1, false, 6, 0, 0, 19),
    op!("<CALL3>", "CALL3", -1, false, 6, 0, 0, 20),
    op!("<CALL4>", "CALL4", -1, false, 6, 0, 0, 21),
    op!("<CALL5>", "CALL5", -1, false, 6, 0, 0, 22),
    op!("<CALL6>", "CALL6", -1, false, 6, 0, 0, 23),
    op!("<CALL7>", "CALL7", -1, false, 6, 0, 0, 24),
    op!("<CALL8>", "CALL8", -1, false, 6, 0, 0, 25),
    op!("<STATE>", "STATE", -1, false, 2, 2, 0, 26),
    op!("<GOTO>", "GOTO", -1, false, 2, 0, 0, 27),
    op!("&&", "AND", 6, false, 2, 2, 2, 28),
    op!("||", "OR", 6, false, 2, 2, 2, 29),
    op!("&", "BITAND", 2, false, 2, 2, 2, 30),
    op!("|", "BITOR", 2, false, 2, 2, 2, 31),
    op!("*=", "MULSTORE_F", 5, true, 2, 2, 2, 32+SPECIAL_ASSIGN_OP),
    op!("*=", "MULSTORE_V", 5, true, 3, 2, 3, 32+SPECIAL_ASSIGN_OP),
    op!("*=", "MULSTOREP_F", 5, true, 7, 2, 2, 32+SPECIAL_ASSIGN_OP),
    op!("*=", "MULSTOREP_V", 5, true, 7, 2, 3, 32+SPECIAL_ASSIGN_OP),
    op!("/=", "DIVSTORE_F", 5, true, 2, 2, 2, 33+SPECIAL_ASSIGN_OP),
    op!("/=", "DIVSTOREP_F", 5, true, 7, 2, 2, 33+SPECIAL_ASSIGN_OP),
    op!("+=", "ADDSTORE_F", 5, true, 2, 2, 2, 34+SPECIAL_ASSIGN_OP),
    op!("+=", "ADDSTORE_V", 5, true, 3, 3, 3, 34+SPECIAL_ASSIGN_OP),
    op!("+=", "ADDSTOREP_F", 5, true, 7, 2, 2, 34+SPECIAL_ASSIGN_OP),
    op!("+=", "ADDSTOREP_V", 5, true, 7, 3, 3, 34+SPECIAL_ASSIGN_OP),
    op!("-=", "SUBSTORE_F", 5, true, 2, 2, 2, 35+SPECIAL_ASSIGN_OP),
    op!("-=", "SUBSTORE_V", 5, true, 3, 3, 3, 35+SPECIAL_ASSIGN_OP),
    op!("-=", "SUBSTOREP_F", 5, true, 7, 2, 2, 35+SPECIAL_ASSIGN_OP),
    op!("-=", "SUBSTOREP_V", 5, true, 7, 3, 3, 35+SPECIAL_ASSIGN_OP),
    op!("<FETCH_GBL_F>", "FETCH_GBL_F", -1, false, 2, 2, 2, 36),
    op!("<FETCH_GBL_V>", "FETCH_GBL_V", -1, false, 3, 2, 3, 36),
    op!("<FETCH_GBL_S>", "FETCH_GBL_S", -1, false, 1, 2, 1, 36),
    op!("<FETCH_GBL_E>", "FETCH_GBL_E", -1, false, 4, 2, 4, 36),
    op!("<FETCH_GBL_FNC>", "FETCH_GBL_FNC", -1, false, 6, 2, 6, 36),
    op!("<CSTATE>", "CSTATE", -1, false, 2, 2, 0, 37),
    op!("<CWSTATE>", "CWSTATE", -1, false, 2, 2, 0, 38),
    op!("<THINKTIME>", "THINKTIME", -1, false, 4, 2, 0, 39),
    op!("(+)", "BITSET", 5, true, 2, 2, 2, 40),
    op!("(+)", "BITSETP", 5, true, 7, 2, 2, 40),
    op!("(-)", "BITCLR", 5, true, 2, 2, 2, 41),
    op!("(-)", "BITCLRP", 5, true, 7, 2, 2, 41),
    op!("<RAND0>", "RAND0", -1, false, 0, 0, 0, 42),
    op!("<RAND1>", "RAND1", -1, false, 2, 0, 0, 43),
    op!("<RAND2>", "RAND2", -1, false, 2, 2, 0, 44),
    op!("<RANDV0>", "RANDV0", -1, false, 0, 0, 0, 42),
    op!("<RANDV1>", "RANDV1", -1, false, 3, 0, 0, 43),
    op!("<RANDV2>", "RANDV2", -1, false, 3, 3, 0, 44),
    op!("<SWITCH_F>", "SWITCH_F", -1, false, 0, 0, 0, 45),
    op!("<SWITCH_V>", "SWITCH_V", -1, false, 0, 0, 0, 46),
    op!("<SWITCH_S>", "SWITCH_S", -1, false, 0, 0, 0, 47),
    op!("<SWITCH_E>", "SWITCH_E", -1, false, 0, 0, 0, 48),
    op!("<SWITCH_FNC>", "SWITCH_FNC", -1, false, 0, 0, 0, 49),
    op!("<CASE>", "CASE", -1, false, 0, 0, 0, 50),
    op!("<CASERANGE>", "CASERANGE", -1, false, 0, 0, 0, 51),
];

#[rustfmt::skip]
pub static DHCC_OPS:[Opcode; 98] = [
    op!("<DONE>", "DONE", -1, false, 4, 5, 0, 0),
    op!("*", "MUL_F", 2, false, 2, 2, 2, 0),
    op!("*", "MUL_V", 2, false, 3, 3, 2, 0),
    op!("*", "MUL_FV", 2, false, 2, 3, 3, 0),
    op!("*", "MUL_VF", 2, false, 3, 2, 3, 0),
    op!("/", "DIV", 2, false, 2, 2, 2, 0),
    op!("+", "ADD_F", 3, false, 2, 2, 2, 0),
    op!("+", "ADD_V", 3, false, 3, 3, 3, 0),
    op!("-", "SUB_F", 3, false, 2, 2, 2, 0),
    op!("-", "SUB_V", 3, false, 3, 3, 3, 0),
    op!("==", "EQ_F", 4, false, 2, 2, 2, 0),
    op!("==", "EQ_V", 4, false, 3, 3, 2, 0),
    op!("==", "EQ_S", 4, false, 1, 1, 2, 0),
    op!("==", "EQ_E", 4, false, 4, 4, 2, 0),
    op!("==", "EQ_FNC", 4, false, 6, 6, 2, 0),
    op!("!=", "NE_F", 4, false, 2, 2, 2, 0),
    op!("!=", "NE_V", 4, false, 3, 3, 2, 0),
    op!("!=", "NE_S", 4, false, 1, 1, 2, 0),
    op!("!=", "NE_E", 4, false, 4, 4, 2, 0),
    op!("!=", "NE_FNC", 4, false, 6, 6, 2, 0),
    op!("<=", "LE", 4, false, 2, 2, 2, 0),
    op!(">=", "GE", 4, false, 2, 2, 2, 0),
    op!("<", "LT", 4, false, 2, 2, 2, 0),
    op!(">", "GT", 4, false, 2, 2, 2, 0),
    op!(".", "INDIRECT", 1, false, 4, 5, 2, 0),
    op!(".", "INDIRECT", 1, false, 4, 5, 3, 0),
    op!(".", "INDIRECT", 1, false, 4, 5, 1, 0),
    op!(".", "INDIRECT", 1, false, 4, 5, 4, 0),
    op!(".", "INDIRECT", 1, false, 4, 5, 5, 0),
    op!(".", "INDIRECT", 1, false, 4, 5, 6, 0),
    op!(".", "ADDRESS", 1, false, 4, 5, 7, 0),
    op!("=", "STORE_F", 5, true, 2, 2, 2, 0),
    op!("=", "STORE_V", 5, true, 3, 3, 3, 0),
    op!("=", "STORE_S", 5, true, 1, 1, 1, 0),
    op!("=", "STORE_ENT", 5, true, 4, 4, 4, 0),
    op!("=", "STORE_FLD", 5, true, 5, 5, 5, 0),
    op!("=", "STORE_FNC", 5, true, 6, 6, 6, 0),
    op!("=", "STOREP_F", 5, true, 7, 2, 2, 0),
    op!("=", "STOREP_V", 5, true, 7, 3, 3, 0),
    op!("=", "STOREP_S", 5, true, 7, 1, 1, 0),
    op!("=", "STOREP_ENT", 5, true, 7, 4, 4, 0),
    op!("=", "STOREP_FLD", 5, true, 7, 5, 5, 0),
    op!("=", "STOREP_FNC", 5, true, 7, 6, 6, 0),
    op!("<RETURN>", "RETURN", -1, false, 0, 0, 0, 0),
    op!("!", "NOT_F", -1, false, 2, 0, 2, 0),
    op!("!", "NOT_V", -1, false, 3, 0, 2, 0),
    op!("!", "NOT_S", -1, false, 3, 0, 2, 0),
    op!("!", "NOT_ENT", -1, false, 4, 0, 2, 0),
    op!("!", "NOT_FNC", -1, false, 6, 0, 2, 0),
    op!("<IF>", "IF", -1, false, 2, 2, 0, 0),
    op!("<IFNOT>", "IFNOT", -1, false, 2, 2, 0, 0),
    op!("<CALL0>", "CALL0", -1, false, 6, 0, 0, 0),
    op!("<CALL1>", "CALL1", -1, false, 6, 0, 0, 0),
    op!("<CALL2>", "CALL2", -1, false, 6, 0, 0, 0),
    op!("<CALL3>", "CALL3", -1, false, 6, 0, 0, 0),
    op!("<CALL4>", "CALL4", -1, false, 6, 0, 0, 0),
    op!("<CALL5>", "CALL5", -1, false, 6, 0, 0, 0),
    op!("<CALL6>", "CALL6", -1, false, 6, 0, 0, 0),
    op!("<CALL7>", "CALL7", -1, false, 6, 0, 0, 0),
    op!("<CALL8>", "CALL8", -1, false, 6, 0, 0, 0),
    op!("<STATE>", "STATE", -1, false, 2, 2, 0, 0),
    op!("<GOTO>", "GOTO", -1, false, 2, 0, 0, 0),
    op!("&&", "AND", 6, false, 2, 2, 2, 0),
    op!("||", "OR", 6, false, 2, 2, 2, 0),
    op!("&", "BITAND", 2, false, 2, 2, 2, 0),
    op!("|", "BITOR", 2, false, 2, 2, 2, 0),
    op!("*=", "MUL_E_FF", 5, true, 2, 2, 2, 0),
    op!("*=", "MUL_E_FV", 5, true, 3, 2, 3, 0),
    op!("*=", "MULP_E_FV", 5, true, 7, 2, 2, 0),
    op!("<UNKNOWN>", "<UNKNOWN>", 3, false, 0, 0, 2, 0),
    op!("/=", "DIV_E_FF", 5, true, 2, 2, 2, 0),
    op!("/=", "DIVP_E_FF", 5, true, 7, 2, 2, 0),
    op!("+=", "ADD_E_FF", 5, true, 2, 2, 2, 0),
    op!("+=", "ADD_E_VV", 5, true, 3, 3, 3, 0),
    op!("+=", "ADDP_E_FF", 5, true, 7, 2, 2, 0),
    op!("+=", "SUBP_E_VV", 5, true, 7, 3, 3, 0),
    op!("-=", "SUB_E_FF", 5, true, 2, 2, 2, 0),
    op!("-=", "SUB_E_VV", 5, true, 3, 3, 3, 0),
    op!("-=", "SUBP_E_FF", 5, true, 7, 2, 2, 0),
    op!("-=", "SUBP_E_VV", 5, true, 7, 3, 3, 0),
    op!("->", "ADDRESS", 3, false, 2, 2, 2, 0),
    op!("->", "ADDRESS", 3, false, 3, 2, 3, 0),
    op!("<UNKNOWN>", "<UNKNOWN>", 5, true, 0, 0, 0, 0),
    op!("<UNKNOWN>", "<UNKNOWN>", 5, true, 0, 0, 0, 0),
    op!("<UNKNOWN>", "<UNKNOWN>", 3, true, 0, 0, 0, 0),
    op!("<SETFRAME>", "SET_FRAME", -1, false, 2, 2, 2, 0),
    op!("<UNKNOWN>", "<UNKNOWN>", 3, true, 7, 2, 2, 0),
    op!("<SETTHINK>", "SET_THINKTIME", -1, false, 4, 2, 0, 0),
    op!("|=", "BITOR_E_FF", 5, true, 2, 2, 2, 0),
    op!("|=", "BITORP_E_FF", 5, true, 7, 2, 2, 0),
    op!("^=", "XOR_E_FF", 5, true, 2, 2, 2, 0),
    op!("^=", "XORP_E_FF", 5, true, 7, 2, 2, 0),
    op!(":>", "RANDOMf", 3, false, 2, 2, 2, 0),
    op!(":>", "RANDOMf", 3, false, 2, 2, 2, 0),
    op!(":", "RANDOMf", 3, false, 2, 2, 2, 0),
    op!(":>", "RANDOMv", 3, false, 2, 2, 2, 0),
    op!(":>", "RANDOMv", 3, false, 3, 3, 3, 0),
    op!(":", "RANDOMv", 3, false, 3, 3, 3, 0),
];
