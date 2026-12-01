// TTOS 1.0 - Local AI Engine Slot & Service State Machine (spec rev 8 §8.12)
// Pure no_std module without kernel externs (reused directly in host tests).
// Rule R13 / §0.4.11: never construct or assign LocalEngineState on the stack at runtime.

use crate::abi::{
    zero_bytes, TtosAiJob, TtosAiParams, TTAI_REQ_DONE, TTAI_REQ_ERROR, TTAI_REQ_RUNNING,
    TTOS_AI_ANSWER_MAX, TTOS_AI_EMIT_MAX, TTOS_AI_ERRTEXT_MAX, TTOS_AI_LOCAL_BUSY,
    TTOS_AI_LOCAL_IDLE, TTOS_AI_LOCAL_NONE, TTOS_AI_LOCAL_READY, TTOS_AI_LOCAL_STARTING,
    TTOS_AI_MODEL_NAME_MAX, TTOS_AI_PROMPT_MAX, TTOS_ERR_AGAIN, TTOS_ERR_INVAL, TTOS_ERR_IO,
    TTOS_ERR_NOENT, TTOS_ERR_PERM, TTOS_ERR_TOOBIG, TTOS_OK,
};
use crate::ai_bridge::route::validate_model_name_slice;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum LocalPhase {
    Free,
    Queued,
    Taken,
    Done,
    Error,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum DoneEvent {
    Ignored,
    Succeeded {
        id: i32,
        pieces: u32,
        bytes: usize,
        ms: u64,
    },
    Failed {
        id: i32,
        err: i32,
    },
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct EngineExitOutcome {
    pub fail_id: Option<(i32, i32)>,
}

pub struct LocalSlot {
    pub id: i32,
    pub owner: u32,
    pub phase: LocalPhase,
    pub params: TtosAiParams,
    pub prompt: [u8; TTOS_AI_PROMPT_MAX],
    pub prompt_len: usize,
    pub answer: [u8; TTOS_AI_ANSWER_MAX],
    pub answer_len: usize,
    pub err: i32,
    pub err_text: [u8; 64],
    pub err_text_len: usize,
    pub start_ms: u64,
    pub pieces: u32,
}

const fn empty_params() -> TtosAiParams {
    TtosAiParams {
        route: 0,
        max_tokens: 0,
        temperature_milli: 0,
        top_p_milli: 0,
        seed: 0,
        model: [0u8; TTOS_AI_MODEL_NAME_MAX],
    }
}

impl LocalSlot {
    pub const fn new() -> Self {
        Self {
            id: 0,
            owner: 0,
            phase: LocalPhase::Free,
            params: empty_params(),
            prompt: [0u8; TTOS_AI_PROMPT_MAX],
            prompt_len: 0,
            answer: [0u8; TTOS_AI_ANSWER_MAX],
            answer_len: 0,
            err: 0,
            err_text: [0u8; 64],
            err_text_len: 0,
            start_ms: 0,
            pieces: 0,
        }
    }

    pub fn reset_inplace(&mut self) {
        self.id = 0;
        self.owner = 0;
        self.phase = LocalPhase::Free;
        self.params.route = 0;
        self.params.max_tokens = 0;
        self.params.temperature_milli = 0;
        self.params.top_p_milli = 0;
        self.params.seed = 0;
        self.params.model.fill(0);
        self.prompt_len = 0;
        self.answer_len = 0;
        self.err = 0;
        self.err_text.fill(0);
        self.err_text_len = 0;
        self.start_ms = 0;
        self.pieces = 0;
    }

    pub fn set_error(&mut self, err_code: i32, msg: &[u8]) {
        self.phase = LocalPhase::Error;
        self.err = err_code;
        let n = msg.len().min(TTOS_AI_ERRTEXT_MAX);
        let mut i = 0usize;
        while i < n {
            let c = msg[i];
            self.err_text[i] = if (0x20..=0x7E).contains(&c) { c } else { b'?' };
            i += 1;
        }
        let mut j = n;
        while j < self.err_text.len() {
            self.err_text[j] = 0;
            j += 1;
        }
        self.err_text_len = n;
    }

    pub fn wipe(&mut self) {
        zero_bytes(&mut self.prompt);
        zero_bytes(&mut self.answer);
        zero_bytes(&mut self.err_text);
        zero_bytes(&mut self.params.model);
        self.params.route = 0;
        self.params.max_tokens = 0;
        self.params.temperature_milli = 0;
        self.params.top_p_milli = 0;
        self.params.seed = 0;
        self.id = 0;
        self.owner = 0;
        self.phase = LocalPhase::Free;
        self.prompt_len = 0;
        self.answer_len = 0;
        self.err = 0;
        self.err_text_len = 0;
        self.start_ms = 0;
        self.pieces = 0;
    }
}

pub struct LocalEngineState {
    pub local_available: bool,
    pub local_state: u8,
    pub engine_pid: u32,
    pub last_taken_id: i32,
    pub local_model: [u8; TTOS_AI_MODEL_NAME_MAX],
    pub local_model_len: usize,
    pub local_requests: u32,
    pub local_tok_s_x10: u32,
    pub slot: LocalSlot,
}

impl LocalEngineState {
    pub const fn new() -> Self {
        Self {
            local_available: false,
            local_state: TTOS_AI_LOCAL_NONE,
            engine_pid: 0,
            last_taken_id: 0,
            local_model: [0u8; TTOS_AI_MODEL_NAME_MAX],
            local_model_len: 0,
            local_requests: 0,
            local_tok_s_x10: 0,
            slot: LocalSlot::new(),
        }
    }

    pub fn init(&mut self, available: bool) {
        self.local_available = available;
        self.local_state = if available {
            TTOS_AI_LOCAL_IDLE
        } else {
            TTOS_AI_LOCAL_NONE
        };
        self.engine_pid = 0;
        self.last_taken_id = 0;
        self.local_model.fill(0);
        self.local_model_len = 0;
        self.local_requests = 0;
        self.local_tok_s_x10 = 0;
        self.slot.reset_inplace();
    }

    /// Checks whether the local slot can accept a new submission right now.
    pub fn check_can_submit(&self) -> Result<(), i32> {
        if self.local_state == TTOS_AI_LOCAL_NONE {
            return Err(TTOS_ERR_NOENT);
        }
        if matches!(self.slot.phase, LocalPhase::Queued | LocalPhase::Taken) {
            return Err(TTOS_ERR_AGAIN);
        }
        Ok(())
    }

    /// Enqueues a validated, default-resolved local request with caller-allocated `id`.
    pub fn enqueue(
        &mut self,
        id: i32,
        owner: u32,
        resolved_params: TtosAiParams,
        prompt: &[u8],
        now_ms: u64,
    ) {
        self.slot.id = id;
        self.slot.owner = owner;
        self.slot.phase = LocalPhase::Queued;
        self.slot.params = resolved_params;
        self.slot.prompt[..prompt.len()].copy_from_slice(prompt);
        self.slot.prompt_len = prompt.len();
        self.slot.answer_len = 0;
        self.slot.err = 0;
        self.slot.err_text_len = 0;
        self.slot.start_ms = now_ms;
        self.slot.pieces = 0;
    }

    /// Reads answer or error text bytes for `id` if it matches the local slot.
    /// Returns `None` if `id` does not belong to the local slot.
    pub fn read(&self, id: i32, offset: usize, out: &mut [u8]) -> Option<(usize, i32)> {
        if id <= 0 || self.slot.phase == LocalPhase::Free || self.slot.id != id {
            return None;
        }
        let (status, src): (i32, &[u8]) = match self.slot.phase {
            LocalPhase::Queued | LocalPhase::Taken => {
                (TTAI_REQ_RUNNING, &self.slot.answer[..self.slot.answer_len])
            }
            LocalPhase::Done => (TTAI_REQ_DONE, &self.slot.answer[..self.slot.answer_len]),
            LocalPhase::Error => (
                TTAI_REQ_ERROR,
                &self.slot.err_text[..self.slot.err_text_len],
            ),
            LocalPhase::Free => return None,
        };

        if offset >= src.len() || out.is_empty() {
            return Some((0, status));
        }
        let take = (src.len() - offset).min(out.len());
        out[..take].copy_from_slice(&src[offset..offset + take]);
        Some((take, status))
    }

    /// Cancels `id` if it is currently QUEUED or TAKEN in the local slot.
    /// Returns `true` if a cancel transition occurred (caller logs `TTOS_AI_LOCAL cancel`).
    pub fn cancel(&mut self, id: i32) -> bool {
        if id <= 0 || self.slot.id != id {
            return false;
        }
        if matches!(self.slot.phase, LocalPhase::Queued | LocalPhase::Taken) {
            self.slot.set_error(TTOS_ERR_NOENT, b"abgebrochen");
            true
        } else {
            false
        }
    }

    pub fn request_owner(&self, id: i32) -> Option<u32> {
        if id > 0 && self.slot.phase != LocalPhase::Free && self.slot.id == id {
            Some(self.slot.owner)
        } else {
            None
        }
    }

    pub fn request_error(&self, id: i32) -> Option<i32> {
        if id > 0 && self.slot.phase != LocalPhase::Free && self.slot.id == id {
            Some(if self.slot.phase == LocalPhase::Error {
                self.slot.err
            } else {
                0
            })
        } else {
            None
        }
    }

    pub fn wanted(&self) -> bool {
        self.local_state == TTOS_AI_LOCAL_IDLE
            && self.slot.phase == LocalPhase::Queued
            && self.engine_pid == 0
    }

    pub fn attach(&mut self, pid: u32) {
        self.engine_pid = pid;
        self.local_state = TTOS_AI_LOCAL_STARTING;
    }

    /// Handles failed engine start (`ttai_local_start_failed`).
    /// Returns `Some(id)` if a QUEUED request transitioned to ERROR (caller logs fail).
    pub fn start_failed(&mut self) -> Option<i32> {
        let failed_id = if self.slot.phase == LocalPhase::Queued {
            let id = self.slot.id;
            self.slot
                .set_error(TTOS_ERR_NOENT, b"Lokale Engine nicht verfuegbar");
            Some(id)
        } else {
            None
        };
        self.engine_pid = 0;
        self.last_taken_id = 0;
        self.local_model.fill(0);
        self.local_model_len = 0;
        self.local_state = if self.local_available {
            TTOS_AI_LOCAL_IDLE
        } else {
            TTOS_AI_LOCAL_NONE
        };
        failed_id
    }

    /// Handles exit of `engine_pid` (`ttai_proc_exited` when `pid == engine_pid`).
    pub fn on_engine_exited(&mut self) -> EngineExitOutcome {
        let was_starting = self.local_state == TTOS_AI_LOCAL_STARTING;
        self.engine_pid = 0;
        self.last_taken_id = 0;
        self.local_model.fill(0);
        self.local_model_len = 0;

        let fail_id = if self.slot.phase == LocalPhase::Taken {
            let id = self.slot.id;
            self.slot.set_error(TTOS_ERR_IO, b"Lokale Engine beendet");
            Some((id, TTOS_ERR_IO))
        } else if was_starting && self.slot.phase == LocalPhase::Queued {
            let id = self.slot.id;
            self.slot
                .set_error(TTOS_ERR_NOENT, b"Lokale Engine konnte nicht starten");
            Some((id, TTOS_ERR_NOENT))
        } else {
            None
        };

        self.local_state = if self.local_available {
            TTOS_AI_LOCAL_IDLE
        } else {
            TTOS_AI_LOCAL_NONE
        };
        EngineExitOutcome { fail_id }
    }

    pub fn serve_ready(&mut self, pid: u32, model: &[u8]) -> i32 {
        if self.engine_pid == 0 || pid != self.engine_pid {
            return TTOS_ERR_PERM;
        }
        if self.local_state != TTOS_AI_LOCAL_STARTING {
            return TTOS_ERR_INVAL;
        }
        if !validate_model_name_slice(model) {
            return TTOS_ERR_INVAL;
        }
        self.local_model.fill(0);
        self.local_model[..model.len()].copy_from_slice(model);
        self.local_model_len = model.len();
        self.local_state = TTOS_AI_LOCAL_READY;
        TTOS_OK
    }

    /// `ttai_serve_take`: returns `(result_code_or_id, forgotten_job_id_if_any)`.
    pub fn serve_take(
        &mut self,
        pid: u32,
        out_job: &mut TtosAiJob,
        out_prompt: &mut [u8],
    ) -> (i32, Option<i32>) {
        if self.engine_pid == 0 || pid != self.engine_pid {
            return (TTOS_ERR_PERM, None);
        }

        let mut forgotten_id: Option<i32> = None;
        if self.local_state == TTOS_AI_LOCAL_BUSY {
            if self.slot.phase == LocalPhase::Taken && self.slot.id == self.last_taken_id {
                forgotten_id = Some(self.slot.id);
                self.slot.set_error(TTOS_ERR_IO, b"Engine-Fehler");
            }
            self.last_taken_id = 0;
            self.local_state = TTOS_AI_LOCAL_READY;
        }

        if self.local_state == TTOS_AI_LOCAL_READY && self.slot.phase == LocalPhase::Queued {
            if out_prompt.len() < self.slot.prompt_len {
                return (TTOS_ERR_INVAL, forgotten_id);
            }
            out_prompt[..self.slot.prompt_len]
                .copy_from_slice(&self.slot.prompt[..self.slot.prompt_len]);
            out_job.id = self.slot.id;
            out_job.prompt_len = self.slot.prompt_len as u32;
            out_job.params = self.slot.params;

            self.slot.phase = LocalPhase::Taken;
            self.slot.answer_len = 0;
            self.slot.pieces = 0;
            self.last_taken_id = self.slot.id;
            self.local_state = TTOS_AI_LOCAL_BUSY;
            return (self.slot.id, forgotten_id);
        }

        (TTOS_ERR_AGAIN, forgotten_id)
    }

    pub fn serve_emit(&mut self, pid: u32, id: i32, data: &[u8]) -> i32 {
        if self.engine_pid == 0 || pid != self.engine_pid {
            return TTOS_ERR_PERM;
        }
        if data.is_empty() || data.len() > TTOS_AI_EMIT_MAX {
            return TTOS_ERR_INVAL;
        }
        if self.slot.phase != LocalPhase::Taken || id <= 0 || id != self.slot.id {
            return TTOS_ERR_NOENT;
        }
        let avail = TTOS_AI_ANSWER_MAX - self.slot.answer_len;
        if data.len() > avail {
            if avail > 0 {
                self.slot.answer[self.slot.answer_len..TTOS_AI_ANSWER_MAX]
                    .copy_from_slice(&data[..avail]);
                self.slot.answer_len = TTOS_AI_ANSWER_MAX;
            }
            return TTOS_ERR_TOOBIG;
        }
        let end = self.slot.answer_len + data.len();
        self.slot.answer[self.slot.answer_len..end].copy_from_slice(data);
        self.slot.answer_len = end;
        self.slot.pieces = self.slot.pieces.saturating_add(1);
        TTOS_OK
    }

    pub fn serve_done(
        &mut self,
        pid: u32,
        id: i32,
        err_text: &[u8],
        now_ms: u64,
    ) -> Result<DoneEvent, i32> {
        if self.engine_pid == 0 || pid != self.engine_pid {
            return Err(TTOS_ERR_PERM);
        }
        if err_text.len() > TTOS_AI_ERRTEXT_MAX {
            return Err(TTOS_ERR_INVAL);
        }
        if id <= 0 || id != self.last_taken_id {
            return Err(TTOS_ERR_NOENT);
        }

        self.local_state = TTOS_AI_LOCAL_READY;
        self.last_taken_id = 0;

        if self.slot.phase == LocalPhase::Taken && self.slot.id == id {
            if err_text.is_empty() {
                self.slot.phase = LocalPhase::Done;
                self.slot.err = 0;
                self.local_requests = self.local_requests.wrapping_add(1);
                let elapsed = now_ms.saturating_sub(self.slot.start_ms);
                let denom = if elapsed == 0 { 1 } else { elapsed };
                let rate = (self.slot.pieces as u64).saturating_mul(10_000) / denom;
                self.local_tok_s_x10 = if rate > u32::MAX as u64 {
                    u32::MAX
                } else {
                    rate as u32
                };
                return Ok(DoneEvent::Succeeded {
                    id,
                    pieces: self.slot.pieces,
                    bytes: self.slot.answer_len,
                    ms: elapsed,
                });
            } else {
                self.slot.set_error(TTOS_ERR_IO, err_text);
                return Ok(DoneEvent::Failed {
                    id,
                    err: TTOS_ERR_IO,
                });
            }
        }

        Ok(DoneEvent::Ignored)
    }

    pub fn wipe(&mut self) {
        self.slot.wipe();
        zero_bytes(&mut self.local_model);
        self.local_model_len = 0;
        self.local_available = false;
        self.local_state = TTOS_AI_LOCAL_NONE;
        self.engine_pid = 0;
        self.last_taken_id = 0;
        self.local_requests = 0;
        self.local_tok_s_x10 = 0;
    }
}
