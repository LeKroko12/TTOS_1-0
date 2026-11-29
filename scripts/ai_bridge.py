#!/usr/bin/env python3
"""
TTOS 1.0 - TT-AI host bridge client (spec rev 6 §7.15.2). Standard library only.

Connects as a TCP client to the COM2 server of QEMU (`build_iso.py --run` opens
tcp:127.0.0.1:4555,server=on,wait=off) and answers TT-AI questions with bridge
protocol 1 (scripts/ttai_host.py). Reconnects every 2 s.

  python scripts/ai_bridge.py [--host 127.0.0.1] [--port 4555]
                              [--ollama http://127.0.0.1:11434] [--model llama3.2] [--echo]

Ollama mode: POST <ollama>/api/generate with {"model", "prompt", "system", "stream": true};
every "response" field is passed on as T pieces (<= 1024 bytes).
--echo     : answers "ECHO: <prompt>" with model name "echo" (no Ollama needed).
Prompts are sent only to the given Ollama URL (default: local host).
"""

from __future__ import annotations

import argparse
import json
import socket
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Callable

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ttai_host  # noqa: E402

RECONNECT_DELAY_S = 2.0
OLLAMA_TIMEOUT_S = 300.0
SYSTEM_PROMPT = (
    "Du bist TT-AI, der Assistent des Betriebssystems TTOS. "
    "Antworte immer auf Deutsch, kurz und praezise. "
    "Code gibst du in Markdown-Codebloecken mit Sprachangabe aus (z. B. ```python)."
)


def log(msg: str) -> None:
    print(f"[ai_bridge] {msg}", flush=True)


def make_ollama_answer(base_url: str, model: str) -> ttai_host.AnswerFn:
    """Returns an answer_fn that streams from Ollama's /api/generate."""
    url = base_url.rstrip("/") + "/api/generate"

    def answer(prompt: str, emit: Callable[[str], None], cancelled: Callable[[], bool]) -> None:
        body = json.dumps(
            {"model": model, "prompt": prompt, "system": SYSTEM_PROMPT, "stream": True}
        ).encode("utf-8")
        req = urllib.request.Request(
            url, data=body, method="POST", headers={"Content-Type": "application/json"}
        )
        try:
            resp = urllib.request.urlopen(req, timeout=OLLAMA_TIMEOUT_S)
        except urllib.error.HTTPError as exc:
            raise RuntimeError(f"Ollama HTTP {exc.code}") from exc
        except (urllib.error.URLError, OSError) as exc:
            raise RuntimeError("Ollama nicht erreichbar") from exc
        with resp:
            for raw in resp:
                if cancelled():
                    return
                raw = raw.strip()
                if not raw:
                    continue
                try:
                    obj = json.loads(raw.decode("utf-8", errors="replace"))
                except json.JSONDecodeError as exc:
                    raise RuntimeError("Ungueltige Antwort von Ollama") from exc
                if obj.get("error"):
                    raise RuntimeError(f"Ollama: {obj['error']}")
                piece = obj.get("response")
                if piece:
                    emit(str(piece))
                if obj.get("done"):
                    return

    return answer


def serve(host: str, port: int, answer_fn: ttai_host.AnswerFn, model: str) -> None:
    """Connect to the QEMU COM2 server forever, reconnecting every 2 s."""
    waiting_logged = False
    while True:
        try:
            sock = socket.create_connection((host, port), timeout=RECONNECT_DELAY_S)
        except OSError:
            if not waiting_logged:
                log(f"warte auf QEMU COM2 unter {host}:{port} (neuer Versuch alle 2 s) ...")
                waiting_logged = True
            time.sleep(RECONNECT_DELAY_S)
            continue
        waiting_logged = False
        log(f"verbunden mit {host}:{port}, Modell {model}")
        session = ttai_host.BridgeSession(sock, answer_fn, model)
        try:
            session.serve_forever()
        finally:
            try:
                sock.close()
            except OSError:
                pass
        log(f"Verbindung getrennt (Fragen: {session.questions}, ok: {session.answers_ok}, "
            f"Fehler: {session.answers_err})")
        time.sleep(RECONNECT_DELAY_S)


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="TTOS TT-AI host bridge (COM2, protocol 1)")
    parser.add_argument("--host", default="127.0.0.1", help="QEMU COM2 TCP server host")
    parser.add_argument("--port", type=int, default=4555, help="QEMU COM2 TCP server port")
    parser.add_argument("--ollama", default="http://127.0.0.1:11434", help="Ollama base URL")
    parser.add_argument("--model", default="llama3.2", help="Ollama model name")
    parser.add_argument("--echo", action="store_true", help="echo mode without Ollama")
    args = parser.parse_args(argv)
    if not 1 <= args.port <= 65535:
        parser.error("--port must be 1..65535")
    return args


def main(argv: list[str] | None = None) -> int:
    args = parse_args(sys.argv[1:] if argv is None else argv)
    if args.echo:
        model = "echo"
        answer_fn: ttai_host.AnswerFn = ttai_host.echo_answer
        log("Echo-Modus")
    else:
        model = args.model
        if not ttai_host.MODEL_RE.match(model):
            log(f"ungueltiger Modellname fuer Protokoll 1: {model!r}")
            return 2
        answer_fn = make_ollama_answer(args.ollama, model)
        log(f"Ollama-Modus: {args.ollama} Modell {model}")
    try:
        serve(args.host, args.port, answer_fn, model)
    except KeyboardInterrupt:
        log("beendet")
    return 0


if __name__ == "__main__":
    sys.exit(main())
