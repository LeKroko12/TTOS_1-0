// TTOS 1.0 - AI Route State & Parameter Validation (spec rev 8 §4.9, §7.20, §8.12)
// Pure no_std module without kernel externs (reused directly in host tests).

use crate::abi::{
    TtosAiParams, TTOS_AI_MAX_TOKENS_DEFAULT, TTOS_AI_MAX_TOKENS_MAX, TTOS_AI_MODEL_NAME_MAX,
    TTOS_AI_ROUTE_HOST, TTOS_AI_ROUTE_LOCAL, TTOS_AI_SRC_DB, TTOS_AI_SRC_DEFAULT, TTOS_AI_SRC_USER,
    TTOS_AI_TEMP_DEFAULT, TTOS_ERR_INVAL,
};

pub const DEFAULT_TEMPERATURE_MILLI: u32 = 800;
pub const MAX_TEMPERATURE_MILLI: u32 = 2000;
pub const DEFAULT_TOP_P_MILLI: u32 = 900;
pub const MAX_TOP_P_MILLI: u32 = 1000;

#[inline]
pub fn is_valid_model_char(c: u8) -> bool {
    c.is_ascii_alphanumeric() || matches!(c, b'.' | b'_' | b'-')
}

/// Validates a non-empty engine model name slice (1..=23 bytes, `[A-Za-z0-9._-]`).
pub fn validate_model_name_slice(name: &[u8]) -> bool {
    if name.is_empty() || name.len() >= TTOS_AI_MODEL_NAME_MAX {
        return false;
    }
    let mut i = 0usize;
    while i < name.len() {
        if !is_valid_model_char(name[i]) {
            return false;
        }
        i += 1;
    }
    true
}

/// Validates `TtosAiParams` per spec rev 8 §4.9 & §8.12.
/// Returns the length of `params.model` before its NUL terminator on success.
pub fn validate_params(p: &TtosAiParams) -> Result<usize, i32> {
    if p.route > TTOS_AI_ROUTE_HOST {
        return Err(TTOS_ERR_INVAL);
    }
    if p.max_tokens > TTOS_AI_MAX_TOKENS_MAX {
        return Err(TTOS_ERR_INVAL);
    }
    if p.temperature_milli > MAX_TEMPERATURE_MILLI && p.temperature_milli != TTOS_AI_TEMP_DEFAULT {
        return Err(TTOS_ERR_INVAL);
    }
    if p.top_p_milli > MAX_TOP_P_MILLI {
        return Err(TTOS_ERR_INVAL);
    }

    let mut nul_pos: Option<usize> = None;
    let mut i = 0usize;
    while i < TTOS_AI_MODEL_NAME_MAX {
        let c = p.model[i];
        if c == 0 {
            nul_pos = Some(i);
            break;
        }
        if !is_valid_model_char(c) {
            return Err(TTOS_ERR_INVAL);
        }
        i += 1;
    }
    match nul_pos {
        Some(len) => Ok(len),
        None => Err(TTOS_ERR_INVAL),
    }
}

/// Resolves all defaults for a validated local request (spec rev 8 §7.20).
/// `rand_seed` is only used when `p.seed == 0`; the resulting seed is guaranteed non-zero.
pub fn resolve_local_params(p: &TtosAiParams, model_len: usize, rand_seed: u64) -> TtosAiParams {
    let mut model = [0u8; TTOS_AI_MODEL_NAME_MAX];
    let n = model_len.min(TTOS_AI_MODEL_NAME_MAX - 1);
    let mut i = 0usize;
    while i < n {
        model[i] = p.model[i];
        i += 1;
    }

    let seed = if p.seed != 0 {
        p.seed
    } else if rand_seed != 0 {
        rand_seed
    } else {
        1
    };

    TtosAiParams {
        route: TTOS_AI_ROUTE_LOCAL,
        max_tokens: if p.max_tokens == 0 {
            TTOS_AI_MAX_TOKENS_DEFAULT
        } else {
            p.max_tokens
        },
        temperature_milli: if p.temperature_milli == TTOS_AI_TEMP_DEFAULT {
            DEFAULT_TEMPERATURE_MILLI
        } else {
            p.temperature_milli
        },
        top_p_milli: if p.top_p_milli == 0 {
            DEFAULT_TOP_P_MILLI
        } else {
            p.top_p_milli
        },
        seed,
        model,
    }
}

pub fn route_name(route: u32) -> &'static str {
    if route == TTOS_AI_ROUTE_HOST {
        "host"
    } else {
        "local"
    }
}

pub struct RouteState {
    pub route: u32,
    pub route_source: u8,
    pub saved_route: u8,
    pub stealth: bool,
}

impl RouteState {
    pub const fn new() -> Self {
        Self {
            route: TTOS_AI_ROUTE_LOCAL,
            route_source: TTOS_AI_SRC_DEFAULT,
            saved_route: 0,
            stealth: false,
        }
    }

    /// Boot step 8c default route selection (spec rev 8 §8.12):
    /// stealth or no COM2 -> LOCAL, else HOST.
    pub fn init_default(&mut self, com2_present: bool, stealth: bool) {
        self.stealth = stealth;
        self.route = if stealth || !com2_present {
            TTOS_AI_ROUTE_LOCAL
        } else {
            TTOS_AI_ROUTE_HOST
        };
        self.route_source = TTOS_AI_SRC_DEFAULT;
        self.saved_route = 0;
    }

    /// Runtime user route change (`ttai_set_route`).
    pub fn set_user(&mut self, route: u32, persist: bool) -> Result<(), i32> {
        if route != TTOS_AI_ROUTE_LOCAL && route != TTOS_AI_ROUTE_HOST {
            return Err(TTOS_ERR_INVAL);
        }
        self.route = route;
        self.route_source = TTOS_AI_SRC_USER;
        if persist {
            self.saved_route = route as u8;
        }
        Ok(())
    }

    /// Applies a route loaded from `/system/sandbox.db` (v in {1, 2}).
    /// Returns `true` if the active route was updated (source was not USER).
    pub fn apply_db(&mut self, v: u32) -> bool {
        if v != TTOS_AI_ROUTE_LOCAL && v != TTOS_AI_ROUTE_HOST {
            return false;
        }
        self.saved_route = v as u8;
        if self.route_source != TTOS_AI_SRC_USER {
            self.route = v;
            self.route_source = TTOS_AI_SRC_DB;
            true
        } else {
            false
        }
    }

    pub fn wipe(&mut self) {
        self.route = 0;
        self.route_source = 0;
        self.saved_route = 0;
        self.stealth = false;
    }
}
