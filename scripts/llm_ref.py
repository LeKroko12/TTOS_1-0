#!/usr/bin/env python3
"""
TTOS 1.0 - Host reference for the local LLM engine (spec rev 8 §11.2, §11.8).

Pure Python (standard library only), computes in double precision. Mirrors the
generation of /bin/llm.elf (llama2.c port, spec rev 8 §7.18 no. 5):

  * encode exactly like llama2.c run.c: BOS, dummy prefix " " for non-empty
    text, UTF-8 code points with byte fallback (+3), pair merges by best score
  * forward: RMSNorm (eps 1e-5), RoPE 1/10000^(head_dim/head_size) on q and,
    for i < kv_dim, on k, grouped-query attention, SwiGLU, shared or separate
    classifier
  * greedy sampling (argmax, first maximum), stop on token 1/2, max_tokens or
    seq_len
  * decode: leading space stripped after BOS, "<0xXX>" byte tokens, output
    filter (single byte < 0x20 except \\n and \\t, or 0x7F, is dropped)

  python scripts/llm_ref.py --check
      checks the pinned values of spec rev 8 §11.8 with userspace/models/stories260K/
  python scripts/llm_ref.py --model M --tokenizer T --prompt P [-n N]
      prints prompt ids, answer ids, the answer text and the smallest logit margin
"""

from __future__ import annotations

import argparse
import array
import hashlib
import math
import struct
import sys
from dataclasses import dataclass, field
from operator import mul
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
DEFAULT_MODEL_DIR = ROOT_DIR / "userspace" / "models" / "stories260K"
DEFAULT_MODEL = DEFAULT_MODEL_DIR / "stories260K.bin"
DEFAULT_TOKENIZER = DEFAULT_MODEL_DIR / "tok512.bin"

# ---- pinned reference values (spec rev 8 §11.8) ---------------------------------
REF_MODEL_SIZE = 1056540
REF_TOKENIZER_SIZE = 6227
REF_HEADER = (64, 172, 5, 8, 4, 512, 512)
REF_MAX_TOKEN_LENGTH = 7
REF_PROMPT = "Once upon a time"
REF_MAX_TOKENS = 60
REF_PROMPT_IDS = [1, 403, 407, 261, 378]
REF_IDS = [
    432, 383, 286, 261, 376, 298, 315, 421, 395, 317, 426, 338, 401, 396, 267, 337, 410, 408,
    419, 292, 411, 322, 265, 282, 295, 433, 426, 385, 328, 432, 358, 394, 261, 370, 432, 352,
    266, 268, 388, 426, 338, 391, 266, 267, 337, 335, 312, 432, 398, 312, 286, 267, 414, 270,
    333, 415, 426, 13, 438, 310,
]
REF_TEXT = (b", there was a little girl named Lily. She loved to play outside in the park. "
            b"One day, she saw a big, red ball. She wanted to play with it, but it was too high.\nLily")
REF_TEXT_SHA256 = "e4e11d5cec0882af04efd561c5e2dd575cf78d012b50c65d59a038376f954832"
REF_MIN_MARGIN = 0.0711
REF_MIN_MARGIN_TOL = 0.0005
MARGIN_SAFE = 1e-3          # steps with a smaller margin are not compared (§11.2)
REF_PLAUSIBLE_TOKENS = 40
REF_PLAUSIBLE_TEXT = (b"Once upon a time, there was a little girl named Lily. She loved to play outside "
                      b"in the park. One day, she saw a big, r")

HEADER_FIELDS = ("dim", "hidden_dim", "n_layers", "n_heads", "n_kv_heads", "vocab_size", "seq_len")


# ---- checkpoint header (spec rev 8 §7.18 no. 2, 3; also used by build_iso.py) ----------

def parse_header(data: bytes) -> dict:
    """Validate the 28-byte llama2.c v0 header against the limits of spec rev 8
    §7.18 no. 3 and the expected file size. Returns the header values plus
    'shared', 'vocab', 'kv_dim', 'head_size', 'expected_size', 'params'.
    Raises ValueError on any violation."""
    if len(data) < 28:
        raise ValueError(f"model file too small for the header ({len(data)} bytes)")
    vals = struct.unpack_from("<7i", data, 0)
    h = dict(zip(HEADER_FIELDS, vals))
    dim, hidden, n_layers = h["dim"], h["hidden_dim"], h["n_layers"]
    n_heads, n_kv, seq_len = h["n_heads"], h["n_kv_heads"], h["seq_len"]
    shared = h["vocab_size"] > 0
    vocab = abs(h["vocab_size"])
    if not 1 <= dim <= 4096:
        raise ValueError(f"dim {dim} out of range 1..4096")
    if not 1 <= hidden <= 16384:
        raise ValueError(f"hidden_dim {hidden} out of range 1..16384")
    if not 1 <= n_layers <= 64:
        raise ValueError(f"n_layers {n_layers} out of range 1..64")
    if not 1 <= n_heads <= 64:
        raise ValueError(f"n_heads {n_heads} out of range 1..64")
    if dim % n_heads != 0:
        raise ValueError(f"dim {dim} not divisible by n_heads {n_heads}")
    if (dim // n_heads) % 2 != 0:
        raise ValueError(f"head size {dim // n_heads} is odd")
    if not 1 <= n_kv <= n_heads or n_heads % n_kv != 0:
        raise ValueError(f"n_kv_heads {n_kv} invalid for n_heads {n_heads}")
    if not 1 <= vocab <= 65536:
        raise ValueError(f"vocab {vocab} out of range 1..65536")
    if not 1 <= seq_len <= 4096:
        raise ValueError(f"seq_len {seq_len} out of range 1..4096")
    head_size = dim // n_heads
    kv_dim = dim * n_kv // n_heads
    L = n_layers
    n_floats = (vocab * dim + 2 * L * dim + L * dim * dim + 2 * L * dim * kv_dim + L * dim * dim
                + 3 * L * dim * hidden + dim + seq_len * head_size + (0 if shared else vocab * dim))
    expected = 28 + 4 * n_floats
    if len(data) != expected:
        raise ValueError(f"model file size {len(data)} != expected {expected}")
    params = (vocab * dim + 2 * L * dim + 2 * L * dim * dim + 2 * L * dim * kv_dim
              + 3 * L * dim * hidden + dim + (0 if shared else vocab * dim))
    h.update(shared=shared, vocab=vocab, kv_dim=kv_dim, head_size=head_size,
             expected_size=expected, params=params)
    return h


# ---- tokenizer -------------------------------------------------------------------

class Tokenizer:
    def __init__(self, data: bytes, vocab_size: int) -> None:
        if len(data) < 4:
            raise ValueError("tokenizer too small")
        (self.max_token_length,) = struct.unpack_from("<i", data, 0)
        if not 1 <= self.max_token_length <= 256:
            raise ValueError(f"max_token_length {self.max_token_length} out of range 1..256")
        off = 4
        self.vocab: list[bytes] = []
        self.scores: list[float] = []
        for i in range(vocab_size):
            if off + 8 > len(data):
                raise ValueError(f"tokenizer truncated at entry {i}")
            score, length = struct.unpack_from("<fi", data, off)
            off += 8
            if not 1 <= length <= self.max_token_length or off + length > len(data):
                raise ValueError(f"tokenizer entry {i} has invalid length {length}")
            self.vocab.append(bytes(data[off:off + length]))
            self.scores.append(score)
            off += length
        # str_lookup: strings compared as C strings (up to the first NUL)
        self.lookup: dict[bytes, int] = {}
        for i, piece in enumerate(self.vocab):
            self.lookup.setdefault(self._cstr(piece), i)

    @staticmethod
    def _cstr(b: bytes) -> bytes:
        nul = b.find(b"\x00")
        return b if nul < 0 else b[:nul]

    def encode(self, text: bytes, bos: bool = True, eos: bool = False) -> list[int]:
        tokens: list[int] = []
        if bos:
            tokens.append(1)
        if len(text) > 0:
            tokens.append(self.lookup.get(b" ", -1))
        buf = bytearray()
        n = len(text)
        for idx in range(n):
            c = text[idx]
            if (c & 0xC0) != 0x80:
                buf = bytearray()
            buf.append(c)
            nxt = text[idx + 1] if idx + 1 < n else 0
            if (nxt & 0xC0) == 0x80 and len(buf) < 4:
                continue
            tid = self.lookup.get(bytes(buf), -1)
            if tid != -1:
                tokens.append(tid)
            else:
                tokens.extend(b + 3 for b in buf)
            buf = bytearray()
        while True:
            best_score = -1e10
            best_id = -1
            best_idx = -1
            for i in range(len(tokens) - 1):
                merged = self._cstr(self.vocab[tokens[i]]) + self._cstr(self.vocab[tokens[i + 1]])
                tid = self.lookup.get(merged, -1)
                if tid != -1 and self.scores[tid] > best_score:
                    best_score = self.scores[tid]
                    best_id = tid
                    best_idx = i
            if best_idx == -1:
                break
            tokens[best_idx] = best_id
            del tokens[best_idx + 1]
        if eos:
            tokens.append(2)
        return tokens

    def decode(self, prev: int, token: int) -> bytes:
        piece = self._cstr(self.vocab[token])
        if prev == 1 and piece[:1] == b" ":
            piece = piece[1:]
        if (len(piece) >= 6 and piece[:3] == b"<0x" and piece[5:6] == b">"
                and all(ch in b"0123456789abcdefABCDEF" for ch in piece[3:5])):
            piece = self._cstr(bytes([int(piece[3:5], 16)]))
        return piece


def filter_piece(piece: bytes) -> bytes:
    """Output filter of spec rev 8 §7.18 no. 5."""
    if len(piece) == 1:
        b = piece[0]
        if (b < 0x20 and b not in (0x0A, 0x09)) or b == 0x7F:
            return b""
    return piece


# ---- transformer -----------------------------------------------------------------

class Transformer:
    def __init__(self, data: bytes) -> None:
        self.h = parse_header(data)
        h = self.h
        floats = array.array("f")
        floats.frombytes(bytes(data[28:]))
        if sys.byteorder != "little":
            floats.byteswap()
        w = floats.tolist()
        dim, hidden, L = h["dim"], h["hidden_dim"], h["n_layers"]
        kv_dim, vocab, seq_len, hs = h["kv_dim"], h["vocab"], h["seq_len"], h["head_size"]
        self.dim, self.hidden, self.L, self.kv_dim = dim, hidden, L, kv_dim
        self.vocab, self.seq_len, self.head_size = vocab, seq_len, hs
        self.n_heads, self.n_kv_heads = h["n_heads"], h["n_kv_heads"]
        pos = 0

        def take(n: int) -> list[float]:
            nonlocal pos
            out = w[pos:pos + n]
            pos += n
            return out

        def rows(flat: list[float], d: int, n: int) -> list[list[float]]:
            return [flat[i * n:(i + 1) * n] for i in range(d)]

        emb = take(vocab * dim)
        self.tok_emb = rows(emb, vocab, dim)
        rms_att = take(L * dim)
        wq = take(L * dim * dim)
        wk = take(L * dim * kv_dim)
        wv = take(L * dim * kv_dim)
        wo = take(L * dim * dim)
        rms_ffn = take(L * dim)
        w1 = take(L * dim * hidden)
        w2 = take(L * hidden * dim)
        w3 = take(L * dim * hidden)
        self.rms_final = take(dim)
        take(seq_len * hs // 2)       # freq_cis_real (unused)
        take(seq_len * hs // 2)       # freq_cis_imag (unused)
        self.wcls = self.tok_emb if h["shared"] else rows(take(vocab * dim), vocab, dim)
        self.layers = []
        for l in range(L):
            self.layers.append({
                "rms_att": rms_att[l * dim:(l + 1) * dim],
                "wq": rows(wq[l * dim * dim:(l + 1) * dim * dim], dim, dim),
                "wk": rows(wk[l * dim * kv_dim:(l + 1) * dim * kv_dim], kv_dim, dim),
                "wv": rows(wv[l * dim * kv_dim:(l + 1) * dim * kv_dim], kv_dim, dim),
                "wo": rows(wo[l * dim * dim:(l + 1) * dim * dim], dim, dim),
                "rms_ffn": rms_ffn[l * dim:(l + 1) * dim],
                "w1": rows(w1[l * dim * hidden:(l + 1) * dim * hidden], hidden, dim),
                "w2": rows(w2[l * hidden * dim:(l + 1) * hidden * dim], dim, hidden),
                "w3": rows(w3[l * dim * hidden:(l + 1) * dim * hidden], hidden, dim),
            })
        self.reset()

    def reset(self) -> None:
        self.key_cache = [[] for _ in range(self.L)]
        self.value_cache = [[] for _ in range(self.L)]

    @staticmethod
    def _matmul(rows: list[list[float]], x: list[float]) -> list[float]:
        return [sum(map(mul, r, x)) for r in rows]

    @staticmethod
    def _rmsnorm(x: list[float], weight: list[float]) -> list[float]:
        ss = sum(v * v for v in x) / len(x) + 1e-5
        ss = 1.0 / math.sqrt(ss)
        return [wj * (ss * xj) for wj, xj in zip(weight, x)]

    def forward(self, token: int, pos: int) -> list[float]:
        dim, kv_dim, hs = self.dim, self.kv_dim, self.head_size
        kv_mul = self.n_heads // self.n_kv_heads
        x = list(self.tok_emb[token])
        rope = []
        for i in range(0, dim, 2):
            head_dim = i % hs
            freq = 1.0 / (10000.0 ** (head_dim / hs))
            val = pos * freq
            rope.append((math.cos(val), math.sin(val)))
        inv_sqrt = 1.0 / math.sqrt(hs)
        for l, lw in enumerate(self.layers):
            xb = self._rmsnorm(x, lw["rms_att"])
            q = self._matmul(lw["wq"], xb)
            k = self._matmul(lw["wk"], xb)
            v = self._matmul(lw["wv"], xb)
            for i in range(0, dim, 2):
                fcr, fci = rope[i // 2]
                v0, v1 = q[i], q[i + 1]
                q[i], q[i + 1] = v0 * fcr - v1 * fci, v0 * fci + v1 * fcr
                if i < kv_dim:
                    v0, v1 = k[i], k[i + 1]
                    k[i], k[i + 1] = v0 * fcr - v1 * fci, v0 * fci + v1 * fcr
            kc = self.key_cache[l]
            vc = self.value_cache[l]
            del kc[pos:]
            del vc[pos:]
            kc.append(k)
            vc.append(v)
            out = [0.0] * dim
            for hd in range(self.n_heads):
                qh = q[hd * hs:(hd + 1) * hs]
                ko = (hd // kv_mul) * hs
                att = [sum(map(mul, qh, kc[t][ko:ko + hs])) * inv_sqrt for t in range(pos + 1)]
                m = max(att)
                att = [math.exp(a - m) for a in att]
                s = sum(att)
                att = [a / s for a in att]
                for i in range(hs):
                    acc = 0.0
                    for t in range(pos + 1):
                        acc += att[t] * vc[t][ko + i]
                    out[hd * hs + i] = acc
            xb2 = self._matmul(lw["wo"], out)
            x = [a + b for a, b in zip(x, xb2)]
            xb = self._rmsnorm(x, lw["rms_ffn"])
            hb = self._matmul(lw["w1"], xb)
            hb2 = self._matmul(lw["w3"], xb)
            hb = [(a * (1.0 / (1.0 + math.exp(-a)))) * b for a, b in zip(hb, hb2)]
            xb = self._matmul(lw["w2"], hb)
            x = [a + b for a, b in zip(x, xb)]
        x = self._rmsnorm(x, self.rms_final)
        return self._matmul(self.wcls, x)


# ---- generation ------------------------------------------------------------------

@dataclass
class RefResult:
    prompt_ids: list[int]
    ids: list[int]
    text: bytes
    min_margin: float
    margins: list[float] = field(default_factory=list)   # per generated step


def _argmax_margin(logits: list[float]) -> tuple[int, float]:
    best = 0
    best_v = logits[0]
    for i in range(1, len(logits)):
        if logits[i] > best_v:
            best_v = logits[i]
            best = i
    second = max((v for i, v in enumerate(logits) if i != best), default=best_v)
    return best, best_v - second


def generate_from_bytes(model: bytes, tokenizer: bytes, prompt: str | bytes,
                        max_tokens: int) -> RefResult:
    tr = Transformer(model)
    tok = Tokenizer(tokenizer, tr.vocab)
    text = prompt.encode("utf-8") if isinstance(prompt, str) else bytes(prompt)
    tokens = tok.encode(text, bos=True, eos=False)
    prompt_ids = list(tokens)
    half = tr.seq_len // 2
    if len(tokens) > half:
        tokens = [tokens[0], *tokens[len(tokens) - (half - 1):]] if half > 1 else [tokens[0]]
    n = len(tokens)
    ids: list[int] = []
    margins: list[float] = []
    out = bytearray()
    token = tokens[0]
    pos = 0
    while pos < tr.seq_len and len(ids) < max_tokens:
        logits = tr.forward(token, pos)
        if pos < n - 1:
            nxt = tokens[pos + 1]
        else:
            nxt, margin = _argmax_margin(logits)
            if nxt in (1, 2):
                break
            ids.append(nxt)
            margins.append(margin)
            out += filter_piece(tok.decode(token, nxt))
        token = nxt
        pos += 1
    return RefResult(prompt_ids, ids, bytes(out), min(margins) if margins else float("inf"), margins)


def generate(model_path, tokenizer_path, prompt: str, max_tokens: int) -> RefResult:
    """Greedy reference generation (temperature 0) in double precision."""
    return generate_from_bytes(Path(model_path).read_bytes(), Path(tokenizer_path).read_bytes(),
                               prompt, max_tokens)


def compare_with_reference(res: RefResult) -> str | None:
    """None if `res` (prompt REF_PROMPT, REF_MAX_TOKENS tokens) matches §11.8, else the reason."""
    if res.prompt_ids != REF_PROMPT_IDS:
        return f"prompt ids {res.prompt_ids} != {REF_PROMPT_IDS}"
    if res.ids != REF_IDS:
        first = next((i for i, (a, b) in enumerate(zip(res.ids, REF_IDS)) if a != b),
                     min(len(res.ids), len(REF_IDS)))
        return f"answer ids differ at step {first} (got {len(res.ids)} ids)"
    if res.text != REF_TEXT:
        return f"answer text differs ({len(res.text)} bytes, expected {len(REF_TEXT)})"
    if hashlib.sha256(res.text).hexdigest() != REF_TEXT_SHA256:
        return "answer text sha256 mismatch"
    if abs(res.min_margin - REF_MIN_MARGIN) > REF_MIN_MARGIN_TOL:
        return f"min logit margin {res.min_margin:.4f} != {REF_MIN_MARGIN}"
    return None


def escape_text(data: bytes) -> str:
    """Escape like the guest's [llm] text="..." line (spec rev 8 §11.4)."""
    out = []
    for b in data:
        if b == 0x5C:
            out.append("\\\\")
        elif b == 0x22:
            out.append('\\"')
        elif b == 0x0A:
            out.append("\\n")
        elif b < 0x20 or b >= 0x7F:
            out.append(f"\\x{b:02x}")
        else:
            out.append(chr(b))
    return "".join(out)


def unescape_text(s: str) -> bytes:
    """Inverse of escape_text; ValueError on malformed escapes."""
    out = bytearray()
    i = 0
    while i < len(s):
        c = s[i]
        if c != "\\":
            if ord(c) > 0x7E or ord(c) < 0x20:
                raise ValueError(f"unescaped byte 0x{ord(c):02x} at {i}")
            out.append(ord(c))
            i += 1
            continue
        if i + 1 >= len(s):
            raise ValueError("dangling backslash")
        e = s[i + 1]
        if e == "\\":
            out.append(0x5C)
            i += 2
        elif e == '"':
            out.append(0x22)
            i += 2
        elif e == "n":
            out.append(0x0A)
            i += 2
        elif e == "x" and len(s[i + 2:i + 4]) == 2 and all(ch in "0123456789abcdef" for ch in s[i + 2:i + 4]):
            out.append(int(s[i + 2:i + 4], 16))
            i += 4
        else:
            raise ValueError(f"invalid escape \\{e} at {i}")
    return bytes(out)


# ---- CLI -------------------------------------------------------------------------

def run_check(model: Path, tokenizer: Path) -> int:
    for p in (model, tokenizer):
        if not p.is_file():
            print(f"[llm_ref][FAIL] missing {p}")
            return 1
    mdata = model.read_bytes()
    tdata = tokenizer.read_bytes()
    try:
        h = parse_header(mdata)
        tok = Tokenizer(tdata, abs(h["vocab_size"]))
    except ValueError as exc:
        print(f"[llm_ref][FAIL] {exc}")
        return 1
    hdr = tuple(h[f] for f in HEADER_FIELDS)
    problems = []
    if len(mdata) != REF_MODEL_SIZE:
        problems.append(f"model size {len(mdata)} != {REF_MODEL_SIZE}")
    if len(tdata) != REF_TOKENIZER_SIZE:
        problems.append(f"tokenizer size {len(tdata)} != {REF_TOKENIZER_SIZE}")
    if hdr != REF_HEADER:
        problems.append(f"header {hdr} != {REF_HEADER}")
    if tok.max_token_length != REF_MAX_TOKEN_LENGTH:
        problems.append(f"max_token_length {tok.max_token_length} != {REF_MAX_TOKEN_LENGTH}")
    if problems:
        for p in problems:
            print(f"[llm_ref][FAIL] {p}")
        return 1
    res = generate_from_bytes(mdata, tdata, REF_PROMPT, REF_MAX_TOKENS)
    err = compare_with_reference(res)
    if err:
        print(f"[llm_ref][FAIL] {err}")
        print(f"[llm_ref]   ids={','.join(map(str, res.ids))}")
        print(f"[llm_ref]   text=\"{escape_text(res.text)}\" min_margin={res.min_margin:.6f}")
        return 1
    print(f"[llm_ref][PASS] reference: tokens={len(res.ids)} bytes={len(res.text)} "
          f"sha256={REF_TEXT_SHA256[:8]}... min_margin={res.min_margin:.4f}")
    plaus = generate_from_bytes(mdata, tdata, "", REF_PLAUSIBLE_TOKENS)
    if plaus.text != REF_PLAUSIBLE_TEXT:
        print(f"[llm_ref][FAIL] plausibility (empty prompt): \"{escape_text(plaus.text)}\"")
        return 1
    print(f"[llm_ref][PASS] plausibility: empty prompt, {REF_PLAUSIBLE_TOKENS} tokens")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="TTOS llama2.c host reference (spec rev 8 §11.2)")
    ap.add_argument("--check", action="store_true", help="check the pinned values of spec rev 8 §11.8")
    ap.add_argument("--model", type=Path, default=None, help="llama2.c v0 checkpoint")
    ap.add_argument("--tokenizer", type=Path, default=None, help="llama2.c tokenizer.bin")
    ap.add_argument("--prompt", default=REF_PROMPT, help="prompt text (UTF-8)")
    ap.add_argument("-n", type=int, default=REF_MAX_TOKENS, help="max tokens to generate")
    args = ap.parse_args(sys.argv[1:] if argv is None else argv)
    model = args.model or DEFAULT_MODEL
    tokenizer = args.tokenizer or DEFAULT_TOKENIZER
    if args.check:
        return run_check(model, tokenizer)
    if args.n < 1:
        ap.error("-n must be >= 1")
    try:
        res = generate(model, tokenizer, args.prompt, args.n)
    except (OSError, ValueError) as exc:
        print(f"[llm_ref][ERROR] {exc}", file=sys.stderr)
        return 1
    print(f"prompt_ids={','.join(map(str, res.prompt_ids))}")
    print(f"ids={','.join(map(str, res.ids))}")
    print(f"text=\"{escape_text(res.text)}\"")
    print(f"tokens={len(res.ids)} bytes={len(res.text)} sha256={hashlib.sha256(res.text).hexdigest()} "
          f"min_margin={res.min_margin:.6f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
