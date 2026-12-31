// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for engine/hexenworld/shared/net_chan.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// HexenWorld's channel layer: the packet header, the reliable queue and its
// resend rule, the bandwidth choke, and the receive path that hands the
// payload on through net_message.
//
// 1. **`netchan_t` is caller-owned.**  It is embedded by its callers --
//    `static netchan_t hwcl_netchan` (hexen2/cl_hw.c) and a member of the
//    server's client struct (hexenworld/server/server.h) -- with 7500-byte
//    buffers inline, so the port never allocates, moves or adopts one.  The
//    layout is asserted field by field below, derived from the pointer width
//    because the same archive is built for wasm32 (where this module compiles
//    to nothing anyway, see point 3).
//
// 2. **The storage names are per target.** net.h renames `net_drop` to
//    `hw_net_drop` under H2W_INTEGRATED. The Rust server uses this module's
//    HWNetchan_* functions directly. The archive exports the matching storage name.
//
// 3. **The browser build does not contain it.**  net_chan.c is compiled into
//    hexenwail and hwsv only: no HexenWorld transport, no channel.  The `imp`
//    module is gated the same way, so on wasm32 this file compiles to nothing
//    rather than to stubs that would pretend to sequence packets.
//
// The wire format is the contract: a message header of {sequence | reliable
// bit, acknowledge | reliable-ack bit}, the reliable part always first, the
// unreliable part only if it fits (Transmit says whether it did), and a
// reliable message resent when the peer acknowledges a later sequence without
// the matching reliable bit.  The #if 0 block in the C (a rate-estimation
// experiment) is dead and is not ported.

#![deny(unsafe_op_in_unsafe_fn)]

#[cfg(any(unix, windows))]
pub(crate) mod imp {
    use core::ffi::{c_char, c_int, c_uint, c_void};

    use crate::cvar::CvarC;
    use crate::sizebuf::SizeBufC;

    /// `HWNET_MAX_MSGLEN` from net.h.
    const HWNET_MAX_MSGLEN: usize = 7500;
    /// `PACKET_HEADER`, the two 32-bit words the channel writes.
    const PACKET_HEADER: usize = 8;
    /// `MAX_LATENT` from net.h: the window of in-flight sequence numbers.
    const MAX_LATENT: usize = 32;
    /// `MAX_BACKUP` from the C's Netchan_CanPacket.
    const MAX_BACKUP: f64 = 200.0;
    /// `OLD_AVG` from net.h: the rolling-average weight.
    const OLD_AVG: f64 = 0.99;

    #[cfg(feature = "cvar")]
    use crate::cvar::Cvar_RegisterVariable;
    #[cfg(not(feature = "cvar"))]
    extern "C" {
        fn Cvar_RegisterVariable(var: *mut CvarC);
    }
    #[cfg(feature = "msg_io")]
    use crate::msg_io::{MSG_BeginReadingFrom, MSG_ReadLong, MSG_WriteLong};
    #[cfg(not(feature = "msg_io"))]
    extern "C" {
        fn MSG_BeginReadingFrom(buf: *mut SizeBufC);
        fn MSG_ReadLong() -> c_int;
        fn MSG_WriteLong(buf: *mut SizeBufC, value: c_int);
    }
    #[cfg(feature = "net_udp_hw")]
    use crate::net_udp_hw::{HWNET_AdrToString, HWNET_CompareAdr, HWNET_SendPacket, FROM, MESSAGE};
    #[cfg(not(feature = "net_udp_hw"))]
    extern "C" {
        fn HWNET_AdrToString(a: *const NetAdrC) -> *const c_char;
        fn HWNET_CompareAdr(a: *const NetAdrC, b: *const NetAdrC) -> c_int;
        fn HWNET_SendPacket(length: c_int, data: *mut c_void, to: *const NetAdrC);
        #[link_name = "net_from"]
        static mut FROM: NetAdrC;
        #[link_name = "net_message"]
        static mut MESSAGE: SizeBufC;
    }
    #[cfg(feature = "sizebuf")]
    use crate::sizebuf::{SZ_Init, SZ_Write};
    #[cfg(not(feature = "sizebuf"))]
    extern "C" {
        fn SZ_Init(buf: *mut SizeBufC, data: *mut u8, length: c_int);
        fn SZ_Write(buf: *mut SizeBufC, data: *const c_void, length: c_int);
    }

    extern "C" {
        fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);

        /// engine/hexen2/host.h, host_frame.rs and
        /// hexenworld/server/sv_main.c: one definition per target.
        static mut realtime: f64;
    }

    #[cfg(feature = "net_udp_hw")]
    pub use crate::net_udp_hw::NetAdrC;
    #[cfg(not(feature = "net_udp_hw"))]
    /// `netadr_t` from hexenworld/shared/net.h.
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct NetAdrC {
        pub ip: [u8; 4],
        pub port: u16,
        pub pad: u16,
    }

    /// `netchan_t` from hexenworld/shared/net.h.  Caller-owned: the port only
    /// ever operates on a pointer it was handed.
    #[repr(C)]
    pub struct NetChanC {
        pub fatal_error: c_int, // qboolean
        pub last_received: f32,
        pub frame_latency: f32,
        pub frame_rate: f32,
        pub drop_count: c_int,
        pub good_count: c_int,
        pub remote_address: NetAdrC,
        pub cleartime: f64,
        pub rate: f64,
        pub incoming_sequence: c_int,
        pub incoming_acknowledged: c_int,
        pub incoming_reliable_acknowledged: c_int,
        pub incoming_reliable_sequence: c_int,
        pub outgoing_sequence: c_int,
        pub reliable_sequence: c_int,
        pub last_reliable_sequence: c_int,
        pub message: SizeBufC,
        pub message_buf: [u8; HWNET_MAX_MSGLEN],
        pub reliable_length: c_int,
        pub reliable_buf: [u8; HWNET_MAX_MSGLEN],
        pub outgoing_size: [c_int; MAX_LATENT],
        pub outgoing_time: [f64; MAX_LATENT],
    }

    const PTR_SIZE: usize = core::mem::size_of::<*mut u8>();
    const PTR_ALIGN: usize = core::mem::align_of::<*mut u8>();
    const F32_ALIGN: usize = core::mem::align_of::<f32>();
    const F64_ALIGN: usize = core::mem::align_of::<f64>();

    const fn align_up(x: usize, align: usize) -> usize {
        (x + align - 1) & !(align - 1)
    }

    // The offsets are derived rather than written down: the same archive is
    // built for targets with different pointer widths, and a layout that was
    // only ever checked at 8 bytes would be silent corruption at 4.
    const _: () = {
        // fatal_error, then the three floats and two ints.
        assert!(core::mem::offset_of!(NetChanC, fatal_error) == 0);
        assert!(core::mem::offset_of!(NetChanC, last_received) == align_up(4, F32_ALIGN));
        assert!(core::mem::offset_of!(NetChanC, frame_latency) == align_up(8, F32_ALIGN));
        assert!(core::mem::offset_of!(NetChanC, frame_rate) == align_up(12, F32_ALIGN));
        assert!(core::mem::offset_of!(NetChanC, drop_count) == 16);
        assert!(core::mem::offset_of!(NetChanC, good_count) == 20);
        // netadr_t has align 2 and size 8.
        assert!(core::mem::offset_of!(NetChanC, remote_address) == 24);
        assert!(core::mem::offset_of!(NetChanC, cleartime) == align_up(32, F64_ALIGN));
        assert!(core::mem::offset_of!(NetChanC, rate) == align_up(40, F64_ALIGN));
        assert!(core::mem::offset_of!(NetChanC, incoming_sequence) == 48);
        assert!(core::mem::offset_of!(NetChanC, incoming_acknowledged) == 52);
        assert!(core::mem::offset_of!(NetChanC, incoming_reliable_acknowledged) == 56);
        assert!(core::mem::offset_of!(NetChanC, incoming_reliable_sequence) == 60);
        assert!(core::mem::offset_of!(NetChanC, outgoing_sequence) == 64);
        assert!(core::mem::offset_of!(NetChanC, reliable_sequence) == 68);
        assert!(core::mem::offset_of!(NetChanC, last_reliable_sequence) == 72);
        assert!(core::mem::offset_of!(NetChanC, message) == align_up(76, PTR_ALIGN));
        assert!(core::mem::offset_of!(NetChanC, message_buf)
            == align_up(76, PTR_ALIGN) + core::mem::size_of::<SizeBufC>());
        assert!(core::mem::offset_of!(NetChanC, reliable_length)
            == align_up(76, PTR_ALIGN) + core::mem::size_of::<SizeBufC>() + HWNET_MAX_MSGLEN);
        assert!(core::mem::offset_of!(NetChanC, reliable_buf)
            == core::mem::offset_of!(NetChanC, reliable_length) + 4);
        assert!(core::mem::offset_of!(NetChanC, outgoing_size)
            == core::mem::offset_of!(NetChanC, reliable_buf) + HWNET_MAX_MSGLEN);
        assert!(core::mem::offset_of!(NetChanC, outgoing_time)
            == align_up(core::mem::offset_of!(NetChanC, outgoing_size) + 4 * MAX_LATENT, F64_ALIGN));
        assert!(PTR_SIZE >= 4); // the assertions above are width-dependent
    };

    // The two cvars are `static` in the C: not part of the ABI, so not
    // exported here either.  Initialised as the C's declarations are --
    // { name, string, CVAR_NONE } -- with the rest zero.
    static mut SHOWPACKETS: CvarC = CvarC {
        name: c"showpackets".as_ptr(),
        string: c"0".as_ptr() as *mut c_char,
        flags: 0,
        value: 0.0,
        integer: 0,
        callback: None,
        next: core::ptr::null_mut(),
        default_string: core::ptr::null_mut(),
    };
    static mut SHOWDROP: CvarC = CvarC {
        name: c"showdrop".as_ptr(),
        string: c"0".as_ptr() as *mut c_char,
        flags: 0,
        value: 0.0,
        integer: 0,
        callback: None,
        next: core::ptr::null_mut(),
        default_string: core::ptr::null_mut(),
    };

    #[cfg_attr(any(feature = "hwsv_target", feature = "sys_unix_hw"), export_name = "net_drop")]
    #[cfg_attr(not(any(feature = "hwsv_target", feature = "sys_unix_hw")), export_name = "hw_net_drop")]
    pub(crate) static mut NET_DROP: c_int = 0;

    // Only the integrated client has cls. Its prefix ends before the first
    // pointer, so the layout is the same on all targets (checked in cl_hw.c).
    #[cfg(feature = "cl_demo")]
    #[repr(C)]
    struct ClientPrefix {
        state: c_int,
        spawnparms: [u8; 2048],
        demonum: c_int,
        demos: [[u8; 1024 - b"playdemo \"\"".len()]; 8],
        recording: c_int,
        playback: c_int,
    }

    /// # Safety
    /// On a client, read the initialized demo state on the engine thread.
    #[inline]
    unsafe fn not_demo_playback() -> bool {
        #[cfg(feature = "cl_demo")]
        {
            extern "C" { static cls: ClientPrefix; }
            // SAFETY: the integrated client owns this layout-checked prefix.
            unsafe { cls.playback == 0 }
        }
        #[cfg(not(feature = "cl_demo"))]
        { true }
    }

    /// # Safety
    /// The sizebuf API must be available. Keep `storage` stationary and
    /// reserved for the returned descriptor until the synchronous send ends.
    unsafe fn packet_buffer(storage: &mut [u8; HWNET_MAX_MSGLEN + PACKET_HEADER]) -> SizeBufC {
        let mut buf = core::mem::MaybeUninit::<SizeBufC>::uninit();
        // SAFETY: the descriptor is writable and the fixed array supplies
        // exactly the declared capacity; SZ_Init never allocates in this case.
        unsafe { SZ_Init(buf.as_mut_ptr(), storage.as_mut_ptr(), storage.len() as c_int) };
        // SAFETY: SZ_Init initializes the complete descriptor, including flags.
        unsafe { buf.assume_init() }
    }

    #[forbid(unsafe_code)]
    mod protocol {
        use super::{c_int, c_uint, NetChanC, MAX_BACKUP, MAX_LATENT, OLD_AVG};

        // Before signon the initial sequence-zero "new" needs another
        // packet to advance the handshake. After signon every move carries
        // an ACK. Extra packets would make hwsv count lost packets as lost
        // moves and replay the wrong backups (#652).
        pub(super) fn keepalive_due(signed_on: bool, can_packet: bool) -> bool {
            !signed_on && can_packet
        }

        pub(super) fn can_packet(chan: &NetChanC, now: f64) -> c_int {
            (chan.cleartime < now + MAX_BACKUP * chan.rate) as c_int
        }

        pub(super) enum Reliable { Stage, Retry, None }

        pub(super) fn reliable(chan: &NetChanC) -> Reliable {
            if chan.reliable_length == 0 && chan.message.cursize != 0 {
                Reliable::Stage
            } else if chan.incoming_acknowledged > chan.last_reliable_sequence
                && chan.incoming_reliable_acknowledged != chan.reliable_sequence
            {
                Reliable::Retry
            } else {
                Reliable::None
            }
        }

        // Borrow only the relevant fields: message.data points back into message_buf.
        pub(super) fn stage(
            src: &[u8], queued: &mut c_int, dst: &mut [u8], length: &mut c_int,
            reliable_sequence: &mut c_int,
        ) {
            let n = *queued as usize;
            dst[..n].copy_from_slice(&src[..n]);
            *length = *queued;
            *queued = 0;
            *reliable_sequence ^= 1;
        }

        pub(super) fn encode(chan: &NetChanC, send_reliable: bool) -> (c_int, c_int) {
            let w1 = chan.outgoing_sequence as c_uint | ((send_reliable as c_uint) << 31);
            let w2 = chan.incoming_sequence as c_uint | ((chan.incoming_reliable_sequence as c_uint) << 31);
            (w1 as c_int, w2 as c_int)
        }

        pub(super) fn record(
            sizes: &mut [c_int; MAX_LATENT], times: &mut [f64; MAX_LATENT],
            sequence: c_int, size: c_int, now: f64,
        ) {
            let i = (sequence as usize) & (MAX_LATENT - 1);
            sizes[i] = size;
            times[i] = now;
        }

        pub(super) fn charge(cleartime: &mut f64, now: f64, size: c_int, rate: f64) {
            if *cleartime < now {
                *cleartime = now + size as f64 * rate;
            } else {
                *cleartime += size as f64 * rate;
            }
        }

        pub(super) struct Header {
            pub sequence: c_uint,
            pub reliable_message: c_int,
            pub sequence_ack: c_uint,
            pub reliable_ack: c_int,
        }

        pub(super) fn decode(sequence: c_uint, sequence_ack: c_uint) -> Header {
            Header {
                sequence: sequence & !(1u32 << 31),
                reliable_message: (sequence >> 31) as c_int,
                sequence_ack: sequence_ack & !(1u32 << 31),
                reliable_ack: (sequence_ack >> 31) as c_int,
            }
        }

        pub(super) fn drops(sequence: c_uint, incoming: c_int) -> Option<c_int> {
            if sequence <= incoming as c_uint {
                None
            } else {
                Some(sequence as c_int - (incoming + 1))
            }
        }

        pub(super) fn acknowledge(
            reliable_ack: c_int, reliable_sequence: c_int, length: &mut c_int,
            reliable_message: c_int, incoming_reliable_sequence: &mut c_int,
        ) {
            if reliable_ack == reliable_sequence {
                *length = 0;
            }
            if reliable_message != 0 {
                *incoming_reliable_sequence ^= 1;
            }
        }

        pub(super) fn averages(chan: &NetChanC, sequence_ack: c_uint, now: f64) -> (f32, f32) {
            // C promotes the sequence to unsigned before subtracting the ACK.
            let outstanding = (chan.outgoing_sequence as c_uint).wrapping_sub(sequence_ack);
            let latency = chan.frame_latency as f64 * OLD_AVG + outstanding as f64 * (1.0 - OLD_AVG);
            let rate = chan.frame_rate as f64 * OLD_AVG + (now - chan.last_received as f64) * (1.0 - OLD_AVG);
            (latency as f32, rate as f32)
        }
    }

    // The layout accessors let the C differential harness and
    // engine/rust/tests/abi_layout.c check this struct against the real
    // `netchan_t` without restating Rust's offsets in C, as the other ports do.
    #[no_mangle]
    pub extern "C" fn NetChanC_sizeof() -> usize {
        core::mem::size_of::<NetChanC>()
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_alignof() -> usize {
        core::mem::align_of::<NetChanC>()
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_fatal_error() -> usize {
        core::mem::offset_of!(NetChanC, fatal_error)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_last_received() -> usize {
        core::mem::offset_of!(NetChanC, last_received)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_frame_latency() -> usize {
        core::mem::offset_of!(NetChanC, frame_latency)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_frame_rate() -> usize {
        core::mem::offset_of!(NetChanC, frame_rate)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_drop_count() -> usize {
        core::mem::offset_of!(NetChanC, drop_count)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_good_count() -> usize {
        core::mem::offset_of!(NetChanC, good_count)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_remote_address() -> usize {
        core::mem::offset_of!(NetChanC, remote_address)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_cleartime() -> usize {
        core::mem::offset_of!(NetChanC, cleartime)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_rate() -> usize {
        core::mem::offset_of!(NetChanC, rate)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_incoming_sequence() -> usize {
        core::mem::offset_of!(NetChanC, incoming_sequence)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_incoming_acknowledged() -> usize {
        core::mem::offset_of!(NetChanC, incoming_acknowledged)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_incoming_reliable_acknowledged() -> usize {
        core::mem::offset_of!(NetChanC, incoming_reliable_acknowledged)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_incoming_reliable_sequence() -> usize {
        core::mem::offset_of!(NetChanC, incoming_reliable_sequence)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_outgoing_sequence() -> usize {
        core::mem::offset_of!(NetChanC, outgoing_sequence)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_reliable_sequence() -> usize {
        core::mem::offset_of!(NetChanC, reliable_sequence)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_last_reliable_sequence() -> usize {
        core::mem::offset_of!(NetChanC, last_reliable_sequence)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_message() -> usize {
        core::mem::offset_of!(NetChanC, message)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_message_buf() -> usize {
        core::mem::offset_of!(NetChanC, message_buf)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_reliable_length() -> usize {
        core::mem::offset_of!(NetChanC, reliable_length)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_reliable_buf() -> usize {
        core::mem::offset_of!(NetChanC, reliable_buf)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_outgoing_size() -> usize {
        core::mem::offset_of!(NetChanC, outgoing_size)
    }

    #[no_mangle]
    pub extern "C" fn NetChanC_offsetof_outgoing_time() -> usize {
        core::mem::offset_of!(NetChanC, outgoing_time)
    }

    /// `Netchan_Init`
    ///
    /// # Safety
    /// Call once on the engine thread with an initialized cvar registry.
    #[no_mangle]
    pub unsafe extern "C" fn HWNetchan_Init() {
        // SAFETY: the registry retains these distinct process-lifetime cvars.
        unsafe { Cvar_RegisterVariable(&raw mut SHOWPACKETS); }
        // SAFETY: registration of the first variable has returned.
        unsafe { Cvar_RegisterVariable(&raw mut SHOWDROP); }
    }

    /// `Netchan_OutOfBand` -- sends an out-of-band datagram.
    ///
    /// # Safety
    /// The engine thread owns the transport and demo globals. `adr` is a
    /// live destination and `data` supplies `length` readable bytes for the
    /// sizebuf writer. The transport must consume the packet synchronously.
    #[no_mangle]
    pub unsafe extern "C" fn HWNetchan_OutOfBand(
        adr: *const NetAdrC,
        length: c_int,
        data: *mut u8,
    ) {
        let mut send_buf = [0u8; HWNET_MAX_MSGLEN + PACKET_HEADER];
        // SAFETY: send_buf is dedicated to this packet and never moves during the send.
        let mut senddata = unsafe { packet_buffer(&mut send_buf) };
        // SAFETY: write the -1 out-of-band marker, then the supplied extent
        // through the normal sizebuf overflow path.
        unsafe {
            MSG_WriteLong(&mut senddata, -1);
            SZ_Write(&mut senddata, data.cast::<c_void>(), length);
        }
        // SAFETY: the engine owns the current playback flag.
        if unsafe { not_demo_playback() } {
            // SAFETY: the packet and destination remain live until SendPacket returns.
            unsafe { HWNET_SendPacket(senddata.cursize, senddata.data.cast::<c_void>(), adr) };
        }
    }

    /// `Netchan_Setup` -- opens a channel to a remote system.
    ///
    /// # Safety
    /// On the engine thread, provide exclusive, aligned `NetChanC` storage
    /// and a separate initialized address. Keep the channel stationary
    /// afterwards: the message descriptor points into its inline buffer.
    #[no_mangle]
    pub unsafe extern "C" fn HWNetchan_Setup(chan: *mut NetChanC, adr: *const NetAdrC) {
        // SAFETY: caller grants the whole channel; all fields permit zero bits.
        unsafe { core::ptr::write_bytes(chan, 0, 1) };
        // SAFETY: independent address and engine clock; no channel borrow
        // may cover the self-referential sizebuf initialization.
        unsafe {
            (*chan).remote_address = *adr;
            (*chan).last_received = realtime as f32;
        }
        // SAFETY: disjoint descriptor and fixed storage within the stationary channel.
        unsafe {
            SZ_Init(
                &raw mut (*chan).message,
                (&raw mut (*chan).message_buf).cast(),
                HWNET_MAX_MSGLEN as c_int,
            );
        }
        // SAFETY: the initialized channel remains exclusively owned.
        unsafe {
            (*chan).message.allowoverflow = 1;
            (*chan).rate = 1.0 / 2500.0;
        }
    }

    /// `Netchan_CanPacket` -- true when the bandwidth choke is not active.
    ///
    /// # Safety
    /// `chan` must be an initialized, readable channel on the engine thread.
    #[no_mangle]
    pub unsafe extern "C" fn HWNetchan_CanPacket(chan: *const NetChanC) -> c_int {
        // SAFETY: the live channel and engine clock are stable during this calculation.
        protocol::can_packet(unsafe { &*chan }, unsafe { realtime })
    }

    /// `Netchan_CanReliable`
    ///
    /// # Safety
    /// Same channel and clock requirements as `HWNetchan_CanPacket`.
    #[no_mangle]
    pub unsafe extern "C" fn HWNetchan_CanReliable(chan: *const NetChanC) -> c_int {
        // SAFETY: no mutation during inspection of the reliable queue.
        if unsafe { (*chan).reliable_length } != 0 {
            return 0; // waiting for ack
        }
        // SAFETY: the same live channel and engine clock are available.
        unsafe { HWNetchan_CanPacket(chan) }
    }

    /// An accepted connection sends `new` immediately. A live map change
    /// queues it behind existing commands for the next normal transmission.
    ///
    /// # Safety
    /// The client owns stationary channel storage. A non-null `peer` must
    /// satisfy `HWNetchan_Setup`'s address contract; otherwise the channel
    /// must already be initialized with a valid reliable queue.
    #[cfg(all(feature = "msg_io", not(any(feature = "hwsv_target", feature = "sys_unix_hw"))))]
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_RequestSignon(chan: *mut NetChanC, peer: *const NetAdrC) {
        if !peer.is_null() {
            // SAFETY: separate peer and stationary storage supplied by the client.
            unsafe { HWNetchan_Setup(chan, peer) };
        }
        // SAFETY: both paths now have a live queue disjoint from the literal.
        unsafe { crate::msg_io::MSG_WriteStringCmd(&raw mut (*chan).message, c"new".as_ptr()) };
        if !peer.is_null() {
            // SAFETY: the fresh channel contains just the reliable command.
            unsafe { HWNetchan_Transmit(chan, 0, core::ptr::null_mut()) };
        }
    }

    /// Drive signon traffic and report a fatal transmit overflow once.
    /// Clear the failed queue before the host disconnects so drop can leave.
    ///
    /// # Safety
    /// The client supplies a live connected channel satisfying the transmit
    /// contract, with exclusive access between synchronous callbacks.
    #[cfg(all(feature = "sizebuf", not(any(feature = "hwsv_target", feature = "sys_unix_hw"))))]
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_TryChannelFrame(chan: *mut NetChanC, signed_on: c_int) -> c_int {
        use crate::packet_error::{Disposition, Host_PacketError};
        // SAFETY: no channel borrow spans transmission or the checked host
        // error. The host copies static text after the queue is ready for drop.
        unsafe {
            if protocol::keepalive_due(signed_on != 0, HWNetchan_CanPacket(chan) != 0) {
                HWNetchan_Transmit(chan, 0, core::ptr::null_mut());
            }
            if (*chan).fatal_error == 0 {
                return 0;
            }
            crate::sizebuf::SZ_Clear(&raw mut (*chan).message);
            (*chan).fatal_error = 0;
            Host_PacketError(Disposition::Drop,
                c"HexenWorld: too many commands queued for the server (outgoing message overflow)".as_ptr())
        }
    }

    /// Disconnect cannot wait for an ACK. Send three independently sequenced
    /// copies, even when a pending reliable message crowds out the first.
    ///
    /// # Safety
    /// Uphold `HWNetchan_Transmit`'s channel contract through all three sends.
    #[cfg(all(feature = "msg_io", not(any(feature = "hwsv_target", feature = "sys_unix_hw"))))]
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_SendDrop(chan: *mut NetChanC) {
        let mut drop = [crate::msg_io::CLC_STRINGCMD, b'd', b'r', b'o', b'p', 0];
        for _ in 0..3 {
            // SAFETY: the caller keeps the channel live. Transmit copies the
            // local payload synchronously and retains no pointer to it.
            unsafe { HWNetchan_Transmit(chan, drop.len() as c_int, drop.as_mut_ptr()) };
        }
    }

    /// `Netchan_Transmit` -- sends an unreliable message and handles the
    /// retransmission of the reliable one.  A zero length still generates a
    /// packet and deals with the reliable queue.  Returns 0 (qboolean false)
    /// when the unreliable message did not go out: the channel overflowed and
    /// sent nothing, or the reliable part left no room for it, in which case
    /// the outgoing sequence still advanced.
    ///
    /// # Safety
    /// The engine thread owns a stationary channel initialized by Setup,
    /// with bounded message and reliable cursors. `length` is nonnegative
    /// and `data` supplies the indicated readable payload when it fits.
    /// Callbacks consume the packet synchronously and keep the channel live.
    #[no_mangle]
    pub unsafe extern "C" fn HWNetchan_Transmit(
        chan: *mut NetChanC,
        length: c_int,
        data: *mut u8,
    ) -> c_int {
        use protocol::Reliable;
        // SAFETY: the caller supplies an initialized sizebuf descriptor.
        if unsafe { (*chan).message.overflowed } != 0 {
            // SAFETY: publish the fatal state before diagnostics. The address
            // is live and AdrToString supplies a terminated string for %s.
            unsafe {
                (*chan).fatal_error = 1;
                CON_Printf(
                    0,
                    c"%s:Outgoing message overflow\n".as_ptr(),
                    HWNET_AdrToString(&raw const (*chan).remote_address),
                );
            }
            return 0;
        }

        // SAFETY: inspect the queue without borrowing it during a callback.
        let send_reliable = match protocol::reliable(unsafe { &*chan }) {
            Reliable::Stage => {
                // SAFETY: the bounded queue, reliable storage and cursors are
                // distinct fields. Never reborrow the whole channel mutably.
                unsafe {
                    protocol::stage(
                        &(*chan).message_buf, &mut (*chan).message.cursize,
                        &mut (*chan).reliable_buf, &mut (*chan).reliable_length,
                        &mut (*chan).reliable_sequence,
                    );
                }
                true
            }
            Reliable::Retry => true,
            Reliable::None => false,
        };

        let mut send_buf = [0u8; HWNET_MAX_MSGLEN + PACKET_HEADER];
        // SAFETY: local stationary storage lives through the synchronous send.
        let mut senddata = unsafe { packet_buffer(&mut send_buf) };
        // SAFETY: sample both sequence words after sizebuf initialization.
        let (w1, w2) = protocol::encode(unsafe { &*chan }, send_reliable);
        // SAFETY: the exclusive channel advances before either header write.
        unsafe { (*chan).outgoing_sequence = (*chan).outgoing_sequence.wrapping_add(1) };
        // SAFETY: the local descriptor has room for both words.
        unsafe {
            MSG_WriteLong(&mut senddata, w1);
            MSG_WriteLong(&mut senddata, w2);
        }
        if send_reliable {
            // SAFETY: initialized reliable prefix fits the separate send buffer.
            unsafe {
                SZ_Write(
                    &mut senddata, (&raw const (*chan).reliable_buf).cast(),
                    (*chan).reliable_length,
                );
            }
            // SAFETY: record the post-increment sequence after the write.
            unsafe { (*chan).last_reliable_sequence = (*chan).outgoing_sequence };
        }

        // add the unreliable part if space is available
        let sent_unreliable = senddata.maxsize - senddata.cursize >= length;
        if sent_unreliable {
            // SAFETY: the caller supplies this extent and it fits after the reliable part.
            unsafe { SZ_Write(&mut senddata, data.cast::<c_void>(), length) };
        }

        // SAFETY: ring fields are disjoint and the engine owns the clock.
        // Record the post-increment sequence even during demo playback.
        unsafe {
            protocol::record(
                &mut (*chan).outgoing_size, &mut (*chan).outgoing_time,
                (*chan).outgoing_sequence, senddata.cursize, realtime,
            );
        }
        // SAFETY: the playback flag is engine-thread state.
        if unsafe { not_demo_playback() } {
            // SAFETY: only raw pointers to the channel and local packet
            // reach the transport; no channel borrow spans the callback.
            unsafe {
                HWNET_SendPacket(
                    senddata.cursize, senddata.data.cast::<c_void>(),
                    &raw const (*chan).remote_address,
                );
            }
        }

        // SAFETY: reload timing from the engine and live channel after SendPacket.
        unsafe { protocol::charge(&mut (*chan).cleartime, realtime, senddata.cursize, (*chan).rate) };
        // SAFETY: engine-thread cvar and integer arguments matching the fixed format.
        if unsafe { SHOWPACKETS.integer } != 0 {
            // SAFETY: snapshot channel fields by value before calling the console.
            unsafe {
                CON_Printf(
                    0, c"--> s=%i(%i) a=%i(%i) %i\n".as_ptr(),
                    (*chan).outgoing_sequence, send_reliable as c_int, (*chan).incoming_sequence,
                    (*chan).incoming_reliable_sequence, senddata.cursize,
                );
            }
        }

        sent_unreliable as c_int
    }

    /// `Netchan_Process` -- called when the current net_message is from the
    /// channel's remote address; leaves the message reader at the payload.
    ///
    /// # Safety
    /// The engine thread owns the initialized, stationary channel, source
    /// address, packet and reader globals. The active message has an initialized
    /// readable prefix and stays live as the selected reader. Diagnostic
    /// callbacks must keep the channel and packet storage live.
    #[no_mangle]
    pub unsafe extern "C" fn HWNetchan_Process(chan: *mut NetChanC) -> c_int {
        // SAFETY: same packet and channel contract; retain the legacy demo
        // exception and qboolean result for the shared entry point.
        unsafe { process_packet(chan, not_demo_playback()).is_some() as c_int }
    }

    /// # Safety
    /// Same packet ownership as `HWNetchan_Process`. `server` is the live
    /// handshake address. `chan` is null or a stationary initialized channel.
    #[cfg(not(any(feature = "hwsv_target", feature = "sys_unix_hw")))]
    #[no_mangle]
    pub unsafe extern "C" fn HWCL_ProcessPacket(chan: *mut NetChanC, server: *const NetAdrC) -> c_int {
        let msg = &raw mut MESSAGE;
        // SAFETY: only inspect a complete marker in the received prefix.
        // The shared receive buffer may still contain an older packet's tail.
        if unsafe { (*msg).cursize >= 4 && (*msg).data.cast::<u32>().read_unaligned() == u32::MAX } {
            // SAFETY: both addresses are live. Reject foreign replies before
            // changing the active reader, including during a pending connect.
            if unsafe { HWNET_CompareAdr(&raw const FROM, server) } == 0 {
                return 0;
            }
            // SAFETY: the packet stays live through synchronous reply parsing.
            unsafe { MSG_BeginReadingFrom(msg) };
            return 3;
        }
        if chan.is_null() {
            return 0;
        }
        // SAFETY: the live channel always checks its own peer, even in demos.
        match unsafe { process_packet(chan, true) } {
            None => 0,
            Some(false) => 1,
            Some(true) => 2,
        }
    }

    // Only accepted packets report the reliable bit of the first word.
    unsafe fn process_packet(chan: *mut NetChanC, check_peer: bool) -> Option<bool> {
        // SAFETY: use the target's live source address and channel; compare
        // before selecting the message so a foreign packet leaves cursors alone.
        if check_peer
            && unsafe { HWNET_CompareAdr(&raw const FROM, &raw const (*chan).remote_address) } == 0
        {
            return None;
        }

        let msg = &raw mut MESSAGE;
        // SAFETY: the engine's packet outlives the reader. Keep both reads,
        // including the short-read cursor, sticky error and -1 sentinels.
        let (first, second) = unsafe {
            MSG_BeginReadingFrom(msg);
            (MSG_ReadLong() as c_uint, MSG_ReadLong() as c_uint)
        };
        let protocol::Header { sequence, sequence_ack, reliable_message, reliable_ack } =
            protocol::decode(first, second);
        // SAFETY: engine-thread cvar access.
        if unsafe { SHOWPACKETS.integer } != 0 {
            // SAFETY: live message size and decoded fields match the format.
            unsafe {
                CON_Printf(
                    0, c"<-- s=%u(%i) a=%u(%i) %i\n".as_ptr(),
                    sequence, reliable_message, sequence_ack, reliable_ack, (*msg).cursize,
                );
            }
        }

        // SAFETY: read the channel after packet diagnostics, not across them.
        let incoming = unsafe { (*chan).incoming_sequence };
        let Some(drop) = protocol::drops(sequence, incoming) else {
            // SAFETY: engine-thread cvar access.
            if unsafe { SHOWDROP.integer } != 0 {
                // SAFETY: the channel address is live and its string is consumed
                // immediately; the remaining arguments match %u and %i.
                unsafe {
                    CON_Printf(
                        0, c"%s:Out of order packet %u at %i\n".as_ptr(),
                        HWNET_AdrToString(&raw const (*chan).remote_address),
                        sequence, (*chan).incoming_sequence,
                    );
                }
            }
            return None;
        };

        // SAFETY: only accepted packets publish this engine-owned drop count.
        unsafe { NET_DROP = drop };
        if drop > 0 {
            // SAFETY: one counter increment per gap, before drop diagnostics.
            unsafe { (*chan).drop_count += 1 };
            // SAFETY: the engine owns the cvar.
            if unsafe { SHOWDROP.integer } != 0 {
                // SAFETY: live address string and unsigned integers match the format.
                unsafe {
                    CON_Printf(
                        0, c"%s:Dropped %u packets at %u\n".as_ptr(),
                        HWNET_AdrToString(&raw const (*chan).remote_address),
                        drop as c_uint, sequence,
                    );
                }
            }
        }

        // SAFETY: reload the reliable state after diagnostics. Only the two
        // distinct acknowledgement fields are borrowed for this update.
        unsafe {
            protocol::acknowledge(
                reliable_ack, (*chan).reliable_sequence, &mut (*chan).reliable_length,
                reliable_message, &mut (*chan).incoming_reliable_sequence,
            );
        }
        // SAFETY: publish the decoded header to the exclusive live channel.
        unsafe {
            (*chan).incoming_sequence = sequence as c_int;
            (*chan).incoming_acknowledged = sequence_ack as c_int;
            (*chan).incoming_reliable_acknowledged = reliable_ack;
        }
        // SAFETY: sample the engine clock once and read the old channel averages.
        let now = unsafe { realtime };
        // SAFETY: no callback or mutation during the calculation.
        let (latency, rate) = protocol::averages(unsafe { &*chan }, sequence_ack, now);
        // SAFETY: only this engine thread writes the channel statistics.
        unsafe {
            (*chan).frame_latency = latency;
            (*chan).frame_rate = rate;
            (*chan).good_count += 1;
            (*chan).last_received = now as f32;
        }

        Some(reliable_message != 0)
    }
}
