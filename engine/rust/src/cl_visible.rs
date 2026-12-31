// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

/// Relinked actors, client effects, streams and HW explosions share one list.
/// Only build a renderer record when its pointer can be published this frame.
pub(crate) fn append<T>(
    list: &mut [*mut T], count: &mut i32, build: impl FnOnce() -> *mut T,
) -> Option<*mut T> {
    let next = list.get_mut(*count as usize)?;
    let entity = build();
    *next = entity;
    *count += 1;
    Some(entity)
}

#[test]
fn mixed_visible_pool_capacity() {
    use core::ptr;
    let mut actor = 1;
    let mut stream = 2;
    let mut list = [ptr::null_mut(); 2];
    let mut count = 0;
    let actor_ptr = ptr::from_mut(&mut actor);
    let stream_ptr = ptr::from_mut(&mut stream);
    assert!(append::<i32>(&mut [], &mut count, || panic!("built without storage")).is_none());
    append(&mut list, &mut count, || actor_ptr);
    append(&mut list, &mut count, || stream_ptr);
    assert!(append(&mut list, &mut count, || panic!("built a rejected stream")).is_none());
    assert_eq!(count, 2);
    assert_eq!(list, [actor_ptr, stream_ptr]);
    count = 0;
    assert_eq!(append(&mut list, &mut count, || stream_ptr), Some(stream_ptr));
    assert_eq!(&list[..count as usize], &[stream_ptr]);
}
