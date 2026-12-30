// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for engine/hexenworld/shared/huffman.c.
//
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// HexenWorld compresses every packet it sends through this codec: HuffEncode
// on the way out from NET_SendPacket, HuffDecode on the way in, ahead of
// net_message being handed to the message reader.  Two properties of the C
// original shape this port, and both were decided before it was written.
//
// 1. One archive, two allocation paths.  The C picks its tree allocation per
//    target: `USE_HUNKMEM` is 1 for hwsv, which builds the tree once at
//    startup and never frees the hunk under it, and 0 for the integrated
//    client, which defines H2W_INTEGRATED because CL_ClearState ->
//    Host_ClearMemory does Hunk_FreeToLowMark and takes a hunk-allocated tree
//    with it, leaving HuffTree dangling -- the C's own comment says the first
//    sequenced packet then walks freed memory.  This archive is built once and
//    linked into both, so it has to pick one: malloc, for the life of the
//    process, which is what the client path already does and what hwsv's hunk
//    amounts to.  The fixture generator (huffman/tests/gen_fixtures.sh)
//    compiles the C both ways -- with H2W_INTEGRATED and without, stubbing
//    Hunk_AllocName in the second -- and refuses to write a fixture unless the
//    two produce identical bytes, so the choice is shown to be safe rather
//    than asserted.
//
// 2. Out-of-range bit reads on malformed input.  HuffDecode walks the tree
//    with `do { ... } while (tmp->zero)` and bounds only the outer loop, by
//    `tbits = inlen*8 - *in`.  GetBit has no bound of its own, so a crafted
//    `*in` -- and the header byte is attacker-controlled, because net_udp.c
//    runs HuffDecode on whatever arrived on the UDP socket -- sends the
//    decoder reading past the `inlen` bytes the caller declared; with
//    `*in == 0` it reads one byte past and then keeps descending through
//    whatever is there until it happens to land on a leaf.  For the one
//    production caller those bits are not unmapped memory: net_udp.c receives
//    into huffbuff[65536] with recvfrom capped at sizeof(net_message_buffer),
//    so what follows the declared payload is the stale remainder of an earlier
//    packet -- huffbuff is the send buffer too.  That makes the C defined but
//    unspecified there rather than undefined, and there is still no
//    byte-for-byte answer to reproduce, because the result depends on prior
//    traffic.  This module stops decoding at the declared end instead (see the
//    bound in codec::decode), and the fixture pins that case separately: the
//    generator runs the C under a guard page -- a tighter allocation than
//    production, which is what makes the read observable at all -- and records
//    its decode of the same packet with a zero tail, of which this module's
//    bounded result must be a strict prefix (huffman/tests/replay.rs).
//
// HuffEncode batches the C's PutBit writes into words. The rest is literal:
// Masks, GetBit, FindTab,
// BuildTree's tie-breaking and node numbering, the Sys_Error fatal paths, the
// `>= inlen + 1` raw fallback in HuffEncode, and the exact order of the
// maxlen check and the store in HuffDecode.
//
// Residual risk worth naming: the C's tree is built from float arithmetic.
// On a target where the C compiler evaluates float in wider precision (x87 on
// 32-bit x86), `work[minat2]->freq + work[minat1]->freq` can round differently
// from this module's IEEE single addition, which would change a comparison in
// BuildTree and with it the whole tree.  Every build this gate runs is
// x86-64/SSE2, where FLT_EVAL_METHOD is 0 and the two agree.  A new 32-bit
// x86 target would need this checked, not assumed.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_uint, c_void};

// `static const float HuffFreq[256]`, generated from hufffreq.h by build.rs.
include!(concat!(env!("OUT_DIR"), "/hufffreq.rs"));

/// The C's `512 * sizeof(huffnode_t)` allocation: 256 leaves plus 255 internal
/// nodes, with one spare.  HuffTree ends up at index 510.
const HUFF_NODES: usize = 512;

// Replace the private tree's pointers with indices of the same width.
// This keeps the original allocation size, but all traversals are checked
// array accesses and none require pointer provenance or leaf dereferences.
#[repr(C)]
struct HuffNode {
    zero: usize,
    one: usize,
    freq: f32,
    val: u8,
    pad: [u8; 3],
}

/// `hufftab_t`.
#[derive(Clone, Copy)]
#[repr(C)]
struct HuffTab {
    bits: c_uint,
    len: c_int,
}

const _: () = {
    assert!(core::mem::offset_of!(HuffNode, zero) == 0);
    assert!(core::mem::offset_of!(HuffNode, one) == core::mem::size_of::<*mut HuffNode>());
    assert!(core::mem::offset_of!(HuffNode, freq) == 2 * core::mem::size_of::<*mut HuffNode>());
    assert!(core::mem::offset_of!(HuffNode, val) == 2 * core::mem::size_of::<*mut HuffNode>() + 4);
    // Two pointers, a float, val and pad[3], rounded to pointer alignment:
    // 24 bytes on 64-bit targets, 16 on the ILP32 WebAssembly client.
    assert!(
        core::mem::size_of::<HuffNode>()
            == (2 * core::mem::size_of::<*mut HuffNode>() + 8)
                .next_multiple_of(core::mem::align_of::<*mut HuffNode>())
    );
    assert!(core::mem::offset_of!(HuffTab, bits) == 0);
    assert!(core::mem::offset_of!(HuffTab, len) == 4);
    assert!(core::mem::size_of::<HuffTab>() == 8);
};

type Tree = [HuffNode; HUFF_NODES];

// The shipped tree's longest code is ten bits. A zero length leaves a
// longer prefix to the tree walker if the frequency table ever changes.
const PREFIX_BITS: usize = 10;
const PREFIX_COUNT: usize = 1 << PREFIX_BITS;

struct Tables {
    tree: &'static [HuffNode],
    lookup: [HuffTab; 256],
    decode: [(u8, u8); PREFIX_COUNT],
}

// HuffInit runs once during startup; all subsequent users only read.
static mut TABLES: Tables = Tables {
    tree: &[],
    lookup: [HuffTab { bits: 0, len: 0 }; 256],
    decode: [(0, 0); PREFIX_COUNT],
};

/// `static unsigned char const Masks[8]`.
static MASKS: [u8; 8] = [0x1, 0x2, 0x4, 0x8, 0x10, 0x20, 0x40, 0x80];

extern "C" {
    fn Sys_Error(fmt: *const c_char, ...) -> !;
    fn malloc(size: usize) -> *mut c_void;
}

#[forbid(unsafe_code)]
mod codec {
    use super::{c_int, c_uint, HuffTab, Tables, Tree, MASKS, PREFIX_BITS, PREFIX_COUNT};
    use core::ffi::CStr;
    use core::mem::MaybeUninit;

    const NONE: usize = usize::MAX;
    const ROOT: usize = 510;

    fn get_bit(buf: &[u8], pos: usize) -> bool {
        buf[pos / 8] & MASKS[pos % 8] != 0
    }

    fn find_tab(
        tree: &Tree,
        lookup: &mut [HuffTab; 256],
        index: usize,
        len: c_int,
        bits: c_uint,
    ) -> Result<(), &'static CStr> {
        let node = tree.get(index).ok_or(c"no huff node")?;
        if node.zero == NONE {
            lookup[node.val as usize] = HuffTab { len, bits };
            return Ok(());
        }
        if node.one == NONE {
            return Err(c"no one in node");
        }
        if len >= 32 {
            return Err(c"compression screwd");
        }
        find_tab(tree, lookup, node.zero, len + 1, bits << 1)?;
        find_tab(tree, lookup, node.one, len + 1, (bits << 1) | 1)
    }

    pub(super) fn build_tree(
        tables: &mut Tables,
        tree: &'static mut Tree,
        freq: &[f32; 256],
    ) -> Result<(), &'static CStr> {
        let mut work = [NONE; 256];
        for i in 0..256 {
            tree[i].val = i as u8;
            tree[i].freq = freq[i];
            tree[i].zero = NONE;
            tree[i].one = NONE;
            work[i] = i;
        }

        // Exactly 255 merges in work-slot order. Both strict comparisons
        // matter when the two lowest frequencies are tied.
        for index in 256..=ROOT {
            let mut minat1 = NONE;
            let mut minat2 = NONE;
            let mut min1 = 1e30f32;
            let mut min2 = 1e30f32;
            for (j, &slot) in work.iter().enumerate() {
                if slot == NONE {
                    continue;
                }
                let w = &tree[slot];
                if w.freq < min1 {
                    minat2 = minat1;
                    min2 = min1;
                    minat1 = j;
                    min1 = w.freq;
                } else if w.freq < min2 {
                    minat2 = j;
                    min2 = w.freq;
                }
            }
            if minat1 == NONE {
                return Err(c"minat1: %d");
            }
            if minat2 == NONE {
                return Err(c"minat2: %d");
            }
            tree[index].zero = work[minat2];
            tree[index].one = work[minat1];
            tree[index].freq = min2 + min1;
            tree[index].val = 0xff;
            work[minat1] = index;
            work[minat2] = NONE;
        }
        find_tab(tree, &mut tables.lookup, ROOT, 0, 0)?;

        // Low bits arrive first. Each suffix of a short code gives the
        // same symbol; a longer code falls through to the bounded walk.
        for (prefix, entry) in tables.decode.iter_mut().enumerate() {
            let mut node = &tree[ROOT];
            let mut len = 0;
            while len < PREFIX_BITS && node.zero != NONE {
                let child = if prefix & (1 << len) == 0 { node.zero } else { node.one };
                node = &tree[child];
                len += 1;
            }
            *entry = if node.zero == NONE { (node.val, len as u8) } else { (0, 0) };
        }
        tables.tree = tree;
        Ok(())
    }

    pub(super) fn decode(tables: &Tables, input: &[u8], out: &mut [MaybeUninit<u8>]) -> usize {
        let header = input[0];
        let payload = &input[1..];
        let maxlen = out.len();
        if header == 0xff {
            let count = payload.len().min(maxlen);
            for (dest, &byte) in out[..count].iter_mut().zip(payload) {
                dest.write(byte);
            }
            return payload.len();
        }

        let data_bits = payload.len() * 8;
        let tbits = data_bits.saturating_sub(header as usize);
        let mut bits = 0;
        let mut outlen = 0;

        // At bit offset seven a full word still covers a ten-bit prefix.
        // Short tails and the first excess symbol need the bounded walk.
        while bits < tbits && outlen < maxlen {
            let Some(&bytes) = payload[bits >> 3..].first_chunk::<4>() else {
                break;
            };
            let word = u32::from_le_bytes(bytes);
            let prefix = (word >> (bits & 7)) as usize & (PREFIX_COUNT - 1);
            let (symbol, len) = tables.decode[prefix];
            if len == 0 {
                break;
            }
            bits += usize::from(len);
            out[outlen].write(symbol);
            outlen += 1;
        }
        while bits < tbits {
            let mut node = &tables.tree[ROOT];
            while node.zero != NONE {
                // A malformed padding count can leave us mid-code at the
                // physical end. Never complete it from stale packet bytes.
                if bits >= data_bits {
                    return outlen;
                }
                let child = if get_bit(payload, bits) { node.one } else { node.zero };
                node = &tables.tree[child];
                bits += 1;
            }
            outlen += 1;
            if outlen > maxlen {
                return outlen; // count but do not store the first excess symbol
            }
            out[outlen - 1].write(node.val);
        }
        outlen
    }

    // The C encoder has no output-capacity parameter. Emit only the bytes
    // actually touched (including scratch beyond a raw fallback), without a
    // sizing pass or constructing a reference to an assumed maximum span.
    pub(super) fn encode(
        tables: &Tables,
        input: &[u8],
        mut write: impl FnMut(usize, &[u8]),
        previous: impl FnOnce(usize) -> u8,
    ) -> c_int {
        let inlen = input.len() as c_int;
        let mut bitat: c_int = 0;
        let mut pending = 0u64;
        let mut used = 0;
        let mut dst = 1;
        for &symbol in input {
            let tab = tables.lookup[symbol as usize];
            // Fewer than 32 bits remain pending between codes. FindTab
            // bounds each new code by 32 bits, most significant bit first.
            pending = (pending << tab.len) | u64::from(tab.bits);
            used += tab.len;
            bitat += tab.len;
            if used >= 32 {
                used -= 32;
                let word = (pending >> used) as u32;
                write(dst, &word.reverse_bits().to_le_bytes());
                dst += 4;
            }
        }
        if used != 0 {
            let mut tail = (pending as u32).reverse_bits() >> (32 - used);
            while used >= 8 {
                write(dst, &[tail as u8]);
                dst += 1;
                tail >>= 8;
                used -= 8;
            }
            if used != 0 {
                // PutBit preserves the unused high bits of the last byte.
                let byte = (previous(dst) & (0xff << used)) | tail as u8;
                write(dst, &[byte]);
            }
        }
        let outlen = 1 + (bitat + 7) / 8;
        if outlen >= inlen + 1 {
            write(0, &[0xff]);
            if inlen > 0 {
                write(1, input);
            }
            return inlen + 1;
        }
        let padding = (8 * (outlen - 1) - bitat) as u8;
        write(0, &[padding]);
        outlen
    }
}

//============================================================================
// the ABI
//============================================================================

/// `HuffInit` -- called once per process from HWCL_InitNet (cl_hw.c) and
/// HexenWorld's SV_Init (sv_main_hw.rs, sv_main.c's before #469 slice I2).
///
/// # Safety
/// Initialize once on the engine thread, with exclusive access to all
/// codec state including lookup accessors, before processing packets.
#[no_mangle]
pub unsafe extern "C" fn HuffInit() {
    // SAFETY: malloc provides alignment for all node fields. As in the
    // integrated client the tree lives for the process, not on the hunk.
    let base = unsafe { malloc(core::mem::size_of::<Tree>()) }.cast::<Tree>();
    if base.is_null() {
        // SAFETY: fixed NUL-terminated diagnostic with no format arguments.
        unsafe { Sys_Error(c"Failed allocating memory for HuffTree".as_ptr()) };
    }
    // SAFETY: the new allocation fits one Tree. All fields accept zero
    // bits; initialize even padding and the spare node before borrowing.
    unsafe { base.write_bytes(0, 1) };
    // SAFETY: exclusive startup access, fresh non-aliasing tree, no callbacks
    // during construction. Only an immutable tree borrow survives publication.
    let (tables, tree) = unsafe { (&mut *(&raw mut TABLES), &mut *base) };
    let result = codec::build_tree(tables, tree, &HUFF_FREQ);
    if let Err(fmt) = result {
        // SAFETY: all formats are static. The only conversions are %d for
        // either failed minimum search, whose missing-slot sentinel is -1.
        unsafe { Sys_Error(fmt.as_ptr(), -1 as c_int) };
    }
}

/// `HuffDecode`.
///
/// `in` is the received packet: `in[0]` is the padding-bit count (or 0xff for
/// the raw fallback), `in[1..inlen]` is the payload.  At most `maxlen` bytes
/// are written to `out`; `*outlen` reports the decoded length, which can
/// exceed `maxlen` when the caller's buffer was too small to hold it.
///
/// # Safety
/// After `HuffInit`, provide a writable aligned `outlen` and separate packet
/// and output regions. Positive `inlen` covers that many initialized bytes
/// with a bit count fitting a C int. `maxlen` must be nonnegative and cover
/// writable bytes in one allocation. Empty regions need no valid pointer.
#[no_mangle]
pub unsafe extern "C" fn HuffDecode(
    input: *const u8,
    out: *mut u8,
    inlen: c_int,
    outlen: *mut c_int,
    maxlen: c_int,
) {
    if inlen <= 0 {
        // SAFETY: outlen is writable even for an empty or invalid packet.
        unsafe { *outlen = 0 };
        return;
    }
    // SAFETY: positive inlen describes one immutable initialized packet.
    let packet = unsafe { core::slice::from_raw_parts(input, inlen as usize) };
    let output = if maxlen <= 0 {
        &mut [][..]
    } else {
        // SAFETY: the caller grants exclusive access to maxlen bytes.
        // MaybeUninit imposes no initial contents on the output storage.
        unsafe { core::slice::from_raw_parts_mut(out.cast(), maxlen as usize) }
    };
    // SAFETY: HuffInit published the tables and no subsequent call mutates them.
    let tables = unsafe { &*(&raw const TABLES) };
    let len = codec::decode(tables, packet, output);
    // SAFETY: outlen is writable; even the first excess symbol fits a C int.
    unsafe { *outlen = len as c_int };
}

/// `HuffEncode`.
///
/// # Safety
/// After `HuffInit`, provide a writable aligned `outlen`, disjoint from the
/// input and output. Positive `inlen` covers that many initialized, immutable
/// bytes in one allocation. The packed bit count plus seven must fit a C int.
/// `out` must be separate writable storage for a header and the larger of
/// the original payload and the *attempted* packed payload. Initialize the
/// final partial byte, if any, as its high padding bits are retained.
#[no_mangle]
pub unsafe extern "C" fn HuffEncode(
    input: *const u8,
    out: *mut u8,
    inlen: c_int,
    outlen: *mut c_int,
) {
    let packet = if inlen > 0 {
        // SAFETY: the caller supplies one immutable positive-length extent.
        unsafe { core::slice::from_raw_parts(input, inlen as usize) }
    } else {
        &[]
    };
    // SAFETY: startup has completed and all tables are immutable.
    let tables = unsafe { &*(&raw const TABLES) };
    let len = codec::encode(
        tables,
        packet,
        |offset, bytes| {
            // SAFETY: each emission belongs to the header, packed attempt
            // or raw payload; the source is disjoint stack or input storage.
            unsafe { core::ptr::copy_nonoverlapping(bytes.as_ptr(), out.add(offset), bytes.len()) };
        },
        |offset| {
            // SAFETY: the only read is the initialized partial packed byte.
            unsafe { *out.add(offset) }
        },
    );
    // Preserve the prior negative-length result without passing a huge
    // unsigned count to memcpy. The empty attempt still wrote its raw marker.
    let reported = if inlen < 0 { inlen + 1 } else { len };
    // SAFETY: the caller grants a disjoint, aligned length slot.
    unsafe { *outlen = reported };
}

//============================================================================
// accessors for the fixture replay
//============================================================================

// The replay compares this module's state with the C's, and neither the
// frequency table nor HuffLookup is reachable from outside the C translation
// unit.  These three accessors expose the Rust side so the comparison can be
// made, in the same spirit as the layout accessors the sizebuf, msg_io and
// info_str ports export.

/// `HUFF_FREQ[index]`, so the replay can compare all 256 values against
/// `static const float HuffFreq[256]` bit for bit -- BuildTree compares with
/// `<`, so a single differing float would rewrite every encoded byte.
#[no_mangle]
pub extern "C" fn Huffman_freq(index: usize) -> f32 {
    HUFF_FREQ[index]
}

/// `HuffLookup[val].len`, filled by FindTab from the built tree.
#[no_mangle]
pub extern "C" fn Huffman_lookup_len(val: usize) -> c_int {
    // SAFETY: HuffInit requires exclusive startup access; this only reads.
    unsafe { TABLES.lookup[val].len }
}

/// `HuffLookup[val].bits`, filled by FindTab from the built tree.
#[no_mangle]
pub extern "C" fn Huffman_lookup_bits(val: usize) -> c_uint {
    // SAFETY: HuffInit requires exclusive startup access; this only reads.
    unsafe { TABLES.lookup[val].bits }
}