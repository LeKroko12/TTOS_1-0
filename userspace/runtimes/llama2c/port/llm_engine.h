/*
 * TTOS 1.0 - llama2.c port: engine interface (spec rev 8 §7.18)
 *
 * The upstream types below mirror upstream/run.c (commit 350e04fe35433e6d2941dce5a1f53308f87058eb)
 * member for member; run.c is compiled unchanged as its own translation unit
 * and only the functions declared in "upstream functions" are used.
 */
#ifndef TTOS_LLM_ENGINE_H
#define TTOS_LLM_ENGINE_H

#include <stddef.h>
#include <stdint.h>

#include "compat/unistd.h"   /* ssize_t */
#include "ttos.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- upstream types (identical layout to upstream/run.c) ----------------------- */

typedef struct {
    int dim;
    int hidden_dim;
    int n_layers;
    int n_heads;
    int n_kv_heads;
    int vocab_size;
    int seq_len;
} Config;

typedef struct {
    float* token_embedding_table;
    float* rms_att_weight;
    float* rms_ffn_weight;
    float* wq;
    float* wk;
    float* wv;
    float* wo;
    float* w1;
    float* w2;
    float* w3;
    float* rms_final_weight;
    float* wcls;
} TransformerWeights;

typedef struct {
    float* x;
    float* xb;
    float* xb2;
    float* hb;
    float* hb2;
    float* q;
    float* k;
    float* v;
    float* att;
    float* logits;
    float* key_cache;
    float* value_cache;
} RunState;

typedef struct {
    Config             config;
    TransformerWeights weights;
    RunState           state;
    int                fd;
    float*             data;
    ssize_t            file_size;
} Transformer;

typedef struct {
    char* str;
    int   id;
} TokenIndex;

typedef struct {
    char**        vocab;
    float*        vocab_scores;
    TokenIndex*   sorted_vocab;
    int           vocab_size;
    unsigned int  max_token_length;
    unsigned char byte_pieces[512];
} Tokenizer;

typedef struct {
    float prob;
    int   index;
} ProbIndex;

typedef struct {
    int                vocab_size;
    ProbIndex*         probindex;
    float              temperature;
    float              topp;
    unsigned long long rng_state;
} Sampler;

/* ---- upstream functions (defined in upstream/run.c) ----------------------------- */

void   malloc_run_state(RunState* s, Config* p);
void   free_run_state(RunState* s);
void   memory_map_weights(TransformerWeights* w, Config* p, float* ptr, int shared_weights);
float* forward(Transformer* transformer, int token, int pos);
void   encode(Tokenizer* t, char* text, int8_t bos, int8_t eos, int* tokens, int* n_tokens);
char*  decode(Tokenizer* t, int prev_token, int token);
void   build_sampler(Sampler* sampler, int vocab_size, float temperature, float topp,
                     unsigned long long rng_seed);
void   free_sampler(Sampler* sampler);
int    sample(Sampler* sampler, float* logits);

/* ---- TTOS engine ------------------------------------------------------------------ */

#define LLM_MODEL_NAME_MAX   TTOS_AI_MODEL_NAME_MAX   /* incl. NUL */
#define LLM_HEADER_BYTES     28u                      /* 7 x int32 LE */
#define LLM_ERR_TEXT_MAX     64u

/* Header values of a checkpoint (spec rev 8 §7.18 no. 2). */
typedef struct {
    int32_t dim;
    int32_t hidden_dim;
    int32_t n_layers;
    int32_t n_heads;
    int32_t n_kv_heads;
    int32_t vocab;        /* |vocab_size| */
    int32_t seq_len;
    int32_t shared;       /* vocab_size > 0 */
} llm_header_t;

/* A loaded model: weights mapped (MAP_FILE, no copy), run state malloc'ed. */
typedef struct {
    int         loaded;
    char        name[LLM_MODEL_NAME_MAX];
    Transformer transformer;
    Tokenizer   tokenizer;
    llm_header_t header;
    uint64_t    model_size;
    uint64_t    tokenizer_size;
} llm_model_t;

/* Generation parameters (already resolved, spec rev 8 §7.18 no. 5, §7.20). */
typedef struct {
    int                max_tokens;   /* >= 1 */
    float              temperature;  /* 0 = greedy (argmax) */
    float              topp;         /* >= 1 or <= 0: plain sampling */
    unsigned long long seed;         /* != 0 */
} llm_gen_params_t;

/* Called for every generated token. `piece` is the decoded, filtered piece
 * (len 0 if the filter dropped it). Return non-zero to stop generating. */
typedef int (*llm_piece_fn)(void* ctx, int token, const char* piece, size_t len);

typedef struct {
    int      prompt_tokens;   /* after the seq_len/2 truncation */
    int      tokens;          /* generated tokens (incl. filtered pieces) */
    uint64_t bytes;           /* answer bytes */
    uint64_t ms;              /* generation time */
    int      stopped;         /* callback asked to stop */
} llm_gen_stats_t;

/* True for a model name of 1..23 characters [A-Za-z0-9._-]. */
int llm_name_ok(const char* name);

/* Default model: first line of /models/default (trimmed), else the first
 * directory (alphabetical) below /models that contains model.bin.
 * Returns 0 or a TTOS_ERR_* (NOENT if there is no model). */
int64_t llm_default_model(char* out, size_t cap);

/* Maps a boot-module file once per process and caches the mapping (MAP_FILE
 * mappings are limited to 16 per process and are never unmapped). */
int64_t llm_map(const char* path, const void** data, uint64_t* size);

/* Parses and checks a 28-byte checkpoint header (§7.18 no. 3 limits).
 * Returns 0 or TTOS_ERR_INVAL. */
int64_t llm_parse_header(const void* data, uint64_t size, llm_header_t* out);

/* Expected checkpoint size for `h` (§7.18 no. 3). */
uint64_t llm_expected_size(const llm_header_t* h);

/* Loads /models/<name>/{model.bin,tokenizer.bin}. On failure `m` stays
 * unloaded and `err` holds an ASCII reason (e.g. "Modelldatei ungueltig").
 * Returns 0 or a TTOS_ERR_*. */
int64_t llm_load(llm_model_t* m, const char* name, char* err, size_t err_cap);

/* Frees the run state and tokenizer strings (mappings stay cached). */
void llm_unload(llm_model_t* m);

/* Encodes `text` with BOS (no EOS) into `out` (capacity strlen(text)+3).
 * Returns the token count or a TTOS_ERR_*. */
int64_t llm_encode(llm_model_t* m, const char* text, int* out, size_t cap);

/* Generates an answer for `prompt` (NUL-terminated) with the semantics of
 * spec rev 8 §7.18 no. 5. Afterwards the prompt token array and the KV cache
 * are zero-filled. Returns 0 or a TTOS_ERR_*. */
int64_t llm_generate(llm_model_t* m, const char* prompt, const llm_gen_params_t* gp,
                     llm_piece_fn cb, void* ctx, llm_gen_stats_t* stats);

/* Zero-fills the KV cache and the activation buffers of a loaded model. */
void llm_wipe_state(llm_model_t* m);

/* Zeroing the compiler may not drop. */
void llm_wipe(void* p, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LLM_ENGINE_H */
