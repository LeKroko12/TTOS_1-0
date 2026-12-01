#![no_std]

use core::panic::PanicInfo;

pub mod abi;
pub mod ai_bridge;
pub mod crypto;
pub mod klog;
pub mod net_sec;
pub mod sandbox;
pub mod ttfs;
pub mod wipe;

#[panic_handler]
fn panic(info: &PanicInfo) -> ! {
    let mut buf = klog::LogBuf::new();
    buf.push_str("TTOS_PANIC rust: ");
    if let Some(loc) = info.location() {
        buf.push_str(loc.file());
        buf.push_str(":");
        buf.push_u32(loc.line());
    } else {
        buf.push_str("<unknown>:0");
    }
    klog::log_bytes(buf.as_bytes());

    loop {
        unsafe {
            core::arch::asm!("cli; hlt", options(nomem, nostack));
        }
    }
}
