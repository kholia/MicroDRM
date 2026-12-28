// USB endpoint buffers live in device memory, where newlib's unaligned
// halfword loads can fault even with the Cortex-M unaligned trap disabled.
#[unsafe(no_mangle)]
unsafe extern "C" fn __wrap_memcpy(dst: *mut u8, src: *const u8, len: usize) -> *mut u8 {
    const DPRAM: core::ops::Range<usize> = 0x5010_0000..0x5010_1000;
    if !(DPRAM.contains(&src.addr()) || DPRAM.contains(&dst.addr())) {
        unsafe extern "C" {
            fn __real_memcpy(dst: *mut u8, src: *const u8, len: usize) -> *mut u8;
        }
        // SAFETY: The original call guarantees valid, non-overlapping buffers.
        return unsafe { __real_memcpy(dst, src, len) };
    }
    for offset in 0..len {
        // SAFETY: The USB driver owns these buffers for the duration of the copy.
        unsafe {
            dst.add(offset)
                .write_volatile(src.add(offset).read_volatile())
        };
    }
    dst
}
