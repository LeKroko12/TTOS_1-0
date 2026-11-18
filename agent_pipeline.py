import subprocess
import json
import re
import sys
import concurrent.futures
from pathlib import Path

WORKERS = {
    "kernel_core":  {"cli": "claude", "dir": "boot, kernel (Memory/Paging/Interrupts)"},
    "sched_abi":    {"cli": "claude", "dir": "kernel, kernel/include/ttos/abi (Scheduler/IPC/Syscalls)"},
    "rust_drivers": {"cli": "agy",    "dir": "rust_modules, kernel/include/ttos/abi (Drivers/VFS/Sandbox)"},
    "wm":           {"cli": "agy",    "dir": "userspace (Window Manager/Graphics)"},
    "shell_ui":     {"cli": "agy",    "dir": "userspace (Shell/UI)"},
}

def call_agent(cli: str, prompt: str, allow_write: bool = True) -> str:
    if cli == "claude":
        cmd = ["claude", "-p", prompt, "--dangerously-skip-permissions"]
        if allow_write:
            cmd += ["--allowedTools", "Read,Write,Edit,Bash"]
    else:
        # Antigravity CLI (agy) im nicht-interaktiven Modus mit Auto-Approve
        cmd = ["agy", "-p", prompt, "--dangerously-skip-permissions"]

    res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", shell=True)
    if res.returncode != 0:
        raise RuntimeError(f"{cli} Fehler:\n{res.stderr or res.stdout}")
    return res.stdout.strip()

def run_worker(worker_id: str, task_desc: str):
    cfg = WORKERS[worker_id]
    template = Path(".agents/prompts/worker_template.md").read_text(encoding="utf-8-sig", errors="replace")
    prompt = (
        f"{template}\n"
        f"Dein Zuständigkeitsbereich (NUR HIER SCHREIBEN): {cfg['dir']}\n"
        f"Gemeinsame ABI-Header: kernel/include/ttos/abi/\n"
        f"Aufgabe: {task_desc}"
    )
    print(f"[*] Starte Worker [{worker_id}] via {cfg['cli']}...")
    out = call_agent(cfg["cli"], prompt, allow_write=True)
    Path(f".agents/logs/worker_{worker_id}.log").write_text(out, encoding="utf-8")
    print(f"[+] Worker [{worker_id}] fertig.")

def run_build_and_test() -> bool:
    log_file = Path(".agents/logs/build_errors.log")
    serial_log = Path(".agents/logs/serial.log")
    log_file.unlink(missing_ok=True)
    serial_log.unlink(missing_ok=True)

    print("=== 4. Build & Test Runner (Make + QEMU) ===")
    build = subprocess.run(["wsl", "make"], capture_output=True, text=True, encoding="utf-8", errors="replace", shell=True)
    if build.returncode != 0:
        log_file.write_text(build.stderr or build.stdout, encoding="utf-8")
        print("[!] Compiler-Fehler! Details in .agents/logs/build_errors.log")
        return False

    try:
        # 8s Timeout wegen 5s Boot-Delay in boot/limine.conf
        subprocess.run(
            ["qemu-system-x86_64", "-cdrom", "ttos-1.0.iso", "-serial", f"file:{serial_log}", "-display", "none"],
            timeout=8, check=False, shell=True
        )
    except subprocess.TimeoutExpired:
        pass

    if serial_log.exists():
        serial_out = serial_log.read_text(encoding="utf-8-sig", errors="ignore")
        if any(err in serial_out for err in ["KERNEL_PANIC", "EXCEPTION", "Triple fault", "panicked at"]):
            log_file.write_text(serial_out, encoding="utf-8")
            print("[!] Runtime-Panic in QEMU erkannt!")
            return False

    return True

def extract_json(text: str) -> dict:
    match = re.search(r"\{[\s\S]*\}", text)
    if not match:
        raise ValueError(f"Kein JSON im Orchestrator-Output gefunden:\n{text}")
    return json.loads(match.group(0))

def main(feature_request: str):
    print("=== 1. System-Architekt (Opus 5.5 MAX Ultracode via claude) plant ===")
    arch_prompt = (
        f"{Path('.agents/prompts/architect.md').read_text(encoding='utf-8-sig', errors='replace')}\n"
        f"Gib die komplette Architektur-Spezifikation direkt als Markdown aus.\n"
        f"Aufgabe: {feature_request}"
    )
    spec_out = call_agent("claude", arch_prompt, allow_write=True)
    Path(".agents/state/architecture_spec.md").write_text(spec_out, encoding="utf-8")
    print("[+] Architektur-Spezifikation gespeichert in .agents/state/architecture_spec.md")

    for attempt in range(1, 6):
        print(f"\n=== 2. Argon 4 Orchestrator (via agy - Durchlauf {attempt}/5) ===")
        orch_prompt = Path(".agents/prompts/orchestrator.md").read_text(encoding="utf-8-sig", errors="replace")
        orch_out = call_agent("agy", orch_prompt, allow_write=True)

        tasks = extract_json(orch_out)
        Path(".agents/state/tasks.json").write_text(json.dumps(tasks, indent=2, ensure_ascii=False), encoding="utf-8")
        print("[+] Aufgaben verteilt in .agents/state/tasks.json")

        print("=== 3. Worker arbeiten parallel (2x claude, 3x agy) ===")
        with concurrent.futures.ThreadPoolExecutor(max_workers=5) as executor:
            futures = [
                executor.submit(run_worker, w_id, task_text)
                for w_id, task_text in tasks.items() if w_id in WORKERS and task_text
            ]
            for f in concurrent.futures.as_completed(futures):
                f.result()

        if run_build_and_test():
            print("[+] Erfolg! TTOS_1-0 kompiliert und bootet fehlerfrei.")
            break

if __name__ == "__main__":
    task = sys.argv[1] if len(sys.argv) > 1 else "Behebe die P0- und P1-Probleme aus PLAN.md und synchronisiere Kernel und Rust-Module"
    main(task)

