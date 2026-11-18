#![no_std]
#![allow(dead_code)]

use core::panic::PanicInfo;

pub mod ttfs;

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {
        unsafe {
            core::arch::asm!("cli; hlt", options(nomem, nostack));
        }
    }
}
