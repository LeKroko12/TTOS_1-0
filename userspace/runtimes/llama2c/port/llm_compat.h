/*
 * TTOS 1.0 - llama2.c port: forced include for upstream/run.c (spec rev 8 §7.18, §2.2)
 *
 * Compiled as `-include llm_compat.h` in front of the unmodified upstream/run.c.
 * libm of libttos has no float variants of exp/pow/cos/sin; they are mapped to
 * the double functions (deterministic, close to the double reference of
 * scripts/llm_ref.py). libttos has no sscanf; decode() only needs the format
 * "<0x%02hhX>", which llm_sscanf (compat.c) implements.
 */
#ifndef TTOS_LLM_COMPAT_H
#define TTOS_LLM_COMPAT_H

#include <math.h>

#define expf(x)    ((float)exp((double)(x)))
#define powf(x, y) ((float)pow((double)(x), (double)(y)))
#define cosf(x)    ((float)cos((double)(x)))
#define sinf(x)    ((float)sin((double)(x)))

int llm_sscanf(const char* s, const char* fmt, ...);
#define sscanf llm_sscanf

#endif /* TTOS_LLM_COMPAT_H */
