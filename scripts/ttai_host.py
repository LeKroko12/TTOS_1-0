#!/usr/bin/env python3
"""
TTOS 1.0 - TT-AI host bridge, host side of bridge protocol 1 (spec rev 6 §7.15.1, §7.15.2).

Standard library only. Used by scripts/ai_bridge.py (Ollama / echo) and by the
test harness in scripts/build_iso.py (AI bridge mock, model "ttos-test").

Protocol 1 (byte stream over COM2, 115200 8N1):
  guest -> host   "HELLO TTOS/1.0 1\\n" | "PING\\n" | "Q <id> <len>\\n<prompt>" | "C <id>\\n"
  host  -> guest  "HELLO BRIDGE 1 <model>\\n" | "PONG\\n" | "T <id> <len>\\n<bytes>"
                  | "E <id> OK\\n" | "E <id> ERR <text>\\n"
Header lines are ASCII, end with "\\n" and are at most 80 bytes including "\\n".
A payload follows its header directly with exactly <len> bytes (UTF-8).
"""

from __future__ import annotations

import re
import select
import socket
import threading
from typing import Callable, Optional

PROTOCOL_VERSION = 1
HEADER_MAX = 80               # bytes including "\n"
PROMPT_MAX = 4096             # guest prompt limit (Q <len>)
CHUNK_MAX = 1024              # host answer piece limit (T <len>)
ERR_TEXT_MAX = 60             # ASCII characters in "E <id> ERR <text>"
MODEL_RE = re.compile(r"^[A-Za-z0-9._:/-]{1,48}$")
DEFAULT_MODEL = "echo"

AnswerFn = Callable[[str, Callable[[str], None], Callable[[], bool]], None]


def sanitize_error_text(text: str) -> str:
    """Reduce an arbitrary message to printable ASCII, at most ERR_TEXT_MAX chars."""
    cleaned = "".join(ch if 32 <= ord(ch) < 127 else " " for ch in str(text))
    cleaned = " ".join(cleaned.split())
    if not cleaned:
        cleaned = "Fehler"
    return cleaned[:ERR_TEXT_MAX]


def echo_answer(prompt: str, emit: Callable[[str], None], cancelled: Callable[[], bool]) -> None:
    """Echo mode (spec §7.15.2 --echo, test harness): answer "ECHO: <prompt>"."""
    if not cancelled():
        emit("ECHO: " + prompt)


class _Request:
    """One running question (Q) with its cancellation flag."""

    def __init__(self, req_id: int, prompt: str) -> None:
        self.req_id = req_id
        self.prompt = prompt
        self.cancel_event = threading.Event()
        self.thread: Optional[threading.Thread] = None


class BridgeSession:
    """Host side of bridge protocol 1 on one connected stream socket.

    sock      : connected socket (QEMU COM2 chardev, socketpair in tests, ...)
    answer_fn : answer_fn(prompt, emit, cancelled) delivers the answer in pieces via
                emit(str); cancelled() turns True after "C <id>" or a newer "Q".
                An exception raised by answer_fn is reported as "E <id> ERR <text>".
    model     : model name announced in "HELLO BRIDGE 1 <model>".

    Use serve_forever() (until EOF, error or stop()) or call step() repeatedly.
    Each question runs answer_fn in its own thread, so "C" and "PING" are answered
    while an answer is being produced. All writes to the socket are serialized.
    """

    def __init__(self, sock: socket.socket, answer_fn: AnswerFn, model: str = DEFAULT_MODEL) -> None:
        if not MODEL_RE.match(model or ""):
            raise ValueError(f"invalid model name for protocol 1: {model!r}")
        self.sock = sock
        # Blocking socket: reads wait in select() (step), writes block in sendall.
        # The timeout is never changed afterwards, so reader and answer threads
        # cannot interfere with each other.
        self.sock.settimeout(None)
        self.answer_fn = answer_fn
        self.model = model
        self.closed = False
        # Statistics (read by ai_bridge.py and the test harness).
        self.hellos = 0
        self.pings = 0
        self.questions = 0
        self.cancels = 0
        self.answers_ok = 0
        self.answers_err = 0
        self.invalid_lines = 0

        self._buf = bytearray()
        self._skip_line = False        # discarding the rest of an over-long header
        self._pending_q: Optional[tuple[int, int]] = None   # (id, len) waiting for payload
        self._send_lock = threading.Lock()
        self._state_lock = threading.Lock()
        self._current: Optional[_Request] = None
        self._stop = threading.Event()

    # ---- public API ----------------------------------------------------------------

    def stop(self) -> None:
        """Ask serve_forever() to return and cancel a running answer."""
        self._stop.set()
        self._cancel_current()

    def serve_forever(self, poll_interval: float = 0.2) -> None:
        """Serve the connection until EOF, a socket error or stop()."""
        try:
            while not self._stop.is_set() and not self.closed:
                self.step(poll_interval)
        finally:
            self._cancel_current()
            self._join_current(2.0)

    def step(self, timeout: Optional[float] = 0.2) -> bool:
        """Wait up to `timeout` seconds for data and process it. False once closed."""
        if self.closed:
            return False
        try:
            readable, _, _ = select.select([self.sock], [], [], timeout)
            if not readable:
                return True
            data = self.sock.recv(4096)
        except (socket.timeout, BlockingIOError, InterruptedError):
            return True
        except (OSError, ValueError):
            self._mark_closed()
            return False
        if not data:
            self._mark_closed()
            return False
        self.feed(data)
        return not self.closed

    def feed(self, data: bytes) -> None:
        """Process received guest bytes (also usable without a socket read loop)."""
        self._buf.extend(data)
        while not self.closed:
            if self._pending_q is not None:
                req_id, length = self._pending_q
                if len(self._buf) < length:
                    return
                payload = bytes(self._buf[:length])
                del self._buf[:length]
                self._pending_q = None
                self._start_question(req_id, payload)
                continue

            nl = self._buf.find(b"\n")
            if self._skip_line:
                if nl < 0:
                    self._buf.clear()
                    return
                del self._buf[: nl + 1]
                self._skip_line = False
                continue
            if nl < 0:
                if len(self._buf) >= HEADER_MAX:
                    # Over-long header: skip up to the next "\n".
                    self.invalid_lines += 1
                    self._buf.clear()
                    self._skip_line = True
                return
            if nl + 1 > HEADER_MAX:
                self.invalid_lines += 1
                del self._buf[: nl + 1]
                continue
            line = bytes(self._buf[:nl])
            del self._buf[: nl + 1]
            self._handle_line(line)

    # ---- protocol handling ------------------------------------------------------------

    def _handle_line(self, raw: bytes) -> None:
        if raw.endswith(b"\r"):
            raw = raw[:-1]
        try:
            line = raw.decode("ascii")
        except UnicodeDecodeError:
            self.invalid_lines += 1
            return
        parts = line.split(" ")
        keyword = parts[0] if parts else ""

        if keyword == "HELLO":
            # "HELLO TTOS/1.0 1"
            if len(parts) == 3 and parts[1].startswith("TTOS/") and parts[2] == str(PROTOCOL_VERSION):
                self.hellos += 1
                self._send(f"HELLO BRIDGE {PROTOCOL_VERSION} {self.model}\n".encode("ascii"))
            else:
                self.invalid_lines += 1
        elif keyword == "PING" and len(parts) == 1:
            self.pings += 1
            self._send(b"PONG\n")
        elif keyword == "Q" and len(parts) == 3:
            req_id = _parse_decimal(parts[1])
            length = _parse_decimal(parts[2])
            if req_id is None or req_id < 1 or length is None or not 1 <= length <= PROMPT_MAX:
                self.invalid_lines += 1
                return
            self._pending_q = (req_id, length)
        elif keyword == "C" and len(parts) == 2:
            req_id = _parse_decimal(parts[1])
            if req_id is None:
                self.invalid_lines += 1
                return
            self.cancels += 1
            with self._state_lock:
                cur = self._current
            if cur is not None and cur.req_id == req_id:
                cur.cancel_event.set()
        else:
            self.invalid_lines += 1

    def _start_question(self, req_id: int, payload: bytes) -> None:
        self.questions += 1
        prompt = payload.decode("utf-8", errors="replace")
        # Only one question at a time: a newer Q replaces (cancels) the old one.
        self._cancel_current()
        req = _Request(req_id, prompt)
        worker = threading.Thread(
            target=self._run_answer, args=(req,), name=f"ttai-answer-{req_id}", daemon=True
        )
        req.thread = worker
        with self._state_lock:
            self._current = req
        worker.start()

    def _run_answer(self, req: _Request) -> None:
        def cancelled() -> bool:
            return req.cancel_event.is_set() or self.closed

        def emit(text: str) -> None:
            if cancelled() or not text:
                return
            data = str(text).encode("utf-8", errors="replace")
            for pos in range(0, len(data), CHUNK_MAX):
                if cancelled():
                    return
                piece = data[pos : pos + CHUNK_MAX]
                self._send(f"T {req.req_id} {len(piece)}\n".encode("ascii") + piece)

        try:
            self.answer_fn(req.prompt, emit, cancelled)
        except Exception as exc:  # noqa: BLE001 - every failure becomes an ERR frame
            if not cancelled():
                self.answers_err += 1
                text = sanitize_error_text(f"{type(exc).__name__}: {exc}" if str(exc) else type(exc).__name__)
                self._send(f"E {req.req_id} ERR {text}\n".encode("ascii"))
        else:
            if not cancelled():
                self.answers_ok += 1
                self._send(f"E {req.req_id} OK\n".encode("ascii"))
        finally:
            with self._state_lock:
                if self._current is req:
                    self._current = None

    # ---- helpers -------------------------------------------------------------------------

    def _send(self, data: bytes) -> None:
        if self.closed:
            return
        with self._send_lock:
            try:
                self.sock.sendall(data)
            except OSError:
                self._mark_closed()

    def _cancel_current(self) -> None:
        with self._state_lock:
            cur = self._current
        if cur is not None:
            cur.cancel_event.set()

    def _join_current(self, timeout: float) -> None:
        with self._state_lock:
            cur = self._current
        if cur is not None and cur.thread is not None and cur.thread is not threading.current_thread():
            cur.thread.join(timeout)

    def _mark_closed(self) -> None:
        self.closed = True
        self._stop.set()
        self._cancel_current()


def _parse_decimal(text: str) -> Optional[int]:
    if not text or len(text) > 10 or not text.isdigit() or not text.isascii():
        return None
    return int(text)


def _self_test() -> int:
    """Host self-test over socket.socketpair (spec §13.1 point 7)."""
    guest, host = socket.socketpair()
    session = BridgeSession(host, echo_answer, "ttos-test")
    server = threading.Thread(target=session.serve_forever, daemon=True)
    server.start()
    guest.settimeout(5.0)
    received = bytearray()

    def read_until(marker: bytes) -> None:
        while marker not in received:
            chunk = guest.recv(4096)
            if not chunk:
                raise RuntimeError("connection closed")
            received.extend(chunk)

    try:
        guest.sendall(b"HELLO TTOS/1.0 1\n")
        read_until(b"HELLO BRIDGE 1 ttos-test\n")
        guest.sendall(b"PING\n")
        read_until(b"PONG\n")
        received.clear()
        guest.sendall(b"Q 1 4\nping")
        read_until(b"E 1 OK\n")
        expected = b"T 1 10\nECHO: pingE 1 OK\n"
        if bytes(received) != expected:
            print(f"[ttai_host] FAIL unexpected answer: {bytes(received)!r}")
            return 1
        received.clear()
        guest.sendall(b"BOGUS LINE\nQ 2 x\nPING\n")
        read_until(b"PONG\n")
    finally:
        guest.close()
        server.join(3.0)
    if session.questions != 1 or session.answers_ok != 1 or session.invalid_lines != 2:
        print(f"[ttai_host] FAIL counters q={session.questions} ok={session.answers_ok} "
              f"invalid={session.invalid_lines}")
        return 1
    print("[ttai_host] self-test ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(_self_test())
