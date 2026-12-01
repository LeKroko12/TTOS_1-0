/*
 * TTOS 1.0 - llama2.c port: loader, generation and output filter (spec rev 8 §7.18)
 *
 * Weights and tokenizer are mapped with MAP_FILE (ttos_map_file, no copy);
 * the run state is malloc'ed by the upstream malloc_run_state. The upstream
 * loaders (read_checkpoint, build_tokenizer) are not used: they read through
 * fopen and fail at the 48 KiB file limit of OPEN/READ.
 *
 * Generation follows upstream generate() but only reports the answer:
 *   tokens = encode(prompt, bos 1, eos 0), truncated to BOS + the last
 *   seq_len/2 - 1 tokens; prompt tokens are forced, then sample();
 *   stop on token 1/2, after max_tokens or at pos == seq_len;
 *   piece = decode(prev, next); a piece of exactly one byte < 0x20 (except
 *   '\n', '\t') or 0x7F is dropped, bytes >= 0x80 stay (UTF-8).
 * After every request the token array and the KV cache are zero-filled.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "llm_engine.h"

#define LLM_MAP_CACHE_MAX   16          /* MAP_FILE limit per process (§4.8 no. 6) */
#define LLM_DIR_BATCH       16
#define LLM_RUNSTATE_MAX    (256ull * 1024ull * 1024ull)   /* run state budget, bytes */
#define LLM_TOKEN_LEN_MAX   256

/* ---- small helpers ---------------------------------------------------------------- */

void llm_wipe(void* p, size_t n) {
    volatile unsigned char* b = (volatile unsigned char*)p;
    while (n-- > 0) {
        *b++ = 0;
    }
}

static int32_t rd_i32(const uint8_t* p) {
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
                 ((uint32_t)p[3] << 24);
    int32_t out;
    memcpy(&out, &v, sizeof(out));
    return out;
}

static float rd_f32(const uint8_t* p) {
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
                 ((uint32_t)p[3] << 24);
    float out;
    memcpy(&out, &v, sizeof(out));
    return out;
}

static void set_err(char* err, size_t cap, const char* text) {
    if (err == NULL || cap == 0) {
        return;
    }
    size_t n = strlen(text);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(err, text, n);
    err[n] = '\0';
}

static int name_char_ok(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '.' || c == '_' || c == '-';
}

int llm_name_ok(const char* name) {
    if (name == NULL) {
        return 0;
    }
    size_t n = 0;
    while (name[n] != '\0') {
        if (n >= LLM_MODEL_NAME_MAX - 1 || !name_char_ok(name[n])) {
            return 0;
        }
        ++n;
    }
    /* "." and ".." are no directory names */
    if (n == 0 || (n == 1 && name[0] == '.') || (n == 2 && name[0] == '.' && name[1] == '.')) {
        return 0;
    }
    return 1;
}

static int lower(int c) {
    return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

/* Case-insensitive order, ties broken by byte order (deterministic). */
static int name_cmp(const char* a, const char* b) {
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        int d = lower((unsigned char)a[i]) - lower((unsigned char)b[i]);
        if (d != 0) {
            return d;
        }
        ++i;
    }
    if (a[i] != b[i]) {
        return (a[i] == '\0') ? -1 : 1;
    }
    return strcmp(a, b);
}

static int model_exists(const char* name) {
    char path[TTOS_PATH_MAX];
    ttos_stat_t st;
    snprintf(path, sizeof(path), "/models/%s/model.bin", name);
    return ttos_stat(path, &st) == 0 && st.type == TTOS_FT_FILE;
}

/* ---- default model (§7.18 no. 1) -------------------------------------------------- */

static int read_default_file(char* out, size_t cap) {
    char buf[64];
    int64_t fd = ttos_open("/models/default", TTOS_O_READ);
    if (fd < 0) {
        return 0;
    }
    int64_t n = ttos_read((int)fd, buf, sizeof(buf) - 1);
    ttos_close((int)fd);
    if (n <= 0) {
        return 0;
    }
    buf[n] = '\0';
    /* first line, without surrounding blanks */
    size_t start = 0;
    while (buf[start] == ' ' || buf[start] == '\t') {
        ++start;
    }
    size_t end = start;
    while (buf[end] != '\0' && buf[end] != '\n' && buf[end] != '\r') {
        ++end;
    }
    while (end > start && (buf[end - 1] == ' ' || buf[end - 1] == '\t')) {
        --end;
    }
    buf[end] = '\0';
    if (!llm_name_ok(buf + start) || end - start >= cap) {
        return 0;
    }
    memcpy(out, buf + start, end - start + 1);
    return 1;
}

int64_t llm_default_model(char* out, size_t cap) {
    if (out == NULL || cap < LLM_MODEL_NAME_MAX) {
        return TTOS_ERR_INVAL;
    }
    out[0] = '\0';
    if (read_default_file(out, cap) && model_exists(out)) {
        return 0;
    }
    out[0] = '\0';

    ttos_dirent_t ents[LLM_DIR_BATCH];
    char best[LLM_MODEL_NAME_MAX];
    best[0] = '\0';
    size_t start = 0;
    for (;;) {
        int64_t n = ttos_readdir("/models", ents, LLM_DIR_BATCH, start);
        if (n <= 0) {
            break;
        }
        for (int64_t i = 0; i < n; ++i) {
            const ttos_dirent_t* e = &ents[i];
            if (e->type != TTOS_FT_DIR || !llm_name_ok(e->name) || !model_exists(e->name)) {
                continue;
            }
            if (best[0] == '\0' || name_cmp(e->name, best) < 0) {
                memcpy(best, e->name, strlen(e->name) + 1);
            }
        }
        if (n < LLM_DIR_BATCH) {
            break;
        }
        start += (size_t)n;
    }
    if (best[0] == '\0') {
        return TTOS_ERR_NOENT;
    }
    memcpy(out, best, strlen(best) + 1);
    return 0;
}

/* ---- MAP_FILE cache ---------------------------------------------------------------- */

typedef struct {
    char        path[TTOS_PATH_MAX];
    const void* data;
    uint64_t    size;
} llm_mapping_t;

static llm_mapping_t g_maps[LLM_MAP_CACHE_MAX];
static size_t        g_map_count;

int64_t llm_map(const char* path, const void** data, uint64_t* size) {
    size_t len = strlen(path);
    if (len == 0 || len >= TTOS_PATH_MAX) {
        return TTOS_ERR_NAMETOOLONG;
    }
    for (size_t i = 0; i < g_map_count; ++i) {
        if (strcmp(g_maps[i].path, path) == 0) {
            *data = g_maps[i].data;
            *size = g_maps[i].size;
            return 0;
        }
    }
    const void* d = NULL;
    uint64_t s = 0;
    int64_t r = ttos_map_file(path, &d, &s);
    if (r != 0) {
        return r;
    }
    if (g_map_count < LLM_MAP_CACHE_MAX) {
        memcpy(g_maps[g_map_count].path, path, len + 1);
        g_maps[g_map_count].data = d;
        g_maps[g_map_count].size = s;
        ++g_map_count;
    }
    *data = d;
    *size = s;
    return 0;
}

/* ---- checkpoint header (§7.18 no. 2, 3) ------------------------------------------- */

int64_t llm_parse_header(const void* data, uint64_t size, llm_header_t* out) {
    if (data == NULL || size < LLM_HEADER_BYTES || out == NULL) {
        return TTOS_ERR_INVAL;
    }
    const uint8_t* p = (const uint8_t*)data;
    llm_header_t h;
    h.dim = rd_i32(p + 0);
    h.hidden_dim = rd_i32(p + 4);
    h.n_layers = rd_i32(p + 8);
    h.n_heads = rd_i32(p + 12);
    h.n_kv_heads = rd_i32(p + 16);
    const int32_t vocab_raw = rd_i32(p + 20);
    h.seq_len = rd_i32(p + 24);
    if (vocab_raw == INT32_MIN) {
        return TTOS_ERR_INVAL;
    }
    h.shared = vocab_raw > 0;
    h.vocab = (vocab_raw < 0) ? -vocab_raw : vocab_raw;

    if (h.dim < 1 || h.dim > 4096 || h.hidden_dim < 1 || h.hidden_dim > 16384 ||
        h.n_layers < 1 || h.n_layers > 64 || h.n_heads < 1 || h.n_heads > 64) {
        return TTOS_ERR_INVAL;
    }
    if (h.dim % h.n_heads != 0 || ((h.dim / h.n_heads) % 2) != 0) {
        return TTOS_ERR_INVAL;
    }
    if (h.n_kv_heads < 1 || h.n_kv_heads > h.n_heads || h.n_heads % h.n_kv_heads != 0) {
        return TTOS_ERR_INVAL;
    }
    if (h.vocab < 1 || h.vocab > 65536 || h.seq_len < 1 || h.seq_len > 4096) {
        return TTOS_ERR_INVAL;
    }
    *out = h;
    return 0;
}

uint64_t llm_expected_size(const llm_header_t* h) {
    const uint64_t dim = (uint64_t)h->dim;
    const uint64_t hidden = (uint64_t)h->hidden_dim;
    const uint64_t L = (uint64_t)h->n_layers;
    const uint64_t vocab = (uint64_t)h->vocab;
    const uint64_t seq = (uint64_t)h->seq_len;
    const uint64_t kv_dim = dim * (uint64_t)h->n_kv_heads / (uint64_t)h->n_heads;
    const uint64_t head_size = dim / (uint64_t)h->n_heads;
    const uint64_t floats = vocab * dim + 2u * L * dim + L * dim * dim + 2u * L * dim * kv_dim +
                            L * dim * dim + 3u * L * dim * hidden + dim + seq * head_size +
                            (h->shared ? 0u : vocab * dim);
    return LLM_HEADER_BYTES + 4u * floats;
}

/* Bytes malloc_run_state allocates; it computes the KV cache size in int. */
static int runstate_fits(const llm_header_t* h) {
    const uint64_t kv_dim = (uint64_t)h->dim * (uint64_t)h->n_kv_heads / (uint64_t)h->n_heads;
    const uint64_t kv = (uint64_t)h->n_layers * (uint64_t)h->seq_len * kv_dim;
    if (kv > (uint64_t)INT32_MAX) {
        return 0;
    }
    const uint64_t floats = 4u * (uint64_t)h->dim + 2u * (uint64_t)h->hidden_dim + 2u * kv +
                            (uint64_t)h->n_heads * (uint64_t)h->seq_len + (uint64_t)h->vocab;
    return floats * 4u <= LLM_RUNSTATE_MAX;
}

/* ---- tokenizer (§7.18 no. 4) -------------------------------------------------------- */

static void tokenizer_free(Tokenizer* t) {
    if (t->vocab != NULL) {
        for (int i = 0; i < t->vocab_size; ++i) {
            free(t->vocab[i]);
        }
        free(t->vocab);
    }
    free(t->vocab_scores);
    free(t->sorted_vocab);
    memset(t, 0, sizeof(*t));
}

static int tokenizer_load(Tokenizer* t, const uint8_t* data, uint64_t size, int vocab) {
    memset(t, 0, sizeof(*t));
    if (size < 4) {
        return 0;
    }
    const int32_t max_len = rd_i32(data);
    if (max_len < 1 || max_len > LLM_TOKEN_LEN_MAX) {
        return 0;
    }
    t->vocab_size = vocab;
    t->max_token_length = (unsigned int)max_len;
    t->sorted_vocab = NULL;
    t->vocab = (char**)calloc((size_t)vocab, sizeof(char*));
    t->vocab_scores = (float*)calloc((size_t)vocab, sizeof(float));
    if (t->vocab == NULL || t->vocab_scores == NULL) {
        tokenizer_free(t);
        return 0;
    }
    for (int i = 0; i < 256; ++i) {
        t->byte_pieces[i * 2] = (unsigned char)i;
        t->byte_pieces[i * 2 + 1] = '\0';
    }
    uint64_t off = 4;
    for (int i = 0; i < vocab; ++i) {
        if (size - off < 8) {
            tokenizer_free(t);
            return 0;
        }
        const float score = rd_f32(data + off);
        const int32_t len = rd_i32(data + off + 4);
        off += 8;
        if (len < 1 || len > max_len || (uint64_t)len > size - off) {
            tokenizer_free(t);
            return 0;
        }
        char* s = (char*)malloc((size_t)len + 1);
        if (s == NULL) {
            tokenizer_free(t);
            return 0;
        }
        memcpy(s, data + off, (size_t)len);
        s[len] = '\0';
        off += (uint64_t)len;
        t->vocab[i] = s;
        t->vocab_scores[i] = score;
    }
    return 1;
}

/* ---- load / unload ------------------------------------------------------------------ */

int64_t llm_load(llm_model_t* m, const char* name, char* err, size_t err_cap) {
    memset(m, 0, sizeof(*m));
    set_err(err, err_cap, "");
    if (!llm_name_ok(name)) {
        set_err(err, err_cap, "Modellname ungueltig");
        return TTOS_ERR_INVAL;
    }

    char path[TTOS_PATH_MAX];
    snprintf(path, sizeof(path), "/models/%s/model.bin", name);
    const void* mdata = NULL;
    uint64_t msize = 0;
    int64_t r = llm_map(path, &mdata, &msize);
    if (r != 0) {
        set_err(err, err_cap, (r == TTOS_ERR_NOENT) ? "Modell nicht gefunden"
                              : (r == TTOS_ERR_PERM) ? "Zugriff auf /models verweigert"
                                                     : "Modelldatei nicht lesbar");
        return r;
    }
    llm_header_t h;
    if (llm_parse_header(mdata, msize, &h) != 0 || llm_expected_size(&h) != msize) {
        set_err(err, err_cap, "Modelldatei ungueltig");
        return TTOS_ERR_INVAL;
    }
    if (!runstate_fits(&h)) {
        set_err(err, err_cap, "Modell zu gross");
        return TTOS_ERR_NOMEM;
    }

    snprintf(path, sizeof(path), "/models/%s/tokenizer.bin", name);
    const void* tdata = NULL;
    uint64_t tsize = 0;
    r = llm_map(path, &tdata, &tsize);
    if (r != 0) {
        set_err(err, err_cap, (r == TTOS_ERR_NOENT) ? "Tokenizer nicht gefunden"
                                                    : "Tokenizer ungueltig");
        return r;
    }
    if (!tokenizer_load(&m->tokenizer, (const uint8_t*)tdata, tsize, h.vocab)) {
        set_err(err, err_cap, "Tokenizer ungueltig");
        return TTOS_ERR_INVAL;
    }

    Transformer* t = &m->transformer;
    t->config.dim = h.dim;
    t->config.hidden_dim = h.hidden_dim;
    t->config.n_layers = h.n_layers;
    t->config.n_heads = h.n_heads;
    t->config.n_kv_heads = h.n_kv_heads;
    t->config.vocab_size = h.vocab;
    t->config.seq_len = h.seq_len;
    t->fd = -1;
    /* The weights stay in the read-only mapping; upstream never writes them. */
    t->data = (float*)(uintptr_t)mdata;
    t->file_size = (ssize_t)msize;
    memory_map_weights(&t->weights, &t->config,
                       (float*)(uintptr_t)((const uint8_t*)mdata + LLM_HEADER_BYTES), h.shared);
    malloc_run_state(&t->state, &t->config);

    memcpy(m->name, name, strlen(name) + 1);
    m->header = h;
    m->model_size = msize;
    m->tokenizer_size = tsize;
    m->loaded = 1;
    return 0;
}

void llm_wipe_state(llm_model_t* m) {
    if (m == NULL || !m->loaded) {
        return;
    }
    const Config* p = &m->transformer.config;
    RunState* s = &m->transformer.state;
    const size_t kv_dim = (size_t)p->dim * (size_t)p->n_kv_heads / (size_t)p->n_heads;
    const size_t kv = (size_t)p->n_layers * (size_t)p->seq_len * kv_dim * sizeof(float);
    llm_wipe(s->key_cache, kv);
    llm_wipe(s->value_cache, kv);
    llm_wipe(s->x, (size_t)p->dim * sizeof(float));
    llm_wipe(s->xb, (size_t)p->dim * sizeof(float));
    llm_wipe(s->xb2, (size_t)p->dim * sizeof(float));
    llm_wipe(s->q, (size_t)p->dim * sizeof(float));
    llm_wipe(s->hb, (size_t)p->hidden_dim * sizeof(float));
    llm_wipe(s->hb2, (size_t)p->hidden_dim * sizeof(float));
    llm_wipe(s->att, (size_t)p->n_heads * (size_t)p->seq_len * sizeof(float));
    llm_wipe(s->logits, (size_t)p->vocab_size * sizeof(float));
}

void llm_unload(llm_model_t* m) {
    if (m == NULL || !m->loaded) {
        return;
    }
    llm_wipe_state(m);
    free_run_state(&m->transformer.state);
    tokenizer_free(&m->tokenizer);
    memset(m, 0, sizeof(*m));
}

/* ---- encode / generate --------------------------------------------------------------- */

int64_t llm_encode(llm_model_t* m, const char* text, int* out, size_t cap) {
    if (m == NULL || !m->loaded || text == NULL || out == NULL) {
        return TTOS_ERR_INVAL;
    }
    const size_t len = strlen(text);
    if (cap < len + 3) {
        return TTOS_ERR_TOOBIG;
    }
    int n = 0;
    encode(&m->tokenizer, (char*)(uintptr_t)text, 1, 0, out, &n);
    if (n < 1) {
        return TTOS_ERR_IO;
    }
    for (int i = 0; i < n; ++i) {
        if (out[i] < 0 || out[i] >= m->header.vocab) {
            return TTOS_ERR_IO;   /* e.g. no " " token for the dummy prefix */
        }
    }
    return n;
}

/* §7.18 no. 5 filter: a single byte < 0x20 (except '\n', '\t') or 0x7F is dropped. */
static size_t filtered_len(const char* piece) {
    const size_t n = strlen(piece);
    if (n == 1) {
        const unsigned char c = (unsigned char)piece[0];
        if ((c < 0x20u && c != '\n' && c != '\t') || c == 0x7Fu) {
            return 0;
        }
    }
    return n;
}

int64_t llm_generate(llm_model_t* m, const char* prompt, const llm_gen_params_t* gp,
                     llm_piece_fn cb, void* ctx, llm_gen_stats_t* stats) {
    llm_gen_stats_t st;
    memset(&st, 0, sizeof(st));
    if (stats != NULL) {
        *stats = st;
    }
    if (m == NULL || !m->loaded || prompt == NULL || gp == NULL || gp->max_tokens < 1) {
        return TTOS_ERR_INVAL;
    }

    const size_t cap = strlen(prompt) + 3;
    int* tokens = (int*)malloc(cap * sizeof(int));
    if (tokens == NULL) {
        return TTOS_ERR_NOMEM;
    }
    int64_t r = llm_encode(m, prompt, tokens, cap);
    if (r < 0) {
        llm_wipe(tokens, cap * sizeof(int));
        free(tokens);
        return r;
    }
    int n = (int)r;

    /* Keep BOS and the last seq_len/2 - 1 tokens of a long prompt. */
    const int seq_len = m->transformer.config.seq_len;
    if (n > seq_len / 2) {
        int keep = seq_len / 2 - 1;
        if (keep < 0) {
            keep = 0;
        }
        memmove(tokens + 1, tokens + (n - keep), (size_t)keep * sizeof(int));
        n = keep + 1;
    }
    st.prompt_tokens = n;

    Sampler sampler;
    const int vocab = m->header.vocab;
    build_sampler(&sampler, vocab, gp->temperature, gp->topp, gp->seed != 0 ? gp->seed : 1ull);
    if (sampler.probindex == NULL) {
        llm_wipe(tokens, cap * sizeof(int));
        free(tokens);
        return TTOS_ERR_NOMEM;
    }

    const uint64_t t0 = ttos_uptime_ms();
    int token = tokens[0];
    int pos = 0;
    r = 0;
    while (pos < seq_len) {
        float* logits = forward(&m->transformer, token, pos);
        int next;
        if (pos < n - 1) {
            next = tokens[pos + 1];   /* forced prompt token, no output */
        } else {
            next = sample(&sampler, logits);
            if (next == 1 || next == 2) {
                break;
            }
            if (next < 0 || next >= vocab) {
                r = TTOS_ERR_IO;
                break;
            }
            const char* piece = decode(&m->tokenizer, token, next);
            const size_t plen = filtered_len(piece);
            st.tokens++;
            st.bytes += plen;
            if (cb != NULL && cb(ctx, next, piece, plen) != 0) {
                st.stopped = 1;
                break;
            }
            if (st.tokens >= gp->max_tokens) {
                break;
            }
        }
        token = next;
        pos++;
    }
    st.ms = ttos_uptime_ms() - t0;

    llm_wipe(sampler.probindex, (size_t)vocab * sizeof(ProbIndex));
    free_sampler(&sampler);
    llm_wipe(&sampler, sizeof(sampler));
    llm_wipe(tokens, cap * sizeof(int));
    free(tokens);
    llm_wipe_state(m);
    token = 0;
    if (stats != NULL) {
        *stats = st;
    }
    return r;
}
