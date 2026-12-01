/* TTOS 1.0 - libttos AI request API (spec rev 8 §4.9, §10.10)
 *
 * Wrappers around TTOS_SYS_AI_STREAM (46, any program) and TTOS_SYS_AI_SERVE
 * (47, only the local engine service /bin/llm.elf --serve). All wrappers
 * return the raw kernel result (>= 0 success, TTOS_ERR_* < 0); errno is not
 * touched. Prompt copies made here are zeroed after use.
 */

#include "ttos.h"

/* Zeroing that the compiler may not drop (buffers held prompt text). */
static void ai_wipe(void* p, size_t n) {
    volatile uint8_t* b = (volatile uint8_t*)p;
    while (n-- > 0) {
        *b++ = 0;
    }
}

/* ---- requests (AI_STREAM) --------------------------------------------------- */

void ttos_ai_params_init(ttos_ai_params_t* p) {
    if (p == NULL) {
        return;
    }
    memset(p, 0, sizeof(*p));
    p->route = TTOS_AI_ROUTE_DEFAULT;
    p->max_tokens = 0;                          /* -> TTOS_AI_MAX_TOKENS_DEFAULT */
    p->temperature_milli = TTOS_AI_TEMP_DEFAULT; /* -> 800 */
    p->top_p_milli = 0;                         /* -> 900 */
    p->seed = 0;                                /* -> random */
    p->model[0] = '\0';                         /* -> /models/default */
}

int64_t ttos_ai_submit(const ttos_ai_params_t* p_or_null, const char* prompt, size_t len,
                       int64_t timeout_ms) {
    if (prompt == NULL && len > 0) {
        return TTOS_ERR_FAULT;
    }
    if (len > TTOS_AI_PROMPT_MAX) {
        return TTOS_ERR_TOOBIG;
    }
    size_t total = sizeof(ttos_ai_params_t) + len;
    uint8_t* buf = (uint8_t*)malloc(total);
    if (buf == NULL) {
        return TTOS_ERR_NOMEM;
    }
    if (p_or_null != NULL) {
        memcpy(buf, p_or_null, sizeof(ttos_ai_params_t));
    } else {
        ttos_ai_params_t def;
        ttos_ai_params_init(&def);
        memcpy(buf, &def, sizeof(def));
    }
    if (len > 0) {
        memcpy(buf + sizeof(ttos_ai_params_t), prompt, len);
    }
    int64_t r = ttos_syscall5(TTOS_SYS_AI_STREAM, (uint64_t)TTOS_AI_OP_SUBMIT, 0,
                              (uint64_t)(uintptr_t)buf, (uint64_t)total, (uint64_t)timeout_ms);
    ai_wipe(buf, total);
    free(buf);
    return r;
}

int64_t ttos_ai_read(int64_t id, char* buf, size_t cap, int64_t timeout_ms) {
    return ttos_syscall5(TTOS_SYS_AI_STREAM, (uint64_t)TTOS_AI_OP_READ, (uint64_t)id,
                         (uint64_t)(uintptr_t)buf, (uint64_t)cap, (uint64_t)timeout_ms);
}

int64_t ttos_ai_cancel(int64_t id) {
    return ttos_syscall5(TTOS_SYS_AI_STREAM, (uint64_t)TTOS_AI_OP_CANCEL, (uint64_t)id, 0, 0, 0);
}

int64_t ttos_ai_info(ttos_ai_info_t* out) {
    return ttos_syscall5(TTOS_SYS_AI_STREAM, (uint64_t)TTOS_AI_OP_INFO, 0,
                         (uint64_t)(uintptr_t)out, (uint64_t)sizeof(ttos_ai_info_t), 0);
}

/* ---- engine service (AI_SERVE) ---------------------------------------------- */

/* [ttos_ai_job_t][prompt] as delivered by TAKE (spec rev 8 §4.9). */
static uint8_t g_take_buf[sizeof(ttos_ai_job_t) + TTOS_AI_PROMPT_MAX];

int64_t ttos_ai_serve_ready(const char* model) {
    if (model == NULL) {
        return TTOS_ERR_FAULT;
    }
    return ttos_syscall5(TTOS_SYS_AI_SERVE, (uint64_t)TTOS_AI_SERVE_READY, 0,
                         (uint64_t)(uintptr_t)model, (uint64_t)strlen(model), 0);
}

int64_t ttos_ai_serve_take(ttos_ai_job_t* job, char* prompt, size_t cap, int64_t timeout_ms) {
    int64_t id = ttos_syscall5(TTOS_SYS_AI_SERVE, (uint64_t)TTOS_AI_SERVE_TAKE, 0,
                               (uint64_t)(uintptr_t)g_take_buf, (uint64_t)sizeof(g_take_buf),
                               (uint64_t)timeout_ms);
    if (id < 0) {
        return id;
    }
    ttos_ai_job_t hdr;
    memcpy(&hdr, g_take_buf, sizeof(hdr));
    size_t plen = hdr.prompt_len;
    if (plen > TTOS_AI_PROMPT_MAX) {
        plen = TTOS_AI_PROMPT_MAX;
    }
    if (job != NULL) {
        memcpy(job, &hdr, sizeof(hdr));
    }
    int64_t r = id;
    if (prompt == NULL || cap <= plen) {
        /* at most cap prompt bytes, no NUL; the job counts as taken anyway */
        if (prompt != NULL && cap > 0) {
            memcpy(prompt, g_take_buf + sizeof(ttos_ai_job_t), cap);
        }
        r = TTOS_ERR_TOOBIG;
    } else {
        memcpy(prompt, g_take_buf + sizeof(ttos_ai_job_t), plen);
        prompt[plen] = '\0';
    }
    ai_wipe(g_take_buf, sizeof(ttos_ai_job_t) + plen);
    return r;
}

int64_t ttos_ai_serve_emit(int64_t id, const char* data, size_t len) {
    return ttos_syscall5(TTOS_SYS_AI_SERVE, (uint64_t)TTOS_AI_SERVE_EMIT, (uint64_t)id,
                         (uint64_t)(uintptr_t)data, (uint64_t)len, 0);
}

int64_t ttos_ai_serve_done(int64_t id, const char* error_or_null) {
    size_t len = (error_or_null != NULL) ? strlen(error_or_null) : 0;
    return ttos_syscall5(TTOS_SYS_AI_SERVE, (uint64_t)TTOS_AI_SERVE_DONE, (uint64_t)id,
                         (uint64_t)(uintptr_t)error_or_null, (uint64_t)len, 0);
}
