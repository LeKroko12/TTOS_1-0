/*
 * TTOS 1.0 - /bin/llm.elf: local mini LLM engine (llama2.c port, spec rev 8 §7.18)
 *
 *   llm [-m <modell>] [-n <max_tokens>] [-t <temperatur>] [-p <top_p>] [-s <seed>] [--] <prompt...>
 *   llm --info       models below /models with header values and license
 *   llm --selftest   deterministic test against the pinned values of spec rev 8 §11.8
 *   llm --serve      AI service, started only by the kernel (proc::llm_service_poll)
 *
 * In service mode no prompt or answer text is ever printed (spec rev 8 §9.5);
 * prompt buffer, token array and KV cache are zero-filled after every job.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "llm_engine.h"
#include "ttos.h"

#define LLM_EXIT_OK     0
#define LLM_EXIT_FAIL   1
#define LLM_EXIT_USAGE  2
#define LLM_EXIT_LOAD   3

#define CLI_PROMPT_MAX  TTOS_AI_PROMPT_MAX

/* ---- pinned reference values (spec rev 8 §11.8) ----------------------------------- */

#define REF_MODEL          "stories260K"
#define REF_MODEL_PATH     "/models/stories260K/model.bin"
#define REF_TOKENIZER_PATH "/models/stories260K/tokenizer.bin"
#define REF_MODEL_SIZE     1056540ull
#define REF_TOKENIZER_SIZE 6227ull
#define REF_MAX_TOKEN_LEN  7
#define REF_PROMPT         "Once upon a time"
#define REF_TOKENS         60

static const int32_t REF_HEADER[7] = {64, 172, 5, 8, 4, 512, 512};
static const int REF_PROMPT_IDS[5] = {1, 403, 407, 261, 378};
static const int REF_IDS[REF_TOKENS] = {
    432, 383, 286, 261, 376, 298, 315, 421, 395, 317, 426, 338, 401, 396, 267,
    337, 410, 408, 419, 292, 411, 322, 265, 282, 295, 433, 426, 385, 328, 432,
    358, 394, 261, 370, 432, 352, 266, 268, 388, 426, 338, 391, 266, 267, 337,
    335, 312, 432, 398, 312, 286, 267, 414, 270, 333, 415, 426, 13,  438, 310,
};
static const char REF_TEXT[] =
    ", there was a little girl named Lily. She loved to play outside in the park. One day, "
    "she saw a big, red ball. She wanted to play with it, but it was too high.\nLily";

/* ---- shared helpers ----------------------------------------------------------------- */

static llm_model_t g_model;
static llm_model_t g_next_model;
static char        g_prompt[TTOS_AI_PROMPT_MAX + 1];

static void tok_s(uint64_t tokens, uint64_t ms, unsigned* whole, unsigned* tenth) {
    const uint64_t x10 = tokens * 10000u / (ms == 0 ? 1u : ms);
    *whole = (unsigned)(x10 / 10u);
    *tenth = (unsigned)(x10 % 10u);
}

static uint64_t seed_from_clock(void) {
    uint64_t s = ttos_uptime_ms();
    s ^= (uint64_t)ttos_getpid() << 32;
    return s != 0 ? s : 1u;
}

static void usage(void) {
    fprintf(stderr,
            "Nutzung: llm [-m <modell>] [-n <max_tokens>] [-t <temperatur>] [-p <top_p>] "
            "[-s <seed>] [--] <prompt...>\n"
            "         llm --info | --selftest\n"
            "Standard: -n 256 -t 0.8 -p 0.9, Modell aus /models/default\n");
}

/* ---- CLI (§7.18 no. 6) ---------------------------------------------------------------- */

static int cli_piece(void* ctx, int token, const char* piece, size_t len) {
    (void)ctx;
    (void)token;
    if (len > 0) {
        fwrite(piece, 1, len, stdout);
        fflush(stdout);
    }
    return 0;
}

static int parse_long(const char* s, long lo, long hi, long* out) {
    char* end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s || *end != '\0' || v < lo || v > hi) {
        return 0;
    }
    *out = v;
    return 1;
}

static int parse_real(const char* s, double lo, double hi, double* out) {
    char* end = NULL;
    double v = strtod(s, &end);
    if (end == s || *end != '\0' || !(v >= lo && v <= hi)) {
        return 0;
    }
    *out = v;
    return 1;
}

static int run_cli(int argc, char** argv) {
    const char* model = NULL;
    long max_tokens = (long)TTOS_AI_MAX_TOKENS_DEFAULT;
    double temperature = 0.8;
    double topp = 0.9;
    uint64_t seed = 0;

    int i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        const char* opt = argv[i];
        if (strcmp(opt, "--") == 0) {
            ++i;
            break;
        }
        if (opt[2] != '\0' || i + 1 >= argc) {
            usage();
            return LLM_EXIT_USAGE;
        }
        const char* val = argv[i + 1];
        int ok = 1;
        switch (opt[1]) {
            case 'm':
                model = val;
                ok = llm_name_ok(val);
                break;
            case 'n':
                ok = parse_long(val, 1, (long)TTOS_AI_MAX_TOKENS_MAX, &max_tokens);
                break;
            case 't':
                ok = parse_real(val, 0.0, 2.0, &temperature);
                break;
            case 'p':
                ok = parse_real(val, 0.0, 1.0, &topp);
                break;
            case 's': {
                char* end = NULL;
                unsigned long long v = strtoull(val, &end, 10);
                ok = (end != val && *end == '\0');
                seed = (uint64_t)v;
                break;
            }
            default:
                ok = 0;
                break;
        }
        if (!ok) {
            usage();
            return LLM_EXIT_USAGE;
        }
        i += 2;
    }

    /* prompt = remaining arguments joined with blanks */
    size_t len = 0;
    for (int k = i; k < argc; ++k) {
        const size_t al = strlen(argv[k]);
        if (len + al + (len > 0 ? 1u : 0u) > CLI_PROMPT_MAX) {
            fprintf(stderr, "llm: Prompt zu lang (hoechstens %u Bytes)\n",
                    (unsigned)CLI_PROMPT_MAX);
            return LLM_EXIT_USAGE;
        }
        if (len > 0) {
            g_prompt[len++] = ' ';
        }
        memcpy(g_prompt + len, argv[k], al);
        len += al;
    }
    g_prompt[len] = '\0';
    if (len == 0) {
        usage();
        return LLM_EXIT_USAGE;
    }

    char name[LLM_MODEL_NAME_MAX];
    if (model != NULL) {
        memcpy(name, model, strlen(model) + 1);
    } else if (llm_default_model(name, sizeof(name)) != 0) {
        fprintf(stderr, "llm: kein Modell unter /models gefunden\n");
        return LLM_EXIT_LOAD;
    }
    char err[LLM_ERR_TEXT_MAX];
    if (llm_load(&g_model, name, err, sizeof(err)) != 0) {
        fprintf(stderr, "llm: %s (%s)\n", err, name);
        return LLM_EXIT_LOAD;
    }

    llm_gen_params_t gp;
    gp.max_tokens = (int)max_tokens;
    gp.temperature = (float)temperature;
    gp.topp = (float)topp;
    gp.seed = (seed != 0) ? seed : seed_from_clock();
    llm_gen_stats_t st;
    int64_t r = llm_generate(&g_model, g_prompt, &gp, cli_piece, NULL, &st);
    fputc('\n', stdout);
    fflush(stdout);
    llm_wipe(g_prompt, sizeof(g_prompt));
    if (r != 0) {
        fprintf(stderr, "llm: Generierung fehlgeschlagen (%s)\n", ttos_strerror(r));
        llm_unload(&g_model);
        return LLM_EXIT_FAIL;
    }
    unsigned whole = 0, tenth = 0;
    tok_s((uint64_t)st.tokens, st.ms, &whole, &tenth);
    fprintf(stderr, "llm: %s, %d Tokens, %u.%u tok/s\n", g_model.name, st.tokens, whole, tenth);
    llm_unload(&g_model);
    return LLM_EXIT_OK;
}

/* ---- --info (§7.18 no. 7) --------------------------------------------------------------- */

static void info_license(const char* name, char* out, size_t cap) {
    char path[TTOS_PATH_MAX];
    char buf[2048];
    snprintf(out, cap, "?");
    snprintf(path, sizeof(path), "/models/%s/info.txt", name);
    int64_t fd = ttos_open(path, TTOS_O_READ);
    if (fd < 0) {
        return;
    }
    int64_t n = ttos_read((int)fd, buf, sizeof(buf) - 1);
    ttos_close((int)fd);
    if (n <= 0) {
        return;
    }
    buf[n] = '\0';
    const char* line = buf;
    while (*line != '\0') {
        if (strncmp(line, "license=", 8) == 0) {
            const char* v = line + 8;
            size_t l = 0;
            while (v[l] != '\0' && v[l] != '\n' && v[l] != '\r' && l + 1 < cap) {
                ++l;
            }
            memcpy(out, v, l);
            out[l] = '\0';
            return;
        }
        const char* nl = strchr(line, '\n');
        if (nl == NULL) {
            break;
        }
        line = nl + 1;
    }
}

static int info_one(const char* name) {
    char path[TTOS_PATH_MAX];
    snprintf(path, sizeof(path), "/models/%s/model.bin", name);
    const void* data = NULL;
    uint64_t size = 0;
    int64_t r = llm_map(path, &data, &size);
    if (r != 0) {
        printf("%s: model.bin nicht lesbar (%s)\n", name, ttos_strerror(r));
        return 0;
    }
    llm_header_t h;
    if (llm_parse_header(data, size, &h) != 0) {
        printf("%s: Modelldatei ungueltig\n", name);
        return 0;
    }
    char license[48];
    info_license(name, license, sizeof(license));
    printf("%s: dim=%d hidden=%d layers=%d heads=%d kv_heads=%d vocab=%d seq=%d shared=%d "
           "bytes=%llu%s license=%s\n",
           name, h.dim, h.hidden_dim, h.n_layers, h.n_heads, h.n_kv_heads, h.vocab, h.seq_len,
           h.shared, (unsigned long long)size,
           (llm_expected_size(&h) == size) ? "" : " (Groesse ungueltig)", license);
    return 1;
}

static int run_info(void) {
    char def[LLM_MODEL_NAME_MAX];
    if (llm_default_model(def, sizeof(def)) == 0) {
        printf("Standardmodell: %s\n", def);
    }
    ttos_dirent_t ents[16];
    size_t start = 0;
    int models = 0;
    for (;;) {
        int64_t n = ttos_readdir("/models", ents, 16, start);
        if (n <= 0) {
            break;
        }
        for (int64_t k = 0; k < n; ++k) {
            if (ents[k].type != TTOS_FT_DIR || !llm_name_ok(ents[k].name)) {
                continue;
            }
            char path[TTOS_PATH_MAX];
            ttos_stat_t st;
            snprintf(path, sizeof(path), "/models/%s/model.bin", ents[k].name);
            if (ttos_stat(path, &st) != 0 || st.type != TTOS_FT_FILE) {
                continue;
            }
            models += info_one(ents[k].name);
        }
        if (n < 16) {
            break;
        }
        start += (size_t)n;
    }
    if (models == 0) {
        printf("Keine Modelle unter /models.\n");
    }
    printf("Engine: llama2.c 350e04fe35433e6d2941dce5a1f53308f87058eb (MIT)\n");
    fflush(stdout);
    return LLM_EXIT_OK;
}

/* ---- --selftest (§11.4 "llm --selftest") ------------------------------------------------- */

typedef struct {
    int    ids[REF_TOKENS + 4];
    int    count;
    char   text[2048];
    size_t len;
    int    overflow;
} selftest_ctx_t;

static int selftest_piece(void* ctx, int token, const char* piece, size_t len) {
    selftest_ctx_t* c = (selftest_ctx_t*)ctx;
    if (c->count < (int)(sizeof(c->ids) / sizeof(c->ids[0]))) {
        c->ids[c->count] = token;
    } else {
        c->overflow = 1;
    }
    c->count++;
    if (c->len + len < sizeof(c->text)) {
        memcpy(c->text + c->len, piece, len);
        c->len += len;
    } else {
        c->overflow = 1;
    }
    return 0;
}

static int selftest_fail(const char* step) {
    printf("[llm] selftest FAIL %s\n", step);
    fflush(stdout);
    return LLM_EXIT_FAIL;
}

static void print_escaped_text(const char* s, size_t n) {
    static const char hex[] = "0123456789abcdef";
    char line[2048 * 4 + 32];
    size_t o = 0;
    for (size_t i = 0; i < n && o + 5 < sizeof(line); ++i) {
        const unsigned char c = (unsigned char)s[i];
        if (c == '\\' || c == '"') {
            line[o++] = '\\';
            line[o++] = (char)c;
        } else if (c == '\n') {
            line[o++] = '\\';
            line[o++] = 'n';
        } else if (c < 0x20u || c >= 0x7Fu) {
            line[o++] = '\\';
            line[o++] = 'x';
            line[o++] = hex[c >> 4];
            line[o++] = hex[c & 0x0Fu];
        } else {
            line[o++] = (char)c;
        }
    }
    line[o] = '\0';
    printf("[llm] text=\"%s\"\n", line);
}

static int run_selftest(void) {
    /* 1. model and tokenizer via MAP_FILE */
    const void* mdata = NULL;
    uint64_t msize = 0;
    if (ttos_map_file(REF_MODEL_PATH, &mdata, &msize) != 0 || msize != REF_MODEL_SIZE) {
        return selftest_fail("map_model");
    }
    const uint8_t* mh = (const uint8_t*)mdata;
    for (int k = 0; k < 7; ++k) {
        int32_t v;
        memcpy(&v, mh + 4 * k, sizeof(v));
        if (v != REF_HEADER[k]) {
            return selftest_fail("header");
        }
    }
    const void* tdata = NULL;
    uint64_t tsize = 0;
    if (ttos_map_file(REF_TOKENIZER_PATH, &tdata, &tsize) != 0 || tsize != REF_TOKENIZER_SIZE) {
        return selftest_fail("map_tokenizer");
    }
    int32_t max_len;
    memcpy(&max_len, tdata, sizeof(max_len));
    if (max_len != REF_MAX_TOKEN_LEN) {
        return selftest_fail("tokenizer");
    }
    printf("[llm] model=%s dim=%d layers=%d heads=%d kv_heads=%d vocab=%d seq=%d\n", REF_MODEL,
           (int)REF_HEADER[0], (int)REF_HEADER[2], (int)REF_HEADER[3], (int)REF_HEADER[4],
           (int)REF_HEADER[5], (int)REF_HEADER[6]);
    fflush(stdout);

    /* 2. negative cases */
    const void* d = NULL;
    uint64_t s = 0;
    if (ttos_map_file("/models/stories260K", &d, &s) != TTOS_ERR_ISDIR) {
        return selftest_fail("neg_isdir");
    }
    if (ttos_map_file("/models/fehlt.bin", &d, &s) != TTOS_ERR_NOENT) {
        return selftest_fail("neg_noent");
    }
    if (ttos_map_file("/models/../system/sandbox.db", &d, &s) != TTOS_ERR_PERM) {
        return selftest_fail("neg_perm");
    }

    /* 3. encode */
    char err[LLM_ERR_TEXT_MAX];
    if (llm_load(&g_model, REF_MODEL, err, sizeof(err)) != 0) {
        printf("[llm] load: %s\n", err);
        return selftest_fail("load");
    }
    int ptoks[sizeof(REF_PROMPT) + 3];
    int64_t n = llm_encode(&g_model, REF_PROMPT, ptoks, sizeof(ptoks) / sizeof(ptoks[0]));
    if (n != 5) {
        return selftest_fail("encode");
    }
    for (int k = 0; k < 5; ++k) {
        if (ptoks[k] != REF_PROMPT_IDS[k]) {
            return selftest_fail("encode");
        }
    }

    /* 4. greedy generation, 60 tokens */
    static selftest_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    llm_gen_params_t gp;
    gp.max_tokens = REF_TOKENS;
    gp.temperature = 0.0f;
    gp.topp = 0.9f;
    gp.seed = 1u;
    llm_gen_stats_t st;
    if (llm_generate(&g_model, REF_PROMPT, &gp, selftest_piece, &ctx, &st) != 0 || ctx.overflow) {
        return selftest_fail("generate");
    }
    char ids[REF_TOKENS * 7 + 16];
    size_t o = 0;
    for (int k = 0; k < ctx.count && k < REF_TOKENS + 4; ++k) {
        o += (size_t)snprintf(ids + o, sizeof(ids) - o, k == 0 ? "%d" : ",%d", ctx.ids[k]);
        if (o >= sizeof(ids)) {
            o = sizeof(ids) - 1;
            break;
        }
    }
    ids[o] = '\0';
    printf("[llm] ids=%s\n", ids);
    print_escaped_text(ctx.text, ctx.len);
    unsigned whole = 0, tenth = 0;
    tok_s((uint64_t)ctx.count, st.ms, &whole, &tenth);
    printf("[llm] tokens=%d bytes=%u ms=%llu tok_s=%u.%u\n", ctx.count, (unsigned)ctx.len,
           (unsigned long long)st.ms, whole, tenth);
    fflush(stdout);

    /* 5. compare with spec rev 8 §11.8 */
    if (ctx.count != REF_TOKENS) {
        return selftest_fail("ids");
    }
    for (int k = 0; k < REF_TOKENS; ++k) {
        if (ctx.ids[k] != REF_IDS[k]) {
            return selftest_fail("ids");
        }
    }
    if (ctx.len != sizeof(REF_TEXT) - 1 || memcmp(ctx.text, REF_TEXT, ctx.len) != 0) {
        return selftest_fail("text");
    }
    llm_unload(&g_model);
    printf("[llm] selftest ok\n");
    fflush(stdout);
    return LLM_EXIT_OK;
}

/* ---- --serve (§7.18 no. 9) ------------------------------------------------------------------ */

typedef struct {
    int64_t id;
    int     stop;
} serve_ctx_t;

static int serve_piece(void* ctx, int token, const char* piece, size_t len) {
    serve_ctx_t* c = (serve_ctx_t*)ctx;
    (void)token;
    if (len == 0) {
        return 0;
    }
    int64_t r = ttos_ai_serve_emit(c->id, piece, len);
    if (r != 0) {
        c->stop = 1;   /* NOENT (cancelled) or TOOBIG (answer buffer full): stop */
        return 1;
    }
    return 0;
}

static void serve_params(const ttos_ai_params_t* p, llm_gen_params_t* gp) {
    uint32_t max_tokens = p->max_tokens;
    if (max_tokens == 0) {
        max_tokens = TTOS_AI_MAX_TOKENS_DEFAULT;
    }
    if (max_tokens > TTOS_AI_MAX_TOKENS_MAX) {
        max_tokens = TTOS_AI_MAX_TOKENS_MAX;
    }
    uint32_t temp = p->temperature_milli;
    if (temp == TTOS_AI_TEMP_DEFAULT) {
        temp = 800u;
    }
    if (temp > 2000u) {
        temp = 2000u;
    }
    uint32_t topp = p->top_p_milli;
    if (topp == 0) {
        topp = 900u;
    }
    if (topp > 1000u) {
        topp = 1000u;
    }
    gp->max_tokens = (int)max_tokens;
    gp->temperature = (float)temp / 1000.0f;
    gp->topp = (float)topp / 1000.0f;
    gp->seed = (p->seed != 0) ? p->seed : seed_from_clock();
}

static int run_serve(void) {
    char name[LLM_MODEL_NAME_MAX];
    char err[LLM_ERR_TEXT_MAX];
    if (llm_default_model(name, sizeof(name)) != 0) {
        printf("llm: kein Modell unter /models gefunden\n");
        fflush(stdout);
        return LLM_EXIT_LOAD;
    }
    if (llm_load(&g_model, name, err, sizeof(err)) != 0) {
        printf("llm: %s\n", err);
        fflush(stdout);
        return LLM_EXIT_LOAD;
    }
    int64_t r = ttos_ai_serve_ready(g_model.name);
    if (r == TTOS_ERR_PERM) {
        printf("llm: --serve nur fuer den Kernel-Dienst\n");
        fflush(stdout);
        llm_unload(&g_model);
        return LLM_EXIT_USAGE;
    }
    if (r != 0) {
        printf("llm: Dienst-Anmeldung fehlgeschlagen (%s)\n", ttos_strerror(r));
        fflush(stdout);
        llm_unload(&g_model);
        return LLM_EXIT_LOAD;
    }

    for (;;) {
        ttos_ai_job_t job;
        memset(&job, 0, sizeof(job));
        int64_t id = ttos_ai_serve_take(&job, g_prompt, sizeof(g_prompt), -1);
        if (id == TTOS_ERR_AGAIN || id == TTOS_ERR_TIMEOUT) {
            continue;
        }
        if (id == TTOS_ERR_TOOBIG) {
            /* cannot happen with a 4097-byte buffer; the job is taken anyway */
            llm_wipe(g_prompt, sizeof(g_prompt));
            ttos_ai_serve_done(job.id, "Prompt zu lang");
            llm_wipe(&job, sizeof(job));
            continue;
        }
        if (id < 0) {
            printf("llm: Dienst beendet (%s)\n", ttos_strerror(id));
            fflush(stdout);
            break;
        }

        /* model switch on request; on failure the loaded model stays */
        job.params.model[TTOS_AI_MODEL_NAME_MAX - 1] = '\0';
        if (job.params.model[0] != '\0' && strcmp(job.params.model, g_model.name) != 0) {
            if (llm_load(&g_next_model, job.params.model, err, sizeof(err)) != 0) {
                llm_wipe(g_prompt, sizeof(g_prompt));
                llm_wipe(&job, sizeof(job));
                ttos_ai_serve_done(id, "Modell nicht gefunden");
                continue;
            }
            llm_unload(&g_model);
            g_model = g_next_model;
            memset(&g_next_model, 0, sizeof(g_next_model));
        }

        llm_gen_params_t gp;
        serve_params(&job.params, &gp);
        serve_ctx_t ctx;
        ctx.id = id;
        ctx.stop = 0;
        llm_gen_stats_t st;
        r = llm_generate(&g_model, g_prompt, &gp, serve_piece, &ctx, &st);

        /* zero-fill prompt and job (token array and KV cache: llm_generate) */
        llm_wipe(g_prompt, sizeof(g_prompt));
        llm_wipe(&job, sizeof(job));
        llm_wipe(&gp, sizeof(gp));
        ttos_ai_serve_done(id, (r == 0) ? NULL : "Engine-Fehler");
    }
    llm_unload(&g_model);
    return LLM_EXIT_FAIL;
}

/* ---- entry ----------------------------------------------------------------------------------- */

int main(int argc, char** argv) {
    if (argc >= 2 && argv[1] != NULL) {
        if (strcmp(argv[1], "--selftest") == 0) {
            return run_selftest();
        }
        if (strcmp(argv[1], "--serve") == 0) {
            return run_serve();
        }
        if (strcmp(argv[1], "--info") == 0) {
            return run_info();
        }
        if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
            usage();
            return LLM_EXIT_USAGE;
        }
    }
    return run_cli(argc, argv);
}
