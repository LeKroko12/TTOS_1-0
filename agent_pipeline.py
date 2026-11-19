import os
import subprocess
import json
import re
import sys
import time
import threading
import concurrent.futures
from pathlib import Path
from rich.live import Live
from rich.table import Table
from rich.panel import Panel
from rich.console import Console, Group

console = Console()

WORKERS = {
    "kernel_core":  {"cli": "claude", "model": "claude-opus-5-5",      "effort": "high",  "dir": "boot, kernel (Memory/Paging/Interrupts)"},
    "sched_abi":    {"cli": "claude", "model": "claude-opus-5-5",      "effort": "high",  "dir": "kernel, kernel/include/ttos/abi (Scheduler/IPC/Syscalls)"},
    "rust_drivers": {"cli": "agy",    "model": "gemini-4-neon-xhigh",  "effort": "xhigh", "dir": "rust_modules, kernel/include/ttos/abi (Drivers/VFS/Sandbox)"},
    "wm":           {"cli": "agy",    "model": "gemini-4-neon-high",   "effort": "high",  "dir": "userspace (Window Manager/Graphics)"},
    "shell_ui":     {"cli": "agy",    "model": "gemini-4-hydrogen-xhigh",     "effort": "xhigh", "dir": "userspace (Shell/UI)"},
}

STATUS = {
    "architect":    {"role": "System-Architekt (Claude)",  "state": "Wartet", "detail": "-", "start": None, "end": None, "edits": 0, "tokens": 0},
    "orchestrator": {"role": "Gemini 4 Neon Orch. (agy)", "state": "Wartet", "detail": "-", "start": None, "end": None, "edits": 0, "tokens": 0},
    "kernel_core":  {"role": "Worker: kernel_core (Claude)", "state": "Wartet", "detail": "-", "start": None, "end": None, "edits": 0, "tokens": 0},
    "sched_abi":    {"role": "Worker: sched_abi (Claude)",   "state": "Wartet", "detail": "-", "start": None, "end": None, "edits": 0, "tokens": 0},
    "rust_drivers": {"role": "Worker: rust_drivers (Neon)",   "state": "Wartet", "detail": "-", "start": None, "end": None, "edits": 0, "tokens": 0},
    "wm":           {"role": "Worker: wm (Neon)",             "state": "Wartet", "detail": "-", "start": None, "end": None, "edits": 0, "tokens": 0},
    "shell_ui":     {"role": "Worker: shell_ui (Hydrogen)",       "state": "Wartet", "detail": "-", "start": None, "end": None, "edits": 0, "tokens": 0},
}
LOCK = threading.Lock()
PIPELINE_START = time.time()
CURRENT_GOAL = ""

def update_status(agent_id: str, state: str, detail: str = None, add_edit: bool = False, tokens: int = None):
    with LOCK:
        info = STATUS[agent_id]
        if state == "Läuft..." and info["start"] is None:
            info["start"] = time.time()
        if state in ("Fertig", "Fehler") and info["start"] is not None and info["end"] is None:
            info["end"] = time.time()
        info["state"] = state
        if add_edit:
            info["edits"] += 1
        if tokens is not None:
            info["tokens"] = tokens
        if detail:
            clean = detail.strip().replace("\n", " ")
            info["detail"] = (clean[:62] + "...") if len(clean) > 65 else clean

def render_dashboard() -> Group:
    with LOCK:
        done_count = sum(1 for v in STATUS.values() if v["state"] == "Fertig")
        total_edits = sum(v["edits"] for v in STATUS.values())
        total_elapsed = int(time.time() - PIPELINE_START)

        header_text = (
            f"[bold white]Ziel:[/bold white] {CURRENT_GOAL[:85]}{'...' if len(CURRENT_GOAL) > 85 else ''}\n"
            f"[bold cyan]Fortschritt:[/bold cyan] {done_count}/7 Agenten fertig   |   "
            f"[bold green]Datei-Änderungen:[/bold green] {total_edits}   |   "
            f"[bold yellow]Gesamtzeit:[/bold yellow] {total_elapsed}s"
        )
        header = Panel(header_text, title="[bold cyan]TTOS_1-0 Multi-Agent Live-Monitor[/bold cyan]", border_style="cyan")

        table = Table(expand=True)
        table.add_column("Agent", style="bold cyan", width=27)
        table.add_column("Status", width=11)
        table.add_column("Zeit", justify="right", width=6)
        table.add_column("Edits", justify="right", width=6)
        table.add_column("Aktuelle Aktivität (Live-Stream)", style="white")

        for info in STATUS.values():
            st = info["state"]
            color = "yellow" if "Läuft" in st else ("green" if st == "Fertig" else ("red" if st == "Fehler" else "dim"))
            if info["start"] is None:
                elapsed = "-"
            elif info["end"] is not None:
                elapsed = f"{int(info['end'] - info['start'])}s"
            else:
                elapsed = f"{int(time.time() - info['start'])}s"

            edits_str = str(info["edits"]) if info["edits"] > 0 else "-"
            table.add_row(info["role"], f"[{color}]{st}[/{color}]", elapsed, edits_str, info["detail"])

    return Group(header, table)

def call_agent_stream(agent_id: str, cli: str, prompt: str, log_path: Path, model: str = None, effort: str = None) -> str:
    update_status(agent_id, "Läuft...", f"Starte ({model or 'default'} / {effort or 'default'})...")

    prompt_file = Path(f".agents/state/prompt_{agent_id}.txt")
    prompt_file.write_text(prompt, encoding="utf-8")
    short_trigger = f"Lies {prompt_file.as_posix()} und fuehre die darin stehende Aufgabe exakt aus."

    if cli == "claude":
        cmd = [
            "claude", "-p", short_trigger,
            "--dangerously-skip-permissions",
            "--allowedTools", "Read,Write,Edit,Bash",
            "--output-format", "stream-json",
            "--verbose"
        ]
        if model:
            cmd += ["--model", model]
        if effort:
            cmd += ["--effort", effort]
    else:
        cmd = ["agy", "-p", short_trigger, "--dangerously-skip-permissions"]
        if model:
            cmd += ["--model", model]

    env = {**os.environ, "BASH_DEFAULT_TIMEOUT_MS": "30000"}
    proc = subprocess.Popen(
        cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True, encoding="utf-8", errors="replace", shell=True, bufsize=1, env=env
    )

    raw_lines = []
    final_result = ""
    assistant_texts = []
    last_non_empty = ""

    with log_path.open("w", encoding="utf-8") as lf:
        for line in proc.stdout:
            lf.write(line)
            lf.flush()
            raw_lines.append(line)
            s = line.strip()
            if not s:
                continue
            last_non_empty = s

            if cli == "claude" and s.startswith("{"):
                try:
                    evt = json.loads(s)
                    etype = evt.get("type")
                    if etype == "system" and evt.get("subtype") == "thinking_tokens":
                        tok = evt.get("estimated_tokens", 0)
                        update_status(agent_id, "Läuft...", f"Denkt nach ({tok:,} Tokens)...", tokens=tok)
                    elif etype == "assistant":
                        for block in evt.get("message", {}).get("content", []):
                            btype = block.get("type")
                            if btype == "thinking":
                                update_status(agent_id, "Läuft...", "Denkt nach (Reasoning)...")
                            elif btype == "tool_use":
                                tname = block.get("name", "Tool")
                                inp = block.get("input", {})
                                tpath = inp.get("file_path") or inp.get("command", "")
                                is_edit = tname in ("Write", "Edit", "MultiEdit")
                                update_status(agent_id, "Läuft...", f"Tool: {tname} {tpath}", add_edit=is_edit)
                            elif btype == "text" and block.get("text"):
                                assistant_texts.append(block["text"])
                                update_status(agent_id, "Läuft...", block["text"])
                    elif etype == "result":
                        final_result = evt.get("result", "")
                except json.JSONDecodeError:
                    update_status(agent_id, "Läuft...", s)
            else:
                is_agy_edit = any(k in s.lower() for k in ("wrote ", "created ", "edited ", "updated "))
                update_status(agent_id, "Läuft...", s, add_edit=is_agy_edit)

    proc.wait()
    if proc.returncode != 0:
        err_preview = last_non_empty or f"Exit-Code {proc.returncode}"
        update_status(agent_id, "Fehler", f"ERR: {err_preview}")
        raise RuntimeError(f"{agent_id} Fehler (Code {proc.returncode}) - Details in {log_path}")

    output = final_result.strip() or "\n".join(assistant_texts).strip() or "".join(raw_lines).strip()
    update_status(agent_id, "Fertig", f"Abgeschlossen ({len(raw_lines)} Events)")
    return output

def run_worker(worker_id: str, task_desc: str):
    cfg = WORKERS[worker_id]
    template = Path(".agents/prompts/worker_template.md").read_text(encoding="utf-8-sig", errors="replace")
    prompt = (
        f"{template}\n"
        f"Dein Zuständigkeitsbereich (NUR HIER SCHREIBEN): {cfg['dir']}\n"
        f"Gemeinsame ABI-Header: kernel/include/ttos/abi/\n"
        f"Aufgabe: {task_desc}"
    )
    call_agent_stream(worker_id, cfg["cli"], prompt, Path(f".agents/logs/worker_{worker_id}.log"), model=cfg["model"], effort=cfg["effort"])

def extract_json(text: str) -> dict:
    match = re.search(r"\{[\s\S]*\}", text)
    if not match:
        raise ValueError(f"Kein JSON im Orchestrator-Output gefunden:\n{text}")
    return json.loads(match.group(0))

def main(feature_request: str, resume: bool = False):
    global CURRENT_GOAL, PIPELINE_START
    CURRENT_GOAL = feature_request
    PIPELINE_START = time.time()

    Path(".agents/logs").mkdir(parents=True, exist_ok=True)
    Path(".agents/state").mkdir(parents=True, exist_ok=True)

    with Live(render_dashboard(), refresh_per_second=4, console=console) as live:
        stop_event = threading.Event()
        def keep_updating():
            while not stop_event.is_set():
                live.update(render_dashboard())
                time.sleep(0.25)

        threading.Thread(target=keep_updating, daemon=True).start()

        try:
            spec_path = Path(".agents/state/architecture_spec.md")
            tasks_path = Path(".agents/state/tasks.json")

            # 1. System-Architekt
            if resume and spec_path.exists() and spec_path.stat().st_size > 0:
                spec_out = spec_path.read_text(encoding="utf-8")
                update_status("architect", "Fertig", "Aus Zwischenspeicher geladen (--resume)")
            else:
                arch_prompt = (
                    f"{Path('.agents/prompts/architect.md').read_text(encoding='utf-8-sig', errors='replace')}\n"
                    f"Gib die komplette Architektur-Spezifikation direkt als Markdown aus.\n"
                    f"Aufgabe: {feature_request}"
                )
                spec_out = call_agent_stream("architect", "claude", arch_prompt, Path(".agents/logs/architect.log"), model="claude-opus-5-5", effort="xhigh")
                spec_path.write_text(spec_out, encoding="utf-8")

            # 2. Argon 4 Orchestrator
            if resume and tasks_path.exists() and tasks_path.stat().st_size > 0:
                tasks = json.loads(tasks_path.read_text(encoding="utf-8"))
                update_status("orchestrator", "Fertig", "Aufgaben aus Zwischenspeicher geladen (--resume)")
            else:
                orch_prompt = f"{Path('.agents/prompts/orchestrator.md').read_text(encoding='utf-8-sig', errors='replace')}\n\nZiel: {feature_request}\n\nArchitektur-Spezifikation:\n{spec_out}"
                orch_out = call_agent_stream("orchestrator", "agy", orch_prompt, Path(".agents/logs/orchestrator.log"), model="gemini-4-neon")
                tasks = extract_json(orch_out)
                tasks_path.write_text(json.dumps(tasks, indent=2, ensure_ascii=False), encoding="utf-8")

            # 3. 5 Worker parallel
            with concurrent.futures.ThreadPoolExecutor(max_workers=5) as executor:
                futures = [
                    executor.submit(run_worker, w_id, task_text)
                    for w_id, task_text in tasks.items() if w_id in WORKERS and task_text
                ]
                for f in concurrent.futures.as_completed(futures):
                    f.result()
        finally:
            stop_event.set()
            live.update(render_dashboard())

    console.print("\n[bold green][+] Fertig! Alle Live-Logs liegen in .agents/logs/[/bold green]")

if __name__ == "__main__":
    is_resume = "--resume" in sys.argv
    args = [a for a in sys.argv[1:] if a != "--resume"]
    task = args[0] if args else "Lies PLAN.md und implementiere vollstaendig Phase 5."
    main(task, resume=is_resume)


