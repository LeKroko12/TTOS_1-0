import argparse
import os
import subprocess
import json
import re
import sys
import time
import threading
import concurrent.futures
import urllib.request
import urllib.error
from datetime import datetime
from pathlib import Path
from rich.live import Live
from rich.table import Table
from rich.panel import Panel
from rich.markdown import Markdown
from rich.console import Console, Group
from rich.progress import Progress, BarColumn, TextColumn

console = Console()
SPINNER = ["⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"]
STALL_SECONDS = 90
CLAUDE_POLL_COOLDOWN = 150
USAGE_CACHE_PATH = Path(".agents/state/usage_cache.json")
ANSI_RE = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")

WORKER_DIRS = {
    "kernel_core":  "boot, kernel (Memory/Paging/Interrupts)",
    "sched_abi":    "kernel, kernel/include/ttos/abi (Scheduler/IPC/Syscalls)",
    "rust_drivers": "rust_modules, kernel/include/ttos/abi (Drivers/VFS/Sandbox)",
    "wm":           "userspace (Window Manager/Graphics)",
    "shell_ui":     "userspace (Shell/UI)",
}

PROFILES = {
    "standard": {
        "architect":    {"cli": "claude", "model": "claude-opus-5-5",        "effort": "high",   "badge": "opus-5-5 / high"},
        "orchestrator": {"cli": "agy",    "model": "gemini-4-neon",          "effort": None,     "badge": "neon-4 / std"},
        "kernel_core":  {"cli": "claude", "model": "claude-opus-5-5",        "effort": "medium", "badge": "opus-5-5 / med"},
        "sched_abi":    {"cli": "claude", "model": "claude-opus-5-5",        "effort": "medium", "badge": "opus-5-5 / med"},
        "rust_drivers": {"cli": "agy",    "model": "gemini-4-neon-high",     "effort": "high",   "badge": "neon-4 / high"},
        "wm":           {"cli": "agy",    "model": "gemini-4-neon-medium",   "effort": "medium", "badge": "neon-4 / med"},
        "shell_ui":     {"cli": "agy",    "model": "gemini-4-hydrogen-high", "effort": "high",   "badge": "hydrogen / high"},
    },
    "fast": {
        "architect":    {"cli": "claude", "model": "claude-opus-5-5",          "effort": "medium", "badge": "opus-5-5 / med"},
        "orchestrator": {"cli": "agy",    "model": "gemini-4-neon",            "effort": None,     "badge": "neon-4 / std"},
        "kernel_core":  {"cli": "claude", "model": "claude-opus-5-5",          "effort": "low",    "badge": "opus-5-5 / low"},
        "sched_abi":    {"cli": "claude", "model": "claude-opus-5-5",          "effort": "low",    "badge": "opus-5-5 / low"},
        "rust_drivers": {"cli": "agy",    "model": "gemini-4-neon-medium",     "effort": "medium", "badge": "neon-4 / med"},
        "wm":           {"cli": "agy",    "model": "gemini-4-neon-low",        "effort": "low",    "badge": "neon-4 / low"},
        "shell_ui":     {"cli": "agy",    "model": "gemini-4-hydrogen-medium", "effort": "medium", "badge": "hydrogen / med"},
    },
    "max": {
        "architect":    {"cli": "claude", "model": "claude-opus-5-5",         "effort": "xhigh", "badge": "opus-5-5 / xhigh"},
        "orchestrator": {"cli": "agy",    "model": "gemini-4-neon",           "effort": None,    "badge": "neon-4 / std"},
        "kernel_core":  {"cli": "claude", "model": "claude-opus-5-5",         "effort": "high",  "badge": "opus-5-5 / high"},
        "sched_abi":    {"cli": "claude", "model": "claude-opus-5-5",         "effort": "high",  "badge": "opus-5-5 / high"},
        "rust_drivers": {"cli": "agy",    "model": "gemini-4-neon-xhigh",     "effort": "xhigh", "badge": "neon-4 / xhigh"},
        "wm":           {"cli": "agy",    "model": "gemini-4-neon-high",      "effort": "high",  "badge": "neon-4 / high"},
        "shell_ui":     {"cli": "agy",    "model": "gemini-4-hydrogen-xhigh", "effort": "xhigh", "badge": "hydrogen / xhigh"},
    },
}

PLAN_CHAT_SYS = (
    "Du bist der leitende System-Architekt (Opus 5.5) fuer das Betriebssystem-Projekt TTOS_1-0 im interaktiven Plan- & Fragen-Modus.\n"
    "Du hast NUR Lese-Rechte – aendere keine Dateien und schreibe noch keinen Produktivcode.\n"
    "Inspiziere bei Bedarf bestehende Dateien im Repo (z. B. PLAN.md, kernel/, rust_modules/, userspace/).\n"
    "Antworte auf Deutsch, strukturiert und praxisnah:\n"
    "1. Wenn wichtige Details offen sind, stelle 3 bis 5 kurze, nummerierte Rueckfragen mit konkreten Vorschlaegen.\n"
    "2. Sobald genug klar ist, praesentiere einen kompakten Architektur- & Umsetzungsplan fuer die 5 Bereiche "
    "(kernel_core, sched_abi, rust_drivers, wm, shell_ui) und frage, ob der Nutzer mit 'go' starten will."
)

ASK_CHAT_SYS = (
    "Du bist der System-Architekt (Opus 5.5) fuer TTOS_1-0 im reinen Fragen-Modus.\n"
    "Du hast NUR Lese-Rechte – aendere keine Dateien.\n"
    "Inspiziere bei Bedarf Dateien im Repo und beantworte die Fragen praezise, direkt und auf Deutsch."
)

ACTIVE_PROFILE = "standard"
ACTIVE_FILTER = "alle (5)"
WORKERS = {}
CLAUDE_LAST_POLL = 0.0

USAGE_LIMITS = {
    "claude": {"5h_pct": None, "5h_reset": None, "7d_pct": None, "7d_reset": None, "note": None, "updated": None},
    "gemini": {"5h_pct": None, "5h_reset": None, "7d_pct": None, "7d_reset": None, "note": None, "updated": None},
}

def _init_row(role: str, badge: str) -> dict:
    return {"role": role, "badge": badge, "state": "Wartet", "detail": "-", "start": None, "end": None, "last_evt": None, "edits": 0, "tokens": 0}

STATUS = {
    "architect":    _init_row("System-Architekt",     "opus-5-5 / high"),
    "orchestrator": _init_row("Orchestrator",         "neon-4 / std"),
    "kernel_core":  _init_row("Worker: kernel_core",  "opus-5-5 / med"),
    "sched_abi":    _init_row("Worker: sched_abi",    "opus-5-5 / med"),
    "rust_drivers": _init_row("Worker: rust_drivers", "neon-4 / high"),
    "wm":           _init_row("Worker: wm",           "neon-4 / med"),
    "shell_ui":     _init_row("Worker: shell_ui",     "hydrogen / high"),
    "build_iso":    _init_row("Build & ISO (WSL)",    "wsl make"),
}

LOCK = threading.Lock()
PIPELINE_START = time.time()
CURRENT_GOAL = ""

PROGRESS = Progress(
    TextColumn("[bold cyan]Fortschritt[/bold cyan]"),
    BarColumn(bar_width=28, complete_style="green", finished_style="bold green"),
    TextColumn("[bold white]{task.completed}/{task.total}[/bold white] Schritte"),
)
PROG_TASK = PROGRESS.add_task("pipeline", total=len(STATUS))

def load_usage_cache():
    if not USAGE_CACHE_PATH.exists():
        return
    try:
        data = json.loads(USAGE_CACHE_PATH.read_text(encoding="utf-8"))
        with LOCK:
            for provider in ("claude", "gemini"):
                if isinstance(data.get(provider), dict):
                    USAGE_LIMITS[provider].update(data[provider])
    except Exception:
        pass

def save_usage_cache():
    try:
        USAGE_CACHE_PATH.parent.mkdir(parents=True, exist_ok=True)
        with LOCK:
            snapshot = json.loads(json.dumps(USAGE_LIMITS))
        USAGE_CACHE_PATH.write_text(json.dumps(snapshot, indent=2), encoding="utf-8")
    except Exception:
        pass

def _to_pct(val, is_fraction: bool = False):
    if val is None:
        return None
    try:
        f = float(val)
    except (TypeError, ValueError):
        return None
    if is_fraction and f <= 1.0:
        f *= 100.0
    return max(0, min(100, int(round(f))))

def _fmt_reset(val) -> str:
    if val is None or val == "":
        return ""
    if isinstance(val, str):
        try:
            ts = datetime.fromisoformat(val.replace("Z", "+00:00")).timestamp()
        except ValueError:
            return val.strip()
    else:
        try:
            ts = float(val)
            if ts > 1e12:
                ts /= 1000.0
        except (TypeError, ValueError):
            return ""
    rem = int(ts - time.time())
    if rem <= 0:
        return "Reset"
    if rem >= 86400:
        return f"{rem // 86400}d {(rem % 86400) // 3600}h"
    if rem >= 3600:
        return f"{rem // 3600}h {(rem % 3600) // 60}m"
    return f"{max(1, rem // 60)}m"

def _mini_bar(pct, reset_val=None, fallback: str = "warte...") -> str:
    if pct is None:
        return f"[dim]{fallback}[/dim]"
    filled = max(0, min(10, int(round(pct / 10))))
    color = "red" if pct >= 85 else ("yellow" if pct >= 60 else "green")
    bar = f"[{color}]{'█' * filled}[/{color}][dim]{'░' * (10 - filled)}[/dim]"
    r_str = _fmt_reset(reset_val)
    suffix = f" [dim]({r_str})[/dim]" if r_str else ""
    return f"{bar} [bold {color}]{pct:3d}%[/bold {color}]{suffix}"

def _read_claude_oauth_token():
    env_tok = os.environ.get("CLAUDE_CODE_OAUTH_TOKEN")
    if env_tok:
        return env_tok.strip()
    cfg_dir = Path(os.environ["CLAUDE_CONFIG_DIR"]) if os.environ.get("CLAUDE_CONFIG_DIR") else (Path.home() / ".claude")
    for fname in (".credentials.json", "credentials.json"):
        p = cfg_dir / fname
        if p.exists():
            try:
                data = json.loads(p.read_text(encoding="utf-8"))
                tok = (data.get("claudeAiOauth") or {}).get("accessToken") or data.get("accessToken")
                if tok:
                    return tok.strip()
            except Exception:
                pass
    return None

def refresh_claude_usage(force: bool = False):
    global CLAUDE_LAST_POLL
    now = time.time()
    if not force and (now - CLAUDE_LAST_POLL) < CLAUDE_POLL_COOLDOWN:
        return
    CLAUDE_LAST_POLL = now

    token = _read_claude_oauth_token()
    if not token:
        with LOCK:
            USAGE_LIMITS["claude"]["note"] = "kein ~/.claude Login"
        return

    req = urllib.request.Request(
        "https://api.anthropic.com/api/oauth/usage",
        headers={
            "Authorization": f"Bearer {token}",
            "anthropic-beta": "oauth-2025-04-20",
            "User-Agent": "claude-code/2.1.0",
            "Accept": "application/json",
        },
        method="GET",
    )
    try:
        with urllib.request.urlopen(req, timeout=10) as resp:
            data = json.loads(resp.read().decode("utf-8", errors="replace"))
        Path(".agents/logs").mkdir(parents=True, exist_ok=True)
        Path(".agents/logs/claude_usage.json").write_text(json.dumps(data, indent=2), encoding="utf-8")

        changed = False
        with LOCK:
            c = USAGE_LIMITS["claude"]
            five = data.get("five_hour")
            if isinstance(five, dict):
                pct = _to_pct(five.get("utilization"), is_fraction=False)
                if pct is not None:
                    c["5h_pct"] = pct
                    changed = True
                if five.get("resets_at"):
                    c["5h_reset"] = five["resets_at"]
                    changed = True
            seven = data.get("seven_day") or data.get("seven_day_opus")
            if isinstance(seven, dict):
                pct = _to_pct(seven.get("utilization"), is_fraction=False)
                if pct is not None:
                    c["7d_pct"] = pct
                    changed = True
                if seven.get("resets_at"):
                    c["7d_reset"] = seven["resets_at"]
                    changed = True
            c["note"] = None
            c["updated"] = time.time()
        if changed:
            save_usage_cache()
    except urllib.error.HTTPError as e:
        with LOCK:
            USAGE_LIMITS["claude"]["note"] = "Token abgelaufen" if e.code == 401 else ("API-Limit (Cache)" if e.code == 429 else f"HTTP {e.code}")
    except Exception:
        with LOCK:
            USAGE_LIMITS["claude"]["note"] = "offline (Cache)"

def refresh_claude_usage_async(force: bool = False):
    threading.Thread(target=refresh_claude_usage, args=(force,), daemon=True).start()

def parse_claude_rate_limit(evt: dict):
    info = evt.get("rate_limit_info") or evt.get("rate_limits") or {}
    if not isinstance(info, dict):
        return
    changed = False
    with LOCK:
        c = USAGE_LIMITS["claude"]
        unified = info.get("unifiedWindows") or info
        for src_key, dst_prefix in (("five_hour", "5h"), ("seven_day", "7d"), ("seven_day_opus", "7d")):
            win = unified.get(src_key)
            if isinstance(win, dict):
                pct = _to_pct(win.get("used_percentage"), is_fraction=False)
                if pct is None:
                    pct = _to_pct(win.get("utilization"), is_fraction=True)
                if pct is not None:
                    c[f"{dst_prefix}_pct"] = pct
                    changed = True
                rst = win.get("resetsAt") or win.get("resets_at")
                if rst is not None:
                    c[f"{dst_prefix}_reset"] = rst
                    changed = True
        rl_type = info.get("rateLimitType") or info.get("rate_limit_type")
        if rl_type in ("five_hour", "seven_day", "seven_day_opus", "seven_day_sonnet"):
            dst_prefix = "5h" if rl_type == "five_hour" else "7d"
            pct = _to_pct(info.get("used_percentage"), is_fraction=False)
            if pct is None:
                pct = _to_pct(info.get("utilization"), is_fraction=True)
            if pct is not None:
                c[f"{dst_prefix}_pct"] = pct
                changed = True
            rst = info.get("resetsAt") or info.get("resets_at")
            if rst is not None:
                c[f"{dst_prefix}_reset"] = rst
                changed = True
        if changed:
            c["note"] = None
            c["updated"] = time.time()
    if changed:
        save_usage_cache()

def _parse_agy_usage_text(raw_text: str):
    clean = ANSI_RE.sub("", raw_text)
    lines = [l.strip() for l in clean.splitlines() if l.strip()]
    parsed_5h_pct, parsed_5h_rst = None, None
    parsed_7d_pct, parsed_7d_rst = None, None
    gemini_pcts = []
    in_other_provider = False

    for line in lines:
        low = line.lower()
        if any(k in low for k in ("claude", "opus", "sonnet", "haiku", "gpt", "openai")):
            in_other_provider = True
            continue
        if any(k in low for k in ("gemini", "neon", "argon", "hydrogen", "google")):
            in_other_provider = False
        if in_other_provider:
            continue

        m_pct = re.search(r"(\d{1,3})\s*%", line)
        if not m_pct:
            continue
        val = max(0, min(100, int(m_pct.group(1))))
        used_pct = (100 - val) if any(k in low for k in ("left", "remain", "verbleib", "frei")) else val
        m_rst = re.search(r"(\d+d\s*\d+h|\d+h\s*\d+m|\d+m)", line, re.IGNORECASE)
        rst = m_rst.group(1) if m_rst else None
        gemini_pcts.append((used_pct, rst, line))

        if any(k in low for k in ("5h", "5-hour", "5 hour", "session", "5 stund")):
            parsed_5h_pct = used_pct if parsed_5h_pct is None else max(parsed_5h_pct, used_pct)
            if rst:
                parsed_5h_rst = rst
        elif any(k in low for k in ("7d", "7-day", "week", "woche")):
            parsed_7d_pct = used_pct if parsed_7d_pct is None else max(parsed_7d_pct, used_pct)
            if rst:
                parsed_7d_rst = rst

    if parsed_5h_pct is None and parsed_7d_pct is None and gemini_pcts:
        highest = max(gemini_pcts, key=lambda x: x[0])
        parsed_5h_pct, parsed_5h_rst = highest[0], highest[1]

    with LOCK:
        g = USAGE_LIMITS["gemini"]
        if parsed_5h_pct is not None:
            g["5h_pct"] = parsed_5h_pct
        if parsed_5h_rst is not None:
            g["5h_reset"] = parsed_5h_rst
        if parsed_7d_pct is not None:
            g["7d_pct"] = parsed_7d_pct
        if parsed_7d_rst is not None:
            g["7d_reset"] = parsed_7d_rst
        g["note"] = None if (parsed_5h_pct is not None or parsed_7d_pct is not None) else ((lines[-1][:40] + "...") if lines else "keine Ausgabe")
        g["updated"] = time.time()
    save_usage_cache()

def refresh_agy_usage():
    try:
        res = subprocess.run(
            ["agy", "-p", "/usage"], stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, encoding="utf-8", errors="replace", shell=True, timeout=15
        )
        out = res.stdout or ""
        Path(".agents/logs").mkdir(parents=True, exist_ok=True)
        Path(".agents/logs/agy_usage.log").write_text(out, encoding="utf-8")
        if out.strip():
            _parse_agy_usage_text(out)
    except Exception:
        pass

def refresh_agy_usage_async():
    threading.Thread(target=refresh_agy_usage, daemon=True).start()

def apply_profile(profile_name: str):
    global ACTIVE_PROFILE, WORKERS
    ACTIVE_PROFILE = profile_name
    prof = PROFILES[profile_name]
    WORKERS = {w_id: {**prof[w_id], "dir": WORKER_DIRS[w_id]} for w_id in WORKER_DIRS}
    with LOCK:
        for agent_id, cfg in prof.items():
            if agent_id in STATUS:
                STATUS[agent_id]["badge"] = cfg["badge"]

apply_profile("standard")
load_usage_cache()

def send_windows_notification(title: str, message: str):
    if sys.platform != "win32":
        return
    ps_script = r"""
$ErrorActionPreference = 'SilentlyContinue'
[Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, ContentType = WindowsRuntime] | Out-Null
[Windows.Data.Xml.Dom.XmlDocument, Windows.Data.Xml.Dom.XmlDocument, ContentType = WindowsRuntime] | Out-Null
$xml = New-Object Windows.Data.Xml.Dom.XmlDocument
$xml.LoadXml('<toast><visual><binding template="ToastText02"><text id="1"></text><text id="2"></text></binding></visual></toast>')
$nodes = $xml.GetElementsByTagName('text')
$nodes.Item(0).AppendChild($xml.CreateTextNode($env:TTOS_TOAST_TITLE)) | Out-Null
$nodes.Item(1).AppendChild($xml.CreateTextNode($env:TTOS_TOAST_MSG)) | Out-Null
$toast = [Windows.UI.Notifications.ToastNotification]::new($xml)
$appId = '{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\WindowsPowerShell\v1.0\powershell.exe'
[Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier($appId).Show($toast)
"""
    try:
        env = {**os.environ, "TTOS_TOAST_TITLE": title, "TTOS_TOAST_MSG": message}
        subprocess.run(
            ["powershell", "-NoProfile", "-WindowStyle", "Hidden", "-Command", ps_script],
            env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10
        )
    except Exception:
        pass

def update_status(agent_id: str, state: str, detail: str = None, add_edit: bool = False, tokens: int = None):
    now = time.time()
    with LOCK:
        info = STATUS[agent_id]
        if state in ("Läuft", "Retry 1/1"):
            if info["start"] is None:
                info["start"] = now
            info["end"] = None
            info["last_evt"] = now
        elif state in ("Fertig", "Fehler", "Überspr."):
            if info["start"] is not None and info["end"] is None:
                info["end"] = now
        info["state"] = state
        if add_edit:
            info["edits"] += 1
        if tokens is not None:
            info["tokens"] = max(info["tokens"], tokens)
        if detail:
            clean = detail.strip().replace("\n", " ")
            info["detail"] = (clean[:56] + "...") if len(clean) > 59 else clean

        active_total = sum(1 for v in STATUS.values() if v["state"] != "Überspr.")
        done_count = sum(1 for v in STATUS.values() if v["state"] == "Fertig")
        PROGRESS.update(PROG_TASK, total=max(active_total, 1), completed=done_count)

def fmt_tokens(tok: int) -> str:
    if tok <= 0:
        return "-"
    return f"{tok / 1000:.1f}k" if tok >= 1000 else str(tok)

def render_dashboard() -> Group:
    now = time.time()
    spin = SPINNER[int(now * 8) % len(SPINNER)]
    with LOCK:
        total_edits = sum(v["edits"] for v in STATUS.values())
        total_tokens = sum(v["tokens"] for v in STATUS.values())
        total_elapsed = int(now - PIPELINE_START)
        prof_color = "green" if ACTIVE_PROFILE == "fast" else ("red" if ACTIVE_PROFILE == "max" else "cyan")

        c = USAGE_LIMITS["claude"]
        g = USAGE_LIMITS["gemini"]
        c_fb = c.get("note") or "lade Claude..."
        g_fb = g.get("note") or "lade Gemini..."

        limits_block = (
            f"[bold white]Claude (CLI):[/bold white]  5h {_mini_bar(c['5h_pct'], c['5h_reset'], c_fb)}   |   "
            f"7d {_mini_bar(c['7d_pct'], c['7d_reset'], c_fb)}\n"
            f"[bold white]Gemini (agy):[/bold white]  5h {_mini_bar(g['5h_pct'], g['5h_reset'], g_fb)}   |   "
            f"7d {_mini_bar(g['7d_pct'], g['7d_reset'], 'n/a')}"
        )

        meta = (
            f"[bold white]Ziel:[/bold white] {CURRENT_GOAL[:85]}{'...' if len(CURRENT_GOAL) > 85 else ''}\n"
            f"[bold {prof_color}]Profil:[/bold {prof_color}] {ACTIVE_PROFILE.upper()}   |   "
            f"[bold white]Worker:[/bold white] {ACTIVE_FILTER}   |   "
            f"[bold green]Edits:[/bold green] {total_edits}   |   "
            f"[bold magenta]Tokens:[/bold magenta] {fmt_tokens(total_tokens)}   |   "
            f"[bold yellow]Zeit:[/bold yellow] {total_elapsed}s"
        )
        header = Panel(
            Group(meta, limits_block, PROGRESS),
            title="[bold cyan]TTOS_1-0 Multi-Agent Live-Monitor[/bold cyan]",
            border_style="cyan",
        )

        table = Table(expand=True)
        table.add_column("Agent / Phase", style="bold cyan", width=21)
        table.add_column("Modell / Effort", style="dim white", width=16)
        table.add_column("Status", width=12)
        table.add_column("Zeit", justify="right", width=8)
        table.add_column("Tokens", justify="right", style="magenta", width=7)
        table.add_column("Edits", justify="right", style="green", width=5)
        table.add_column("Aktuelle Aktivität (Live-Stream)", style="white")

        for agent_id, info in STATUS.items():
            st = info["state"]
            if st == "Läuft":
                status_cell = f"[yellow]{spin} Läuft[/yellow]"
            elif st == "Retry 1/1":
                status_cell = f"[dark_orange]{spin} Retry 1/1[/dark_orange]"
            elif st == "Fertig":
                status_cell = "[green]✔ Fertig[/green]"
            elif st == "Fehler":
                status_cell = "[red]✖ Fehler[/red]"
            elif st == "Überspr.":
                status_cell = "[dim yellow]– Überspr.[/dim yellow]"
            else:
                status_cell = "[dim]Wartet[/dim]"

            if info["start"] is None:
                elapsed = "-"
            elif info["end"] is not None:
                elapsed = f"{int(info['end'] - info['start'])}s"
            else:
                sec = int(now - info["start"])
                idle = now - (info["last_evt"] or info["start"])
                elapsed = f"[bold dark_orange]⚠ {sec}s[/bold dark_orange]" if idle >= STALL_SECONDS else f"{sec}s"

            edits_str = str(info["edits"]) if info["edits"] > 0 else "-"
            table.add_row(info["role"], info["badge"], status_cell, elapsed, fmt_tokens(info["tokens"]), edits_str, info["detail"])
            if agent_id in ("architect", "orchestrator", "shell_ui"):
                table.add_section()

    return Group(header, table)

# --- INTERAKTIVER PLAN- & FRAGEN-MODUS (NUR OPUS 5.5, READ-ONLY) ---
def call_architect_readonly(prompt: str, model: str, effort: str) -> str:
    Path(".agents/state").mkdir(parents=True, exist_ok=True)
    prompt_file = Path(".agents/state/prompt_interactive.txt")
    prompt_file.write_text(prompt, encoding="utf-8")
    short_trigger = f"Lies {prompt_file.as_posix()} und antworte direkt auf die darin stehende Anfrage."

    cmd = [
        "claude", "-p", short_trigger,
        "--dangerously-skip-permissions",
        "--allowedTools", "Read,Glob,Grep",
        "--output-format", "stream-json",
        "--verbose",
        "--model", model,
    ]
    if effort:
        cmd += ["--effort", effort]

    proc = subprocess.Popen(
        cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True, encoding="utf-8", errors="replace", shell=True, bufsize=1
    )

    raw_lines = []
    final_result = ""
    assistant_texts = []
    last_non_empty = ""

    try:
        with console.status(f"[cyan]Opus 5.5 ({effort or 'std'}) analysiert TTOS_1-0...[/cyan]", spinner="dots") as st:
            for line in proc.stdout:
                raw_lines.append(line)
                s = line.strip()
                if not s:
                    continue
                last_non_empty = s
                if s.startswith("{"):
                    try:
                        evt = json.loads(s)
                        etype = evt.get("type")
                        if etype == "rate_limit_event" or "rate_limit_info" in evt or "rate_limits" in evt:
                            parse_claude_rate_limit(evt)
                        elif etype == "system" and evt.get("subtype") == "thinking_tokens":
                            tok = evt.get("estimated_tokens", 0)
                            st.update(f"[cyan]Opus 5.5 denkt nach ({fmt_tokens(tok)} Tokens)...[/cyan]")
                        elif etype == "assistant":
                            for block in evt.get("message", {}).get("content", []):
                                btype = block.get("type")
                                if btype == "tool_use":
                                    tname = block.get("name", "Read")
                                    inp = block.get("input", {})
                                    target = inp.get("file_path") or inp.get("pattern") or ""
                                    st.update(f"[cyan]Opus 5.5: {tname} {target[:50]}[/cyan]")
                                elif btype == "text" and block.get("text"):
                                    assistant_texts.append(block["text"])
                        elif etype == "result":
                            final_result = evt.get("result", "")
                    except json.JSONDecodeError:
                        pass
    finally:
        proc.wait()
        try:
            prompt_file.unlink(missing_ok=True)
        except Exception:
            pass

    refresh_claude_usage_async()
    if proc.returncode != 0:
        raise RuntimeError(f"Opus 5.5 Fehler (Code {proc.returncode}): {last_non_empty}")
    return final_result.strip() or "\n".join(assistant_texts).strip() or "".join(raw_lines).strip()

def run_interactive_mode(initial_text: str, mode: str, profile: str):
    acfg = PROFILES[profile]["architect"]
    refresh_claude_usage_async(force=True)

    c = USAGE_LIMITS["claude"]
    c_line = f"Claude (CLI): 5h {_mini_bar(c['5h_pct'], c['5h_reset'], 'lade...')}  |  7d {_mini_bar(c['7d_pct'], c['7d_reset'], 'lade...')}"
    mode_title = "Plan- & Fragen-Modus" if mode == "plan" else "Fragen-Modus (Read-Only)"
    hint = (
        "Befehle: [bold green]go[/bold green] = Plan finalisieren & TTOS-Team + ISO starten  |  "
        "[bold yellow]save[/bold yellow] = nur Plan speichern  |  [bold red]q[/bold red] = beenden"
        if mode == "plan"
        else "Befehl: [bold red]q[/bold red] = beenden"
    )
    console.print(Panel(
        f"[bold white]Projekt:[/bold white] TTOS_1-0   |   [bold cyan]Modell:[/bold cyan] {acfg['badge']}   |   [dim]Nur Lese-Rechte[/dim]\n"
        f"{c_line}\n{hint}",
        title=f"[bold cyan]Opus 5.5 – {mode_title}[/bold cyan]",
        border_style="cyan",
    ))

    if not initial_text.strip():
        try:
            prompt_label = "Was möchtest du für TTOS_1-0 planen?" if mode == "plan" else "Was möchtest du zu TTOS_1-0 fragen?"
            initial_text = console.input(f"\n[bold green]Du[/bold green] ({prompt_label}): ").strip()
        except (KeyboardInterrupt, EOFError):
            return None
        if not initial_text or initial_text.lower() in ("q", "quit", "exit"):
            return None

    history = [("Nutzer", initial_text)]
    sys_prompt = PLAN_CHAT_SYS if mode == "plan" else ASK_CHAT_SYS

    while True:
        transcript = "\n\n".join(f"### {role}:\n{msg}" for role, msg in history)
        full_prompt = f"{sys_prompt}\n\nBisheriger Verlauf:\n{transcript}\n\nAntworte jetzt auf die letzte Nachricht des Nutzers."

        try:
            reply = call_architect_readonly(full_prompt, acfg["model"], acfg["effort"])
        except Exception as exc:
            console.print(f"[bold red][!] Fehler:[/bold red] {exc}")
            return None

        history.append(("Opus 5.5", reply))
        console.print()
        console.print(Panel(
            Markdown(reply),
            title=f"[bold cyan]Opus 5.5 ({acfg['effort']})[/bold cyan]",
            border_style="cyan",
        ))

        try:
            if mode == "plan":
                user_msg = console.input("\n[bold green]Du[/bold green] [dim](Antwort / 'go' / 'save' / 'q')[/dim]: ").strip()
            else:
                user_msg = console.input("\n[bold green]Du[/bold green] [dim](Rückfrage / 'q')[/dim]: ").strip()
        except (KeyboardInterrupt, EOFError):
            console.print("\n[dim]Beendet.[/dim]")
            return None

        if not user_msg:
            continue
        low = user_msg.lower()
        if low in ("q", "quit", "exit"):
            console.print("[dim]Modus beendet (keine Dateien geändert).[/dim]")
            return None

        if mode == "plan" and low in ("go", "start", "save"):
            arch_base = Path(".agents/prompts/architect.md").read_text(encoding="utf-8-sig", errors="replace") if Path(".agents/prompts/architect.md").exists() else ""
            transcript = "\n\n".join(f"### {role}:\n{msg}" for role, msg in history)
            final_prompt = (
                f"{arch_base}\n\n"
                f"Fasse den gesamten abgestimmten Dialog zu einer vollstaendigen, direkt umsetzbaren Architektur-Spezifikation (Markdown) fuer TTOS_1-0 zusammen:\n\n{transcript}"
            )
            console.print("\n[cyan]Erstelle finale Architektur-Spezifikation...[/cyan]")
            spec_out = call_architect_readonly(final_prompt, acfg["model"], acfg["effort"])
            Path(".agents/state").mkdir(parents=True, exist_ok=True)
            spec_path = Path(".agents/state/architecture_spec.md")
            spec_path.write_text(spec_out, encoding="utf-8")
            Path(".agents/state/tasks.json").unlink(missing_ok=True)

            if low == "save":
                console.print(f"[bold green][+] Plan gespeichert unter:[/bold green] {spec_path}")
                console.print("[dim]Später starten mit: python agent_pipeline.py --resume[/dim]")
                return None
            return (initial_text, spec_out)

        history.append(("Nutzer", user_msg))

def call_agent_stream(agent_id: str, cli: str, prompt: str, log_path: Path, model: str = None, effort: str = None, active_state: str = "Läuft") -> str:
    update_status(agent_id, active_state, f"Starte ({model or 'default'} / {effort or 'std'})...")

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
                    if etype == "rate_limit_event" or "rate_limit_info" in evt or "rate_limits" in evt:
                        parse_claude_rate_limit(evt)
                    elif etype == "system" and evt.get("subtype") == "thinking_tokens":
                        tok = evt.get("estimated_tokens", 0)
                        update_status(agent_id, active_state, "Denkt nach (Reasoning)...", tokens=tok)
                    elif etype == "assistant":
                        for block in evt.get("message", {}).get("content", []):
                            btype = block.get("type")
                            if btype == "thinking":
                                update_status(agent_id, active_state, "Denkt nach (Reasoning)...")
                            elif btype == "tool_use":
                                tname = block.get("name", "Tool")
                                inp = block.get("input", {})
                                tpath = inp.get("file_path") or inp.get("command", "")
                                is_edit = tname in ("Write", "Edit", "MultiEdit")
                                update_status(agent_id, active_state, f"Tool: {tname} {tpath}", add_edit=is_edit)
                            elif btype == "text" and block.get("text"):
                                assistant_texts.append(block["text"])
                                update_status(agent_id, active_state, block["text"])
                    elif etype == "result":
                        final_result = evt.get("result", "")
                except json.JSONDecodeError:
                    update_status(agent_id, active_state, s)
            else:
                is_agy_edit = any(k in s.lower() for k in ("wrote ", "created ", "edited ", "updated "))
                update_status(agent_id, active_state, s, add_edit=is_agy_edit)

    proc.wait()
    if cli == "claude":
        refresh_claude_usage_async()
    else:
        refresh_agy_usage_async()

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
    log_path = Path(f".agents/logs/worker_{worker_id}.log")

    for attempt in range(2):
        state_label = "Läuft" if attempt == 0 else "Retry 1/1"
        try:
            call_agent_stream(
                worker_id, cfg["cli"], prompt, log_path,
                model=cfg["model"], effort=cfg["effort"], active_state=state_label
            )
            return
        except RuntimeError:
            if attempt == 0:
                update_status(worker_id, "Retry 1/1", "Fehlgeschlagen – starte automatischen Retry in 3s...")
                time.sleep(3)
            else:
                raise

def run_build_iso() -> bool:
    log_path = Path(".agents/logs/build.log")
    update_status("build_iso", "Läuft", "Starte wsl make...")

    proc = subprocess.Popen(
        ["wsl", "make"], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True, encoding="utf-8", errors="replace", shell=True, bufsize=1
    )

    last_line = ""
    with log_path.open("w", encoding="utf-8") as lf:
        for line in proc.stdout:
            lf.write(line)
            lf.flush()
            s = line.strip()
            if s:
                last_line = s
                update_status("build_iso", "Läuft", s)

    proc.wait()
    iso_path = Path("ttos-1.0.iso")
    if proc.returncode == 0 and iso_path.exists():
        size_mb = iso_path.stat().st_size / (1024 * 1024)
        update_status("build_iso", "Fertig", f"ttos-1.0.iso gebaut ({size_mb:.2f} MB)")
        return True
    else:
        err = last_line or f"Exit-Code {proc.returncode}"
        update_status("build_iso", "Fehler", f"Build fehlgeschlagen: {err}")
        return False

def extract_json(text: str) -> dict:
    match = re.search(r"\{[\s\S]*\}", text)
    if not match:
        raise ValueError(f"Kein JSON im Orchestrator-Output gefunden:\n{text}")
    return json.loads(match.group(0))

def main(feature_request: str, resume: bool = False, selected_workers: list = None, profile: str = "standard", notify: bool = True, precomputed_spec: str = None):
    global CURRENT_GOAL, PIPELINE_START, ACTIVE_FILTER
    CURRENT_GOAL = feature_request
    PIPELINE_START = time.time()
    apply_profile(profile)

    allowed_workers = selected_workers if selected_workers else list(WORKERS.keys())
    ACTIVE_FILTER = ", ".join(allowed_workers) if selected_workers else "alle (5)"

    Path(".agents/logs").mkdir(parents=True, exist_ok=True)
    Path(".agents/state").mkdir(parents=True, exist_ok=True)
    refresh_claude_usage_async(force=True)
    refresh_agy_usage_async()

    for w_id in WORKERS:
        if w_id not in allowed_workers:
            update_status(w_id, "Überspr.", "Ausgeschlossen per --only")

    worker_errors = []
    build_ok = False
    fatal_error = None
    prof_cfg = PROFILES[profile]

    with Live(render_dashboard(), refresh_per_second=8, console=console) as live:
        stop_event = threading.Event()
        def keep_updating():
            while not stop_event.is_set():
                live.update(render_dashboard())
                time.sleep(0.125)

        def poll_usage_loop():
            last_agy = time.time()
            while not stop_event.wait(15):
                if time.time() - last_agy >= 60:
                    last_agy = time.time()
                    refresh_agy_usage()
                refresh_claude_usage()

        threading.Thread(target=keep_updating, daemon=True).start()
        threading.Thread(target=poll_usage_loop, daemon=True).start()

        try:
            spec_path = Path(".agents/state/architecture_spec.md")
            tasks_path = Path(".agents/state/tasks.json")

            # 1. System-Architekt
            if precomputed_spec:
                spec_out = precomputed_spec
                update_status("architect", "Fertig", "Aus Plan-Modus übernommen")
            elif resume and spec_path.exists() and spec_path.stat().st_size > 0:
                spec_out = spec_path.read_text(encoding="utf-8")
                update_status("architect", "Fertig", "Aus Zwischenspeicher geladen (--resume)")
            else:
                arch_prompt = (
                    f"{Path('.agents/prompts/architect.md').read_text(encoding='utf-8-sig', errors='replace')}\n"
                    f"Gib die komplette Architektur-Spezifikation direkt als Markdown aus.\n"
                    f"Aufgabe: {feature_request}"
                )
                acfg = prof_cfg["architect"]
                spec_out = call_agent_stream(
                    "architect", acfg["cli"], arch_prompt, Path(".agents/logs/architect.log"),
                    model=acfg["model"], effort=acfg["effort"]
                )
                spec_path.write_text(spec_out, encoding="utf-8")

            # 2. Orchestrator
            if not precomputed_spec and resume and tasks_path.exists() and tasks_path.stat().st_size > 0:
                tasks = json.loads(tasks_path.read_text(encoding="utf-8"))
                update_status("orchestrator", "Fertig", "Aufgaben aus Zwischenspeicher geladen (--resume)")
            else:
                orch_prompt = f"{Path('.agents/prompts/orchestrator.md').read_text(encoding='utf-8-sig', errors='replace')}\n\nZiel: {feature_request}\n\nArchitektur-Spezifikation:\n{spec_out}"
                ocfg = prof_cfg["orchestrator"]
                orch_out = call_agent_stream(
                    "orchestrator", ocfg["cli"], orch_prompt, Path(".agents/logs/orchestrator.log"),
                    model=ocfg["model"], effort=ocfg["effort"]
                )
                tasks = extract_json(orch_out)
                tasks_path.write_text(json.dumps(tasks, indent=2, ensure_ascii=False), encoding="utf-8")

            # 3. Ausgewaehlte Worker parallel (mit 1x Auto-Retry)
            run_list = []
            for w_id in allowed_workers:
                t_text = (tasks.get(w_id) or "").strip()
                if t_text:
                    run_list.append((w_id, t_text))
                else:
                    update_status(w_id, "Überspr.", "Keine Aufgabe in tasks.json")

            with concurrent.futures.ThreadPoolExecutor(max_workers=max(len(run_list), 1)) as executor:
                future_map = {
                    executor.submit(run_worker, w_id, task_text): w_id
                    for w_id, task_text in run_list
                }
                for f in concurrent.futures.as_completed(future_map):
                    w_id = future_map[f]
                    try:
                        f.result()
                    except Exception as exc:
                        worker_errors.append((w_id, str(exc)))

            # 4. Build & ISO (WSL)
            if not worker_errors:
                build_ok = run_build_iso()
            else:
                update_status("build_iso", "Überspr.", f"{len(worker_errors)} Worker mit Fehler – Build übersprungen")
        except Exception as exc:
            fatal_error = str(exc)
        finally:
            stop_event.set()
            live.update(render_dashboard())

    elapsed_total = int(time.time() - PIPELINE_START)
    if fatal_error:
        console.print(f"\n[bold red][!] Pipeline abgebrochen:[/bold red] {fatal_error}")
        if notify:
            send_windows_notification("TTOS_1-0 Pipeline Fehler", f"Abbruch nach {elapsed_total}s: {fatal_error[:100]}")
        sys.exit(1)
    elif worker_errors:
        console.print("\n[bold red][!] Worker-Fehler aufgetreten:[/bold red]")
        for w_id, msg in worker_errors:
            console.print(f"  • [red]{w_id}[/red]: {msg}")
        if notify:
            names = ", ".join(w for w, _ in worker_errors)
            send_windows_notification("TTOS_1-0 Worker-Fehler", f"Fehlgeschlagen ({elapsed_total}s): {names}")
    elif build_ok:
        console.print("\n[bold green][+] Fertig! Neue ttos-1.0.iso erfolgreich gebaut. Logs: .agents/logs/[/bold green]")
        if notify:
            send_windows_notification("TTOS_1-0 Fertig", f"Alle Schritte erfolgreich ({elapsed_total}s) – ttos-1.0.iso gebaut.")
    else:
        console.print("\n[bold yellow][!] Worker fertig, aber wsl make fehlgeschlagen. Siehe .agents/logs/build.log[/bold yellow]")
        if notify:
            send_windows_notification("TTOS_1-0 Build fehlgeschlagen", f"Worker fertig ({elapsed_total}s), aber wsl make meldet Fehler.")

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="TTOS_1-0 Multi-Agent Pipeline")
    parser.add_argument("task", nargs="?", default="", help="Ziel / Frage fuer TTOS_1-0")
    mgroup = parser.add_mutually_exclusive_group()
    mgroup.add_argument("--plan", action="store_true", help="Interaktiver Plan- & Fragen-Modus mit Opus 5.5 (Read-Only, mit 'go' startbar)")
    mgroup.add_argument("--ask", action="store_true", help="Reiner Fragen-Modus mit Opus 5.5 (Read-Only Chat)")
    parser.add_argument("--resume", action="store_true", help="Gespeicherte Spec & Tasks aus .agents/state/ wiederverwenden")
    parser.add_argument("--only", type=str, default="", help="Nur bestimmte Worker ausfuehren, z.B. --only wm,shell_ui")
    pgroup = parser.add_mutually_exclusive_group()
    pgroup.add_argument("--fast", action="store_true", help="Schnell-Profil (niedrigeres Effort, spart Kontingent)")
    pgroup.add_argument("--max", action="store_true", help="Max-Profil (maximales Effort fuer komplexe Aufgaben)")
    parser.add_argument("--no-notify", action="store_true", help="Windows-Desktop-Benachrichtigung deaktivieren")
    args = parser.parse_args()

    selected = None
    if args.only.strip():
        selected = [w.strip() for w in args.only.split(",") if w.strip()]
        invalid = [w for w in selected if w not in WORKER_DIRS]
        if invalid:
            console.print(f"[bold red]Unbekannte Worker in --only:[/bold red] {', '.join(invalid)}")
            console.print(f"Gültige Namen: {', '.join(WORKER_DIRS.keys())}")
            sys.exit(1)

    prof = "fast" if args.fast else ("max" if args.max else "standard")

    if args.ask:
        run_interactive_mode(args.task, mode="ask", profile=prof)
    elif args.plan:
        result = run_interactive_mode(args.task, mode="plan", profile=prof)
        if result:
            goal_text, agreed_spec = result
            main(goal_text, resume=False, selected_workers=selected, profile=prof, notify=not args.no_notify, precomputed_spec=agreed_spec)
    else:
        task_text = args.task.strip() or "Lies PLAN.md und implementiere vollstaendig Phase 5."
        main(task_text, resume=args.resume, selected_workers=selected, profile=prof, notify=not args.no_notify)
