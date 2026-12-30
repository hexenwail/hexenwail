// SPDX-License-Identifier: GPL-2.0-or-later
// Background saves from hexen2/host_async.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::host_save::{commit_save, Snapshot};
use core::ffi::{c_char, c_int, c_void, CStr};
use core::mem::MaybeUninit;
use core::ptr::null_mut;

type Handle = *mut c_void;
extern "C" {
    fn SDL_CreateMutex() -> Handle;
    fn SDL_DestroyMutex(mutex: Handle);
    fn SDL_LockMutex(mutex: Handle);
    fn SDL_UnlockMutex(mutex: Handle);
    fn SDL_CreateCondition() -> Handle;
    fn SDL_DestroyCondition(cond: Handle);
    fn SDL_WaitCondition(cond: Handle, mutex: Handle);
    fn SDL_SignalCondition(cond: Handle);
    fn SDL_CreateThreadRuntime(
        entry: unsafe extern "C" fn(Handle) -> c_int,
        name: *const c_char,
        data: Handle,
        begin: *const c_void,
        end: *const c_void,
    ) -> Handle;
    fn SDL_WaitThread(thread: Handle, result: *mut c_int);
    fn SDL_GetCurrentThreadID() -> u64;
    fn SDL_GetError() -> *const c_char;
    fn Sys_Error(fmt: *const c_char, ...) -> !;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn q_snprintf(dst: *mut c_char, size: usize, fmt: *const c_char, ...) -> c_int;
}

// Only the main thread starts, submits, waits and joins. Synchronization
// handles and the main thread id are immutable from creation through join.
static mut MUTEX: Handle = null_mut();
static mut READY: Handle = null_mut();
static mut FINISHED: Handle = null_mut();
static mut THREAD: Handle = null_mut();
static mut MAIN: u64 = 0;
// Read and written under MUTEX while the worker is running.
static mut STOP: bool = false;
static mut PENDING: MaybeUninit<Snapshot> = MaybeUninit::uninit();

// Only one job can be outstanding. A failed copy stops at its first file, so
// the worker needs one diagnostic slot, not a blocking main-thread queue.
static mut DETAIL: [c_char; 4096] = [0; 4096];

#[forbid(unsafe_code)]
mod job {
    use core::sync::atomic::{AtomicBool, Ordering};

    static BUSY: AtomicBool = AtomicBool::new(false);
    static FAILED: AtomicBool = AtomicBool::new(false);

    pub(super) fn submit() {
        BUSY.store(true, Ordering::Release);
    }

    // Failure publishes the diagnostic independently: it may be drained
    // between frames, without first waiting for the worker to become idle.
    pub(super) fn complete(result: i32) {
        if result != 0 {
            FAILED.store(true, Ordering::Release);
        }
        BUSY.store(false, Ordering::Release);
    }

    pub(super) fn take_failure() -> bool {
        FAILED.swap(false, Ordering::Acquire)
    }

    pub(super) fn busy() -> bool {
        BUSY.load(Ordering::Acquire)
    }

    // SDL lock acquisition already synchronizes the two waiting loops.
    pub(super) fn busy_locked() -> bool {
        BUSY.load(Ordering::Relaxed)
    }
}

/// # Safety
/// Only the main thread or its sole save worker may report. Supply a printf
/// format accepting the two path arguments and terminated strings for all
/// consumed arguments. A worker report must precede publication of failure.
pub(crate) unsafe fn report(fmt: &CStr, from: *const c_char, to: *const c_char) {
    // SAFETY: MAIN is set before worker startup and stable until join.
    if unsafe { SDL_GetCurrentThreadID() == MAIN } {
        // SAFETY: main-thread console; arguments match the caller's format.
        unsafe { CON_Printf(0, fmt.as_ptr(), from, to) };
    } else {
        // SAFETY: only the current worker writes this slot before publication.
        // The size bounds the entire static buffer, including the terminator.
        unsafe { q_snprintf((&raw mut DETAIL).cast(), 4096, fmt.as_ptr(), from, to) };
    }
}

/// # Safety
/// Run on the main thread. No new job may be submitted while the console
/// consumes the previous worker's diagnostic.
#[no_mangle]
pub unsafe extern "C" fn Host_DrainSaveError() {
    if job::take_failure() {
        // SAFETY: the acquire above observes the failed job's final write.
        // Only the main thread can submit a replacement, after draining.
        if unsafe { DETAIL[0] != 0 } {
            // SAFETY: q_snprintf terminated the diagnostic. Pass a raw pointer
            // to the synchronous console, then mark the slot empty.
            unsafe {
                CON_Printf(0, c"%s".as_ptr(), (&raw const DETAIL).cast::<c_char>());
                DETAIL[0] = 0;
            }
        }
        // SAFETY: fixed main-thread warning with no variadic arguments.
        unsafe { CON_Printf(0, c"Warning: background save failed.\n".as_ptr()) };
    }
}

/// # Safety
/// Enter once from SDL after initializing the mutex and both conditions.
/// The main thread must keep these handles and worker services alive until join.
unsafe extern "C" fn worker(_: Handle) -> c_int {
    // SAFETY: initialization precedes thread creation, destruction follows join.
    let (mutex, ready, finished) = unsafe { (MUTEX, READY, FINISHED) };
    unsafe { SDL_LockMutex(mutex) };
    loop {
        // SAFETY: STOP is protected by mutex. Wait atomically unlocks and
        // returns with it locked, including on spurious wakeups.
        while !job::busy_locked() && !unsafe { STOP } {
            unsafe { SDL_WaitCondition(ready, mutex) };
        }
        // SAFETY: still holding mutex; both exits release it exactly once.
        let stop = unsafe { STOP };
        unsafe { SDL_UnlockMutex(mutex) };
        if stop {
            return 0;
        }
        // SAFETY: submission initialized PENDING under the mutex. It stays
        // immutable until completion, and commit retains no pointer to it.
        let result = unsafe { commit_save((&raw const PENDING).cast()) };
        // SAFETY: acquire the shared predicate lock before signalling; the
        // next iteration starts with it still held.
        unsafe { SDL_LockMutex(mutex) };
        job::complete(result);
        unsafe { SDL_SignalCondition(finished) };
    }
}

/// # Safety
/// Initialize once on the SDL main thread with no worker running. Keep SDL
/// and the save filesystem available until Host_ShutdownSave has joined it.
#[no_mangle]
pub unsafe extern "C" fn Host_InitSave() {
    // SAFETY: before thread creation this host has exclusive use of all
    // handles. SDL creates each object or reports failure with a null handle.
    let initialized = unsafe {
        MAIN = SDL_GetCurrentThreadID();
        MUTEX = SDL_CreateMutex();
        READY = SDL_CreateCondition();
        FINISHED = SDL_CreateCondition();
        STOP = false;
        !MUTEX.is_null() && !READY.is_null() && !FINISHED.is_null()
    };
    if !initialized {
        // SAFETY: SDL's thread-local error is consumed immediately by Sys_Error.
        unsafe {
            Sys_Error(
                c"Host_InitSave: synchronization failed: %s".as_ptr(),
                SDL_GetError(),
            );
        }
    }
    // Match SDL_CreateThread's macro: use the calling application's CRT.
    #[cfg(windows)]
    let (begin, end) = {
        extern "C" {
            fn _beginthreadex(
                security: Handle,
                stack: u32,
                start: unsafe extern "system" fn(Handle) -> u32,
                arg: Handle,
                flags: u32,
                id: *mut u32,
            ) -> usize;
            fn _endthreadex(status: u32);
        }
        (
            _beginthreadex as *const c_void,
            _endthreadex as *const c_void,
        )
    };
    #[cfg(not(windows))]
    let (begin, end) = (core::ptr::null(), core::ptr::null());
    // SAFETY: worker has the SDL entry ABI, ignores its data, and can now
    // observe the initialized handles. The thread handle is main-thread only.
    let thread = unsafe {
        SDL_CreateThreadRuntime(worker, c"SaveThread".as_ptr(), null_mut(), begin, end)
    };
    unsafe { THREAD = thread };
    if thread.is_null() {
        // SAFETY: no worker started; report SDL's live thread-local error.
        unsafe {
            Sys_Error(
                c"Host_InitSave: SDL_CreateThread failed: %s".as_ptr(),
                SDL_GetError(),
            );
        }
    }
}

#[no_mangle]
pub extern "C" fn Host_IsSaving() -> c_int {
    job::busy() as c_int
}

/// # Safety
/// Call on the main thread outside the submission lock. Any outstanding job
/// must have live SDL handles, and console output must not submit another job.
#[no_mangle]
pub unsafe extern "C" fn Host_WaitForSaveThread() {
    if job::busy() {
        // SAFETY: a submitted job keeps both handles live through completion.
        let (mutex, finished) = unsafe { (MUTEX, FINISHED) };
        unsafe { SDL_LockMutex(mutex) };
        while job::busy_locked() {
            // SAFETY: wait releases and reacquires the held predicate mutex.
            unsafe { SDL_WaitCondition(finished, mutex) };
        }
        // SAFETY: only this thread holds the lock; release before printing.
        unsafe { SDL_UnlockMutex(mutex) };
    }
    // SAFETY: only the main thread can submit, so the slot remains idle.
    unsafe { Host_DrainSaveError() };
}

/// # Safety
/// Submit on the main thread with a running worker. `data` must be a complete
/// pointer-free snapshot, readable through the wait and disjoint from PENDING.
pub(crate) unsafe fn submit_save(data: *const Snapshot) {
    // SAFETY: serialize jobs and drain any diagnostics before reusing storage.
    unsafe { Host_WaitForSaveThread() };
    // SAFETY: live handles, idle worker. The non-overlapping snapshot copy
    // finishes under the lock before publication; no caller pointer escapes.
    let (mutex, ready) = unsafe { (MUTEX, READY) };
    unsafe {
        SDL_LockMutex(mutex);
        (&raw mut PENDING).cast::<Snapshot>().copy_from_nonoverlapping(data, 1);
    }
    job::submit();
    // SAFETY: signal the new predicate under its lock, then yield to the worker.
    unsafe {
        SDL_SignalCondition(ready);
        SDL_UnlockMutex(mutex);
    }
}

/// # Safety
/// Shut down on the main thread before tearing down SDL or worker services.
/// No submissions or nested shutdowns may occur while joining.
#[no_mangle]
pub unsafe extern "C" fn Host_ShutdownSave() {
    // SAFETY: only the main thread owns the join handle.
    let thread = unsafe { THREAD };
    if thread.is_null() {
        return;
    }
    // SAFETY: the worker and its completion condition are still available.
    unsafe { Host_WaitForSaveThread() };
    // SAFETY: set STOP under the predicate lock. Release it before joining so
    // the worker can return from its wait, inspect STOP and exit.
    unsafe {
        SDL_LockMutex(MUTEX);
        STOP = true;
        SDL_SignalCondition(READY);
        SDL_UnlockMutex(MUTEX);
        SDL_WaitThread(thread, null_mut());
    }
    // SAFETY: join consumed the thread and no worker can touch these objects.
    unsafe {
        THREAD = null_mut();
        SDL_DestroyCondition(READY);
        SDL_DestroyCondition(FINISHED);
        SDL_DestroyMutex(MUTEX);
    }
}
