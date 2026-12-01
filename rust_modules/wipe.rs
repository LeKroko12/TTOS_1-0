// TTOS 1.0 - Zero-Trace Rust State Wipe (spec rev 7 §8.11, abi/kernel_rust.h A.7)
// Called once during shutdown after cli and Vfs::lock(). Last Rust call (Rule R16).

use crate::abi::wipe_fence;
use crate::{ai_bridge, crypto, klog, net_sec, sandbox, ttfs};

#[no_mangle]
pub extern "C" fn ttos_rust_wipe() {
    ttfs::wipe();
    crypto::wipe();
    net_sec::wipe();
    ai_bridge::wipe();
    sandbox::wipe();
    wipe_fence();
    klog::log_str("TTOS_RUST_WIPE ok");
}
