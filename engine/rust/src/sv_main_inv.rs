// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the extended inventory, worldspawn sky, level name and
// savegame helpers of engine/hexen2/sv_main.c: SV_ParseWorldspawnSky,
// SV_ClientInventoryPage, INV_UpdateExItem, SV_GetLevelname,
// SV_SaveSpawnparms, INV_WritePage, SV_LoadInventory and INV_SavePages.
// #469 slice E (unit E1), of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// sv.ex_inventory_pages is a hunk array of maxclients * MAX_INVENTORY_EX_PAGES
// pages; a client's chain starts at the page SV_ClientInventoryPage finds or
// claims for it, and INV_UpdateExItem walks and extends that chain.  The
// savegame writes each client's start page as one "Page:" text line
// (INV_SavePages, INV_WritePage) and reads them back (SV_LoadInventory).
// SV_ParseWorldspawnSky fills sv.skybox from the world's entity lump, and
// SV_GetLevelname resolves the world's message/netname.  The C originals
// moved verbatim into engine/rust/sv_main/tests/sv_main_inv_h2.c.
//
// Hexen II only, like the other sv_main_* slices. HexenWorld shares
// the level title resolver but has its own spawn parms in sv_spawn_hw.rs.
//
// THE STDIO FUNCTIONS CALL THE C LIBRARY
//
//   INV_WritePage, INV_SavePages and SV_LoadInventory read and write the
//   engine's `FILE *` with the C library's own fprintf, fscanf and fgetc,
//   called through FFI (calling a C variadic is stable Rust; only defining
//   one is not).  The stream is the C library's object -- its buffer, its
//   position, its EOF and error flags, and the C's other reads and writes of
//   the same savegame around these calls -- so the only way to keep its state
//   exactly as the C left it is to let the same library touch it.  A Rust
//   formatter or scanner over fread/fwrite would have to reproduce scanf's
//   whitespace directives, its partial assignment and its one-character
//   pushback on a mismatch, and could still not share the stream's pushback
//   with the C callers.  cvar.rs and cmd.rs already write the engine's
//   config files with the C library's fprintf the same way.
//
//   Two library entry points differ by name from what the C compiles to,
//   neither in any way these formats reach: glibc's headers redirect C99
//   fscanf to __isoc99_fscanf, which differs from the plain fscanf this
//   links only in %a; _FORTIFY_SOURCE turns the C's fprintf into
//   __fprintf_chk, which differs only in its %n checks.  The formats here are
//   %d/%i, literals and whitespace directives.
//
// C SEMANTICS KEPT
//
//   * `(int)` of a float -- sv.edicts->v.message and *sv_globals.serverflags
//     -- goes through c_cast.rs's cvt_c, the target's own conversion.
//   * Inventory failures return to the save driver before Host_Error
//     can unwind the host.
//   * SV_ParseWorldspawnSky's key is a 128-byte local, cut by q_strlcpy and
//     trimmed of trailing spaces; a key that is exactly "sky", "skyname" or
//     "qlsky" after that copies the value into sv.skybox (sizeof).
//   * SV_ClientInventoryPage returns the first page that is free or the
//     client's own, and claims a free one with `++sv.next_page_id`.
//   * INV_UpdateExItem's first walk updates the matching slot on *every*
//     page of the chain (its break leaves the slot loop, not the page loop),
//     and its result is the last one written.
//   * SV_SaveSpawnparms leaves host_client one past the last client
//     (svs.clients when maxclients <= 0), as the C's for loop does; INV_SavePages
//     walks a local copy and leaves the global alone.  The C loop's
//     `host_client->active` test guards nothing (the body is all comments),
//     so the port does not make the read.  GCC at -O1 and above drops it
//     from the C too; at -O0 the C reads it, which only shows when
//     svs.clients is invalid with maxclients > 0 -- undefined behaviour in
//     the C, where it faults and the port does not.
//   * SV_LoadInventory's page search is bounded by svs.maxclients, not by
//     the array's maxclients * MAX_INVENTORY_EX_PAGES; its ints keep the value
//     of the last fscanf that assigned them; nextId is read and ignored; and a
//     line ends at the first '\n' or '\r' fgetc returns.
//
// UNDEFINED BEHAVIOUR IN THE C, AND WHAT THE PORT DOES
//
//   The port does what the C does for every input the C handles defined.
//   Where the C's behaviour is undefined:
//
//   * `1 << i` for i == 31 (slot 31's changed/new bit) shifts into the sign
//     bit.  The port gives INT_MIN, which is what GCC and Clang produce.
//   * `item_cnt += inv_cnt`, `++sv.next_page_id` and
//     `svs.maxclients * MAX_INVENTORY_EX_PAGES` can overflow int.  The port
//     wraps (two's complement), which is what the compiled C does.
//   * SV_LoadInventory's item_idx has no bound.  What the C did in practice
//     with a newline-terminated "Page:" line of more than MAX_INVENTORY_EX
//     pairs: up to about 96 it loaded and played on with a garbage page
//     (item_id[32 + k] is item_cnt[k], then inv_order[] and item_gettime[]
//     are overwritten, and `1 << item_idx` wraps); past that it overwrote
//     ->next and the next page, and crashed later.  A line cut short by EOF
//     looped forever -- fgetc keeps returning EOF, which is neither '\n' nor
//     '\r' -- writing further each time until it faulted.  THIS PORT
//     DEPARTS ON PURPOSE: it refuses the save with a Host_Error, "page has
//     more than 32 items" at the top of the iteration that would index
//     item_id[MAX_INVENTORY_EX] (before its fscanf), and "savegame ends
//     inside a page" at the first EOF the item loop reads (from there the C
//     can only end in the overrun).  Nothing is written past the page, and a
//     hand-edited or corrupt save ends in the engine's normal "can't load"
//     path with a message instead of a corrupted game or a crash.
//   * SV_LoadInventory with sv.ex_inventory_pages NULL dereferences NULL.
//     SV_SpawnServer always allocates the array first, so this is
//     unreachable; the port aborts where the C would first read through it.
//
// UNSPECIFIED, NOT UNDEFINED
//
//   SV_LoadInventory can read an int no fscanf ever assigned (the first
//   "Page:" line or the first item pair fails to scan).  Each one's address
//   was taken, so in C11 that is an unspecified value, not undefined
//   behaviour; the port's is 0.  The harness compiles the C with
//   -ftrivial-auto-var-init=zero so these inputs are compared too; for any
//   input where every int is assigned before it is read, that flag changes
//   nothing.
//
// Each C behaviour above is a defect of the C, reported separately.  Only the
// item-loop refusal changes what the engine does, and only on input whose C
// behaviour was undefined.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::server_client_h2::{map::SKYBOX_SIZE, INVENTORY_PAGES, INVENTORY_SLOTS, MAX_CLIENTS};
use crate::sv_model_h2::entities;
use crate::server_client_h2::{host_client, sv, sv_globals, svs, InventoryPage};
use core::ffi::{c_char, c_int, c_void};

use crate::c_cast::cvt_c;

#[path = "sv_levelname.rs"]
mod levelname;

/// The C library's `FILE`, opaque: only ever handed back to the library.
/// `c_void`, as cvar.rs's fprintf and quakefs.rs's LibcFile spell it, so the
/// crate's declarations of the same libc functions agree.
pub type CFile = c_void;

/// The item loop's line ends.
const NEWLINE: c_int = b'\n' as c_int;
const RETURN: c_int = b'\r' as c_int;

/// SV_ParseWorldspawnSky's `char key[128]`.
const KEY_SIZE: usize = 128;

#[cfg(feature = "strlcpy")]
use crate::strlcpy::q_strlcpy;
#[cfg(not(feature = "strlcpy"))]
extern "C" {
    fn q_strlcpy(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
}

extern "C" {
    static mut host_string_count: c_int;
    static mut com_token: [c_char; 1024];

    fn COM_Parse(data: *const c_char) -> *const c_char;
    fn Host_GetString(idx: c_int) -> *const c_char;
    fn PR_GetString(num: c_int) -> *const c_char;

    fn fprintf(stream: *mut CFile, format: *const c_char, ...) -> c_int;
    fn fscanf(stream: *mut CFile, format: *const c_char, ...) -> c_int;
    fn fgetc(stream: *mut CFile) -> c_int;

    fn abort() -> !;
}

/// `1 << i`, i in 0..32: slot 31 gives INT_MIN, as the compiled C does.
#[forbid(unsafe_code)]
#[inline(always)]
fn bit(i: c_int) -> c_int {
    1i32.wrapping_shl(i as u32)
}

// ---- the worldspawn sky -------------------------------------------------------

/// The NUL-terminated `key` equals the NUL-terminated `want`.
#[forbid(unsafe_code)]
fn key_is(key: &[c_char; KEY_SIZE], want: &[u8]) -> bool {
    let mut i = 0;
    loop {
        let k = key[i] as u8;
        if k != want[i] {
            return false;
        }
        if k == 0 {
            return true;
        }
        i += 1;
    }
}

#[forbid(unsafe_code)]
fn sky_key(key: &mut [c_char; KEY_SIZE]) -> bool {
    let mut len = key.iter().position(|&c| c == 0).unwrap_or(KEY_SIZE);
    while len != 0 && key[len - 1] == b' ' as c_char {
        key[len - 1] = 0;
        len -= 1;
    }
    key_is(key, b"sky\0") || key_is(key, b"skyname\0") || key_is(key, b"qlsky\0")
}

/// `SV_ParseWorldspawnSky`: sv.skybox from the worldspawn's sky, skyname or
/// qlsky key (a leading underscore and trailing spaces ignored), else "".
///
/// # Safety
/// The host thread must own the map and parser. A non-null world model must
/// match this target's layout and retain its terminated entity lump.
#[no_mangle]
pub unsafe extern "C" fn SV_ParseWorldspawnSky() {
    // SAFETY: Only raw addresses escape the map/token projections.
    let skybox = unsafe { (&raw mut sv.map.skybox).cast::<c_char>() };
    let token = (&raw mut com_token).cast::<c_char>();
    let mut key: [c_char; KEY_SIZE] = [0; KEY_SIZE];

    // SAFETY: Clear the first byte even when the map has no world.
    let world = unsafe {
        *skybox = 0;
        sv.map.worldmodel.cast::<u8>()
    };
    if world.is_null() {
        return;
    }
    // SAFETY: The caller supplies the non-null target-specific model.
    let entities = unsafe { entities(world) };
    if entities.is_null() {
        return;
    }

    // SAFETY: COM_Parse consumes the live lump and fills com_token on success.
    let mut data = unsafe { COM_Parse(entities) };
    if data.is_null() || unsafe { *token } != b'{' as c_char {
        return;
    }

    loop {
        // SAFETY: Each successful parse leaves a cursor in the same lump.
        data = unsafe { COM_Parse(data) };
        if data.is_null() {
            return;
        }
        // SAFETY: Read the key before the value parse overwrites com_token.
        let first = unsafe { *token };
        if first == b'}' as c_char {
            return; // end of worldspawn
        }

        let src = if first == b'_' as c_char {
            // SAFETY: An underscore precedes at least the token terminator.
            unsafe { token.add(1) }
        } else {
            token
        };
        // SAFETY: Copy from the terminated token to a disjoint stack key
        // before advancing the parser along its non-null cursor.
        unsafe {
            q_strlcpy(key.as_mut_ptr(), src, KEY_SIZE);
            data = COM_Parse(data);
        }
        if data.is_null() {
            return;
        }

        if sky_key(&mut key) {
            // SAFETY: The token now contains the value; skybox is a separate
            // map field of exactly SKYBOX_SIZE bytes.
            unsafe { q_strlcpy(skybox, token, SKYBOX_SIZE) };
        }
    }
}

// ---- the extended inventory ---------------------------------------------------

#[forbid(unsafe_code)]
fn claim(page: &mut InventoryPage, clientnum: c_int, next_id: &mut c_int) -> bool {
    if page.id != 0 && page.client_id != clientnum {
        return false;
    }
    if page.id == 0 {
        *next_id = (*next_id).wrapping_add(1);
        page.id = *next_id;
    }
    true
}

/// `SV_ClientInventoryPage`: the first page that is free or `clientnum`'s,
/// claimed with the next page id when free; NULL when there is none.
///
/// # Safety
/// Run on the host thread. A non-null page pool must contain the map's
/// `maxclients * INVENTORY_PAGES` initialized, writable pages.
#[no_mangle]
pub unsafe extern "C" fn SV_ClientInventoryPage(clientnum: c_int) -> *mut InventoryPage {
    // SAFETY: The map owns this pool until the next level load.
    let pages = unsafe { sv.map.ex_inventory_pages };
    if pages.is_null() {
        return core::ptr::null_mut();
    }

    // SAFETY: The count belongs to the same live server as the pool.
    let (npages, next_id) = unsafe {
        (svs.maxclients.wrapping_mul(INVENTORY_PAGES), &raw mut sv.map.next_page_id)
    };

    let mut i: c_int = 0;
    while i < npages {
        // SAFETY: The bounded page lies in the hunk, disjoint from the
        // server's id counter. Neither borrow spans a host call.
        let page = unsafe { pages.add(i as usize) };
        if unsafe { claim(&mut *page, clientnum, &mut *next_id) } {
            return page;
        }
        i += 1;
    }

    core::ptr::null_mut()
}

// Each pass borrows just one page; allocation may revisit the pool.
#[forbid(unsafe_code)]
fn update(page: &mut InventoryPage, inv_id: c_int, inv_cnt: c_int, inc: c_int) -> Option<c_int> {
    let mut result = None;
    for i in 0..INVENTORY_SLOTS {
        if page.item_id[i] == inv_id {
            let cnt = &mut page.item_cnt[i];
            *cnt = if inc != 0 { cnt.wrapping_add(inv_cnt) } else { inv_cnt };
            page.changed_items |= bit(i as c_int);
            result = Some(*cnt);
            break;
        }
    }
    result
}

#[forbid(unsafe_code)]
fn insert(page: &mut InventoryPage, inv_id: c_int, inv_cnt: c_int, inc: c_int) -> Option<c_int> {
    for i in 0..INVENTORY_SLOTS {
        if page.item_id[i] == 0 {
            page.item_id[i] = inv_id;
            let cnt = &mut page.item_cnt[i];
            *cnt = if inc != 0 { cnt.wrapping_add(inv_cnt) } else { inv_cnt };
            page.changed_items |= bit(i as c_int);
            page.new_items |= bit(i as c_int);
            return Some(*cnt);
        }
    }
    None
}

/// `INV_UpdateExItem`: set (or, with `inc`, add to) the count of item
/// `inv_id` in the chain from `start_page`; a positive count of an item the
/// chain lacks takes the first empty slot, extending the chain by
/// SV_ClientInventoryPage when every page is full.  Returns the last count
/// written, or 0.
///
/// # Safety
/// `start_page` is null or heads a live, writable page chain on the host
/// thread. The map pool must satisfy SV_ClientInventoryPage's contract.
#[no_mangle]
pub unsafe extern "C" fn INV_UpdateExItem(
    start_page: *mut InventoryPage,
    inv_id: c_int,
    inv_cnt: c_int,
    inc: c_int,
) -> c_int {
    // Update only the first matching slot per page, but visit every page.
    let mut found = false;
    let mut result: c_int = 0;

    let mut page = start_page;
    while !page.is_null() {
        // SAFETY: The non-null link is exclusively writable for this step.
        if let Some(cnt) = unsafe { update(&mut *page, inv_id, inv_cnt, inc) } {
            result = cnt;
            found = true;
        }
        // SAFETY: The page stays live after the temporary borrow ends.
        page = unsafe { (*page).next };
    }

    if inv_cnt > 0 && !found {
        // no matching slot found, create one at first empty
        page = start_page;
        while !page.is_null() {
            // SAFETY: As above, the page borrow ends before a pool lookup.
            if let Some(cnt) = unsafe { insert(&mut *page, inv_id, inv_cnt, inc) } {
                result = cnt;
                break;
            }
            // SAFETY: This link is live and the nonempty chain has a head.
            let mut next = unsafe { (*page).next };
            if next.is_null() {
                // SAFETY: The lookup uses the head's owner, not the tail's.
                // No page is borrowed while the allocator scans the pool.
                unsafe {
                    next = SV_ClientInventoryPage((*start_page).client_id);
                    (*page).next = next;
                }
                // Equivalent to advancing to null and ending the loop.
                if next.is_null() {
                    break; // out of pages
                }
            }
            page = next;
        }
    }

    result
}

// ---- the level name and the spawn parms --------------------------------------

/// # Safety
/// The host must retain the world edict and its VM and host string tables.
/// The returned title is borrowed from the selected table.
#[no_mangle]
pub unsafe extern "C" fn SV_GetLevelname() -> *const c_char {
    // SAFETY: Edict zero is the live world's string source.
    let world = unsafe { sv.map.edicts };
    // SAFETY: The callbacks read this world's fields and the matching table
    // count on demand, before either string lookup can reenter the engine.
    unsafe { levelname::resolve((*world).v.message, || host_string_count, || (*world).v.netname) }
}

/// `SV_SaveSpawnparms`: svs.serverflags from the progs global; the client
/// loop's body is all commented out in the C, so what it leaves is
/// host_client one past the last client.
///
/// # Safety
/// Run on the server thread with a live VM serverflags cell and client list.
#[no_mangle]
pub unsafe extern "C" fn SV_SaveSpawnparms() {
    // SAFETY: Read the loaded VM cell before publishing the host globals.
    let flags = unsafe { *sv_globals.serverflags };
    // SAFETY: The host owns both globals. The final cursor is never dereferenced.
    unsafe {
        svs.serverflags = cvt_c(flags);
        host_client = svs.clients.wrapping_add(svs.maxclients.max(0) as usize);
    }
}

// ---- the savegame -------------------------------------------------------------

/// `INV_WritePage`: one "Page: id next_id client_id {item_id item_cnt}" line,
/// listing the slots with an item and a positive count.
///
/// # Safety
/// `file` must be an open writable C stream. `page` and any non-null next
/// link must remain readable while the host saves this page.
#[no_mangle]
pub unsafe extern "C" fn INV_WritePage(file: *mut CFile, page: *mut InventoryPage, client_id: c_int) {
    // SAFETY: The caller retains both page records through serialization.
    let next_page = unsafe { (*page).next };
    let next_id = if next_page.is_null() {
        -1
    } else {
        // SAFETY: The next link is non-null and live.
        unsafe { (*next_page).id }
    };
    // SAFETY: The stream is open and each %i consumes a C int.
    unsafe { fprintf(file, c"Page: %i %i %i".as_ptr(), (*page).id, next_id, client_id) };
    let mut i: c_int = 0;
    while i < INVENTORY_SLOTS as c_int {
        // SAFETY: The loop bounds both slot arrays; copy before calling stdio.
        let (id, cnt) = unsafe { ((*page).item_id[i as usize], (*page).item_cnt[i as usize]) };
        if id != 0 && cnt > 0 {
            // SAFETY: Both values are C ints, matching the stream format.
            unsafe { fprintf(file, c" %i %i".as_ptr(), id, cnt) };
        }
        i += 1;
    }
    // SAFETY: Finish the line on the same open stream.
    unsafe { fprintf(file, c"\n".as_ptr()) };
}

#[forbid(unsafe_code)]
fn page_count(total: c_int) -> Result<c_int, *const c_char> {
    if total < 0 || total > MAX_CLIENTS as c_int {
        Err(c"SV_LoadInventory: bad numpages".as_ptr())
    } else {
        Ok(total)
    }
}

#[forbid(unsafe_code)]
fn item_pending(c: c_int, item_idx: c_int) -> Result<bool, *const c_char> {
    if c == NEWLINE || c == RETURN {
        return Ok(false);
    }
    if c < 0 {
        return Err(c"SV_LoadInventory: savegame ends inside a page".as_ptr());
    }
    if item_idx >= INVENTORY_SLOTS as c_int {
        const _: () = assert!(INVENTORY_SLOTS == 32);
        return Err(c"SV_LoadInventory: page has more than 32 items".as_ptr());
    }
    Ok(true)
}

#[forbid(unsafe_code)]
fn load_item(page: &mut InventoryPage, item_idx: c_int, item_id: c_int, item_cnt: c_int) {
    page.item_id[item_idx as usize] = item_id;
    page.item_cnt[item_idx as usize] = item_cnt;
    page.changed_items |= bit(item_idx);
    page.new_items |= bit(item_idx);
}

/// `SV_LoadInventory`: read INV_SavePages' "Pages:" count and that many
/// "Page:" lines back into sv.ex_inventory_pages. Return a static diagnostic
/// on failure so the caller can close the stream before recovering.
///
/// # Safety
/// `file` must be an open readable C stream. The host must own the map's
/// initialized inventory pool, including the fallback slot at maxclients.
#[no_mangle]
pub unsafe extern "C" fn SV_TryLoadInventory(file: *mut CFile) -> *const c_char {
    let mut total: c_int = 0;
    // Zero where the C's are unspecified: see the module header.
    let mut id: c_int = 0;
    let mut client_id: c_int = 0;
    let mut next_id: c_int = 0;
    let mut item_id: c_int = 0;
    let mut item_cnt: c_int = 0;

    // SAFETY: Each %d writes to a live, separate C int. Keep the previous
    // value on partial scans, just as for the page and item records below.
    unsafe { fscanf(file, c"Pages: %d\n".as_ptr(), &raw mut total) };
    let total = match page_count(total) {
        Ok(n) => n,
        Err(error) => return error,
    };

    let mut count: c_int = 0;
    while count < total {
        // SAFETY: Three writable C ints match the header conversions.
        unsafe {
            fscanf(file, c"Page: %d %d %d".as_ptr(), &raw mut id, &raw mut next_id, &raw mut client_id);
        }
        // SAFETY: The caller owns the pool and count throughout the load.
        let (pages, maxclients) = unsafe { (sv.map.ex_inventory_pages, svs.maxclients) };
        if pages.is_null() {
            // SAFETY: abort takes no arguments and never returns.
            unsafe { abort() };
        }
        let mut i: c_int = 0;
        // SAFETY: The search visits only the first maxclients slots. On a
        // miss the C loader uses the next slot, still in the larger pool.
        while i < maxclients && unsafe {
            (*pages.add(i as usize)).id != 0 && (*pages.add(i as usize)).client_id != client_id
        } {
            i += 1;
        }
        // SAFETY: The chosen slot is writable. InventoryPage is entirely
        // numeric fields and a nullable link; the C memset clears padding too.
        let page = unsafe { pages.add(i as usize) };
        unsafe {
            core::ptr::write_bytes(page, 0, 1);
            (*page).id = id;
            (*page).client_id = client_id;
            let next_page_id = &raw mut sv.map.next_page_id;
            // Storing on equality would write the value already there.
            if id > *next_page_id {
                *next_page_id = id;
            }
        }

        let mut item_idx: c_int = 0;
        loop {
            // SAFETY: The stream remains open, at the next item or terminator.
            let c = unsafe { fgetc(file) };
            match item_pending(c, item_idx) {
                Ok(false) => break,
                Err(error) => return error,
                Ok(true) => {}
            }
            // SAFETY: The two %d destinations remain live across scans.
            unsafe { fscanf(file, c"%d %d".as_ptr(), &raw mut item_id, &raw mut item_cnt) };
            // SAFETY: The page was initialized above. Borrow it only between
            // stdio calls, after the slot bound and EOF checks.
            load_item(unsafe { &mut *page }, item_idx, item_id, item_cnt);
            item_idx += 1;
        }
        count += 1;
    }
    core::ptr::null()
}

/// `INV_SavePages`: "Pages: n" for the clients with a start page, then each
/// of those pages.
///
/// # Safety
/// `file` must be an open writable C stream. The host must retain the client
/// array and each referenced inventory page for both passes.
#[no_mangle]
pub unsafe extern "C" fn INV_SavePages(file: *mut CFile) {
    // SAFETY: Both loops use this same host-owned list and slot count.
    let (clients, maxclients) = unsafe { (svs.clients, svs.maxclients) };
    // SAFETY: Each call is bounded by maxclients; no borrow spans stdio.
    let ex_inventory = |i: c_int| unsafe { (*clients.add(i as usize)).ex_inventory };

    let mut j: c_int = 0;
    let mut i: c_int = 0;
    while i < maxclients {
        if !ex_inventory(i).is_null() {
            j += 1;
        }
        i += 1;
    }

    // SAFETY: The format consumes one C int on the open save stream.
    unsafe { fprintf(file, c"Pages: %i\n".as_ptr(), j) };

    i = 0;
    while i < maxclients {
        let page = ex_inventory(i);
        if !page.is_null() {
            // SAFETY: A non-null client page is live through this stream write.
            unsafe { INV_WritePage(file, page, i) };
        }
        i += 1;
    }
}
