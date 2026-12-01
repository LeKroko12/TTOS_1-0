// TTOS 1.0 - IPv4 Configuration Validation Helpers (spec rev 7 §8.5)
// Pure no_std logic, also unit-tested on the host.

use crate::abi::{
    TtnetIpcfg, TTNET_IPCFG_DHCP, TTNET_IPCFG_SRC_CMDLINE, TTNET_IPCFG_SRC_DB,
    TTNET_IPCFG_SRC_USER, TTNET_IPCFG_STATIC, TTOS_ERR_INVAL, TTOS_OK,
};

pub fn ipv4_mask(prefix_len: u8) -> u32 {
    if prefix_len == 0 {
        0
    } else if prefix_len >= 32 {
        u32::MAX
    } else {
        !0u32 << (32 - prefix_len)
    }
}

pub fn ipv4_same_subnet(a: [u8; 4], b: [u8; 4], prefix_len: u8) -> bool {
    let mask = ipv4_mask(prefix_len);
    (u32::from_be_bytes(a) & mask) == (u32::from_be_bytes(b) & mask)
}

/// Validates a `TtnetIpcfg` strictly according to spec rev 7 §8.5.
/// Returns `Ok(())` or `Err(TTOS_ERR_INVAL)`.
pub fn validate_ipcfg(cfg: &TtnetIpcfg) -> Result<(), i32> {
    if cfg.mode != TTNET_IPCFG_DHCP && cfg.mode != TTNET_IPCFG_STATIC {
        return Err(TTOS_ERR_INVAL);
    }
    if cfg.source != TTNET_IPCFG_SRC_USER
        && cfg.source != TTNET_IPCFG_SRC_CMDLINE
        && cfg.source != TTNET_IPCFG_SRC_DB
    {
        return Err(TTOS_ERR_INVAL);
    }
    if cfg.persist != 0 && cfg.persist != 1 {
        return Err(TTOS_ERR_INVAL);
    }

    if cfg.mode == TTNET_IPCFG_STATIC {
        if cfg.prefix_len < 1 || cfg.prefix_len > 30 {
            return Err(TTOS_ERR_INVAL);
        }

        // IP must not be 0.0.0.0, 127/8, multicast (224/4), or 255.255.255.255
        if cfg.ip == [0, 0, 0, 0]
            || cfg.ip[0] == 127
            || (cfg.ip[0] & 0xF0) == 0xE0
            || cfg.ip == [255, 255, 255, 255]
        {
            return Err(TTOS_ERR_INVAL);
        }

        // IP must not be network or broadcast address of the prefix
        let mask = ipv4_mask(cfg.prefix_len);
        let host_mask = !mask;
        let ip_u32 = u32::from_be_bytes(cfg.ip);
        let host_bits = ip_u32 & host_mask;
        if host_bits == 0 || host_bits == host_mask {
            return Err(TTOS_ERR_INVAL);
        }

        // Gateway: 0.0.0.0 or inside own subnet and != ip
        if cfg.gateway != [0, 0, 0, 0] {
            if !ipv4_same_subnet(cfg.gateway, cfg.ip, cfg.prefix_len) || cfg.gateway == cfg.ip {
                return Err(TTOS_ERR_INVAL);
            }
        }

        // DNS: arbitrary except multicast (224/4) or broadcast (255.255.255.255)
        if (cfg.dns[0] & 0xF0) == 0xE0 || cfg.dns == [255, 255, 255, 255] {
            return Err(TTOS_ERR_INVAL);
        }
    }

    let _ = TTOS_OK;
    Ok(())
}
