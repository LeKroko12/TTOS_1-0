#pragma once

/*
 * TTOS 1.0 - Shared ABI: AI requests (local engine /bin/llm.elf, host bridge)
 *
 * FROZEN INTERFACE (owner: architect, spec rev 8 §4.6, §4.9). Kernel side:
 * sched_abi (kernel/syscall/sys_ai.cpp), rust_drivers (rust_modules/ai_bridge).
 * User side: libttos (ttos_ai_*), /bin/llm.elf (engine service).
 *
 * TTOS_SYS_AI_STREAM buffers:
 *   SUBMIT: [ttos_ai_params_t][prompt], len = sizeof(params) + 1..TTOS_AI_PROMPT_MAX
 *   READ  : answer bytes (UTF-8; whole code points while the request runs)
 *   INFO  : ttos_ai_info_t
 * TTOS_SYS_AI_SERVE (engine process only):
 *   READY : model name   TAKE: [ttos_ai_job_t][prompt]   EMIT: answer piece
 *   DONE  : empty (success) or ASCII error text
 */

#include "ttos/abi/types.h"
#include "ttos/abi/net.h"     /* TTOS_AI_PROMPT_MAX, TTOS_AI_ANSWER_MAX */

#define TTOS_AI_ROUTE_DEFAULT   0u   /* system setting (TT-Settings > KI)             */
#define TTOS_AI_ROUTE_LOCAL     1u   /* local engine, nothing leaves the machine      */
#define TTOS_AI_ROUTE_HOST      2u   /* host bridge over COM2 (needs TTOS_CAP_NET)    */

#define TTOS_AI_OP_SUBMIT       1u
#define TTOS_AI_OP_READ         2u
#define TTOS_AI_OP_CANCEL       3u
#define TTOS_AI_OP_INFO         4u

#define TTOS_AI_SERVE_READY     1u
#define TTOS_AI_SERVE_TAKE      2u
#define TTOS_AI_SERVE_EMIT      3u
#define TTOS_AI_SERVE_DONE      4u

#define TTOS_AI_LOCAL_NONE      0u   /* no model or no /bin/llm.elf                   */
#define TTOS_AI_LOCAL_IDLE      1u   /* available, engine is started on demand        */
#define TTOS_AI_LOCAL_STARTING  2u   /* engine spawned, loading the model             */
#define TTOS_AI_LOCAL_READY     3u   /* engine waits for a job                        */
#define TTOS_AI_LOCAL_BUSY      4u   /* engine generates                              */

#define TTOS_AI_SRC_DEFAULT     0u   /* boot default (stealth or no COM2 -> local)    */
#define TTOS_AI_SRC_USER        1u   /* changed at runtime                            */
#define TTOS_AI_SRC_DB          2u   /* loaded from /system/sandbox.db                */

#define TTOS_AI_TEMP_DEFAULT        0xFFFFFFFFu  /* -> 800 (0.8)                       */
#define TTOS_AI_MAX_TOKENS_DEFAULT  256u
#define TTOS_AI_MAX_TOKENS_MAX      1024u
#define TTOS_AI_EMIT_MAX            1024u        /* bytes per TTOS_AI_SERVE_EMIT       */
#define TTOS_AI_ERRTEXT_MAX         60u          /* bytes of a TTOS_AI_SERVE_DONE text */
#define TTOS_AI_MODEL_NAME_MAX      24u          /* incl. NUL; [A-Za-z0-9._-]          */

typedef struct ttos_ai_params {
    uint32_t route;              /* TTOS_AI_ROUTE_*                                       */
    uint32_t max_tokens;         /* local: 0 = default, 1..TTOS_AI_MAX_TOKENS_MAX          */
    uint32_t temperature_milli;  /* local: 0..2000 (0 = greedy) or TTOS_AI_TEMP_DEFAULT    */
    uint32_t top_p_milli;        /* local: 0 = default (900), 1..1000 (1000 = off)         */
    uint64_t seed;               /* local: 0 = random                                     */
    char     model[TTOS_AI_MODEL_NAME_MAX]; /* local: "" = /models/default, else dir name */
} ttos_ai_params_t;
TTOS_STATIC_ASSERT(sizeof(ttos_ai_params_t) == 48, "ttos_ai_params_t must be 48 bytes");

typedef struct ttos_ai_job {
    int32_t          id;          /* request id >= 1                                      */
    uint32_t         prompt_len;  /* 1..TTOS_AI_PROMPT_MAX bytes following this header     */
    ttos_ai_params_t params;      /* route LOCAL, every default resolved, seed != 0        */
} ttos_ai_job_t;
TTOS_STATIC_ASSERT(sizeof(ttos_ai_job_t) == 56, "ttos_ai_job_t must be 56 bytes");

typedef struct ttos_ai_info {
    uint8_t  route;              /* current route: TTOS_AI_ROUTE_LOCAL or _HOST           */
    uint8_t  route_source;       /* TTOS_AI_SRC_*                                          */
    uint8_t  local_state;        /* TTOS_AI_LOCAL_*                                        */
    uint8_t  host_state;         /* 0 none, 1 waiting, 2 connected, 3 blocked              */
    uint8_t  stealth;            /* 1 = stealth mode                                       */
    uint8_t  route_saved;        /* 1 = a route is stored in /system/sandbox.db            */
    uint8_t  _pad[2];
    uint32_t local_requests;     /* finished local requests since boot                    */
    uint32_t local_tok_s_x10;    /* pieces per second of the last local request, x10       */
    char     local_model[TTOS_AI_MODEL_NAME_MAX]; /* loaded model, "" = none yet           */
    char     host_model[48];     /* host model, "" if not connected                        */
} ttos_ai_info_t;
TTOS_STATIC_ASSERT(sizeof(ttos_ai_info_t) == 88, "ttos_ai_info_t must be 88 bytes");
