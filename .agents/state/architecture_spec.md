# TTOS 1.0 – Architektur-Spezifikation (Interface-Vertrag)

**Revision 10 · Stand 2026-11-30 · Owner: System-Architekt · Gültig für Meilenstein M7c „Ring-3-Apps“ (nach M7a, M6b, M7b; vor M7d)**

> Verbindlich für Orchestrator und alle Worker. Rangfolge bei Widersprüchen:
> (1) diese Spec → (2) FROZEN-Header (§12.1) → (3) Archiv Rev 9 (`.agents/state/architecture_spec_rev9.md`) → (4) Rev 8 (`…_rev8.md`) → (5) Rev 7 (`…_rev7.md`) → (6) Rev 6 (`…_rev6.md`) → (7) Rev 5 (`…_rev5.md`) → (8) `docs/*.md` → (9) `PLAN.md`.
> Rev 10 ersetzt Rev 9. **Alle Verträge aus Rev 5 bis Rev 9 gelten weiter**, soweit Rev 10 sie nicht ausdrücklich ändert (Liste: §14, A128 ff.). Der Stand im Arbeitsverzeichnis (M7a + M6b + M7b, abgenommen, **noch nicht committet**) ist der Ist-Stand und darf nicht regressieren.
> Steht bei einem Abschnitt nur „unverändert (Rev 9 §x)“, gilt er **wörtlich** wie im Archiv Rev 9. Verweist Rev 9 dort auf „Rev 8 §x“ … „Rev 5 §x“, gilt das jeweilige Archiv.
> Die Abschnittsnummern §4.3, §4.4, §4.6, §5.4, §5.6, §6, §6.4, §7, §7.6, §8.4 und §10 werden von FROZEN-Headern zitiert und bleiben stabil. **Neue Abschnitte in Rev 10:** §4.15, §4.16, §6.15, §6.16, §7.26–§7.32, §10.12.
> Die Vorschau „M7c Ring-3-Apps“ (Rev 9 §13.7) ist für eine Welle zu groß und wird geteilt (§0.2). **Diese Welle setzt M7c um** (TT-Code, TT-AI, TT-Settings). M7d (TT-Sec, TT-Term) bleibt Vorschau (§13.7) und wird **nicht** implementiert.
> Die `tasks.json` aus der M7b-Welle ist **veraltet**. Der Orchestrator ersetzt sie nach §0.3.

---

## 0. Lagebild & Auftrag

### 0.1 Ist-Stand (am 30.11.2026 im Arbeitsverzeichnis geprüft)

| Bereich | Stand |
|---|---|
| M7a (Rev 7), M6b (Rev 8), M7b (Rev 9) | implementiert und **abgenommen**: `python scripts/build_iso.py --test` (Lauf A 27 Marker/74 Zeilen, Lauf B 23/25), `--test --stealth`, `--release` (`RELEASE.txt spec=9`). **Nicht committet** (letzter Commit `eecf10c` = M6). |
| Normative Klarstellungen | `cr_kernel_core.md`, `cr_sched_abi.md`, `cr_shell_ui.md`, `cr_rust_drivers.md` einschließlich der **M7b-Handfixes** (A128). |
| Syscalls | 0–63, `TTOS_SYS_COUNT` = 64. `KILL` auf fremde Prozesse braucht **nur** `sys_admin` (nicht zusätzlich `proc`). `NET_KILLSWITCH` (43) aus Ring 3 nur „an“ (Cap `net`). `sys_win_create` akzeptiert `TTOS_WIN_F_RESIZABLE`. |
| Caps | Bit 0–12, `ALL_DEFINED = 0x1FFF`. `TTSB_SYSTEM_GRANT = 0x66f`. |
| Apps | Ring 3: `/bin/tt_monitor.elf` (Grant `0x442`), `/bin/tt_files.elf` (`0x66e`). Ring 0 (`kernel/apps/**`): TT-Term (2865 Zeilen), TT-Sec (2775), TT-Settings (1674), TT-AI (1208), TT-Code (795), Launcher, Registry, `common/{util.hpp,queues.cpp}`. Querverbindungen zwischen Apps laufen über interne Warteschlangen in `queues.cpp` (`enqueue_term_command`, `enqueue_ai_query`, `enqueue_ai_handoff`, `enqueue_sec_scan`, `enqueue_settings_tab`). |
| Ring-3-Statuszeilen | Ohne Cap `console` liefert `WRITE` auf fd 1/2 `PERM`. Ring-3-Apps schreiben Statuszeilen mit `ttos_log()`; im Serial-Log erscheint `[TTOS][USER] [pid N] [tt_<app>] …`. Die Harness prüft Teilstrings. |
| TT-UI | Label, Button, Input, Checkbox, Textbox, Progress, Canvas, Liste, Tabs, Scroll, Menü-Knopf, Popup-Menü, Datei-/Bestätigungs-/Eingabedialog, Auswahl, Resize, Rad. **Kein** mehrzeiliger Editor. `ttui_pump` wartet über `NET_POLL` nur auf Fenster. |
| Python/JS `tt_ui` | nur die Widgets aus Rev 7 (Label … Canvas). JS `Window.run()` bedient Timer und Jobs, aber **nicht** die Event-Quellen aus `qjs_port.h` (Hinweis `cr_sched_abi.md` M7b). |
| Test | Selftest 1–48. Lauf A 540 s, Lauf B 260 s. QEMU-Monitor mit Tastatur-Skript (Auslöser A: 2× `net_raw`-Popup, `[kbd] ready`; B: 2× Tresor-Popup). |
| Umgebung | Windows nativ, LLVM unter `C:\Program Files\LLVM\bin`, QEMU (TCG, **ohne KVM**), Rust nightly. **Kein WSL**. **Keine Host-C-Toolchain** (nur Gast-Tests oder Python-Prüfungen). Trend Micro blockiert selbst gebaute Programme, die in `Documents` schreiben oder aus `%TEMP%` starten. Cargo-Target unter `%LOCALAPPDATA%\TTOS_1-0\rust-target`. |

### 0.2 Aufteilung von M7c und Ziel dieser Welle

Die Vorschau Rev 9 §13.7 umfasst fünf App-Umzüge (~9 300 Zeilen Ring-0-C++), einen Editor in TT-UI, fünf neue Syscall-Familien und Python/JS-Bindings. Das ist für eine Welle zu groß. Teilung:

- **M7c (diese Welle) „Ring-3-Apps I“:** **TT-Code**, **TT-AI**, **TT-Settings** als Prozesse, dazu `TTUI_EDITOR`, TT-UI-Watches (`NET_POLL` für KI-Streams), **`SYS_CONFIG`** (Nr. 64), **`NET_ADMIN`** (Nr. 65), App-Übergaben (**Handoffs**, `DESKTOP` op 9–11), Passwort-Popups zum Ändern von TTFS- und Tresor-Passwort, Python/JS-`tt_ui` mit Listen, Tabs, Menüs, Dialogen und Editor, JS `Window.run()` mit Event-Quellen.
- **M7d (Folgewelle) „Ring-3-Apps II“:** **TT-Sec** und zuletzt **TT-Term** mit `CONSOLE_*`, `CRYPTO_HASH`, `NET_POLL` `kind CONSOLE` (§13.7). Bis dahin laufen TT-Sec und TT-Term **unverändert in Ring 0** (nur die Handoff-Empfänger aus §7.27 kommen dazu).

Nach M7c gilt:

- **Ring-3-Apps:** `/bin/tt_code.elf`, `/bin/tt_ai.elf`, `/bin/tt_settings.elf` (C11 + TT-UI, `system=1`). Die Ring-0-Quellen `kernel/apps/{code,ai,settings}/**` und ihre Fabriken entfallen (§7.2).
- **`TTUI_EDITOR`:** mehrzeiliger Editor mit Auswahl, Zeilennummern, eingebauten Hervorhebern (Python, JS/TS, C/C++, Rust, TTSH) und Highlighting-Callback, bis 48 KiB (§7.26).
- **TT-UI-Watches:** `ttui_watch` hängt Sockets und KI-Streams an den `NET_POLL` von `ttui_pump` (§7.26). TT-AI streamt so über `AI_STREAM` (46) und `NET_POLL` `kind AI`.
- **`SYS_CONFIG`** (64): Konfiguration lesen (`sysinfo`), Theme, Tastaturlayout, IPv4, KI-Route, TTFS sperren (`sys_admin`), TTFS- und Tresor-Passwort ändern über ein Kernel-Popup (§4.15).
- **`NET_ADMIN`** (65, `sys_admin`): Kill-Switch an/aus, Verbindung abbrechen, Rechte widerrufen, Caps fremder Prozesse lesen (§4.16).
- **Handoffs:** Apps übergeben einander Aufträge (TT-Term-Eingabezeile, TT-Sec-Scanformular, TT-Settings-Reiter, Frage/Antwort an TT-AI) über den Desktop, **nie** als ausgeführte Befehle (§7.27).
- **Python/JS `tt_ui`:** Listen, Tabs, Scrollbereiche, Menüs, Dialoge, Editor, Resize, Anker (§7.31). JS `Window.run()` bedient die Event-Quellen über `qjs_loop_step` (§7.32).
- **Automatischer Test:** Selftest 49–56, Hilfsprogramm `admintest`, Tastatur-Skript für `sys_admin`-Popups, Passwort-Popups, TT-Code-Eingabe/Speichern/Run, KI-Stream von TT-AI gegen die LLM-Referenz (§11).

Abnahme (§11): `python scripts/build_iso.py --test` (Lauf A + B), `--test --stealth` und `--release` bestehen.

**Entscheidungen:**

| Punkt | Entscheidung | Begründung |
|---|---|---|
| Teilung | M7c = Code, AI, Settings (+ Editor, `SYS_CONFIG`, `NET_ADMIN`, Handoffs, Bindings); M7d = Sec, Term (+ `CONSOLE_*`, `CRYPTO_HASH`) | Reihenfolge des Auftrags. Jede Hälfte ist für sich testbar. TT-Term zuletzt, weil der Konsolen-Host die größte Kernel-Änderung ist. |
| `NET_ADMIN` schon in M7c | ja, vollständig (4 Operationen) | TT-Settings braucht „Kill-Switch aus“. Die übrigen Operationen sind kleine Hüllen um vorhandene Rust-Funktionen und sofort testbar. |
| Syscall-Form | `SYS_CONFIG(op, arg, buf, len)` und `NET_ADMIN(op, arg, buf, len)` wie `DESKTOP` | eine Nummer pro Familie, erweiterbar ohne neue Nummern. |
| Caps von `SYS_CONFIG` | Lesen `sysinfo`, Ändern `sys_admin` (Popup, pro Prozess einmal). **Ausnahme Passwörter:** TTFS-Passwort braucht `sys_admin` **deklariert**, Tresor-Passwort `vault` **deklariert**; kein zusätzliches Cap-Popup | Das Passwort-Popup verlangt das alte Passwort und ist die stärkere Bestätigung. Zwei Popups hintereinander wären Lärm. |
| Theme/TTFS-Sperre aus Syscalls | über die Desktop-Warteschlange (E20) | Wie E17: Syscalls rufen keinen Desktop- oder App-Code. |
| Passwort-Änderung | neue Modi 4/5 des Tresor-Popups (wm), Prüfung in pid 0 (E21) | Passwörter berühren nie Ring 3. Gleiches Muster wie Rev 9 §6.14. |
| Handoffs | ein Struct (4448 Byte), feste Tabelle „Ziel-App × Art“, Ziele in Ring 0 über `apps::app_handoff`, Ziele in Ring 3 über eine Ablage pro Prozess + `TTOS_EV_HANDOFF` | ersetzt die Ring-0-internen Warteschlangen, funktioniert unabhängig davon, ob das Ziel schon in Ring 3 läuft (M7d ändert nichts an der Tabelle). |
| Handoffs führen nichts aus | TT-Term bekommt die Zeile ins Eingabefeld, TT-Sec das Scanformular, beides ohne Start | TT-Term/TT-Sec laufen in M7c noch mit Kernel-Rechten. Eine Ring-3-App darf darüber keine Rechte gewinnen. |
| `.ttsh` aus Ring-3-Aufträgen | wird nicht direkt ausgeführt, sondern als `run <pfad>` in die TT-Term-Eingabezeile gelegt | schließt die Lücke, dass `DESKTOP LAUNCH("term", x.ttsh)` aus Ring 3 ein Skript mit pid-0-Rechten startet. |
| KI-Stream in C-Apps | `ttui_watch` (Level-getriggert) in `ttui_pump` | eine Warteschleife für Fenster und Streams, kein Polling-Timer. |
| Editor-Highlighting | Token-Klassen pro Byte (`TTUI_HL_*`), Farben aus dem Theme | Callback ist theme-unabhängig und im Test prüfbar (`ttui_highlight_line`). |
| Test des KI-Streams in Ring 3 | Handoff `AI_QUERY` mit festen Parametern und Flag `LOG` → TT-AI loggt Länge und FNV-1a-32 der Antwort | deterministisch (Greedy, Seed 1), vergleichbar mit `llm_ref.py`, kein Antworttext im Log. |
| Test von TT-Code | Harness tippt in den Editor, `Ctrl+S`, `F5`; das Skript loggt über `ttos.log` | prüft Editor, UTF-8-Eingabe, Speichern in Ring 3 und Run-Integration end-to-end. |
| Verteilung der Apps | TT-Code + TT-AI → shell_ui, **TT-Settings → rust_drivers** | Lastverteilung. TT-Settings verwaltet fast nur TTFS, Tresor, Sandbox und Netz, die Domäne von rust_drivers. rust_drivers hat in M7c keine Rust-Änderungen. |
| Neue Crates, Änderungen an `kernel_rust.h` | **keine** | Alle nötigen Rust-Funktionen existieren (§8). |

**Nicht Teil von M7c** (siehe §13.7): Umzug von TT-Sec und TT-Term, `CONSOLE_*`, `CRYPTO_HASH`, `NET_POLL` `kind CONSOLE`, KI-Streams in Python/JS, Python-Promise-Sockets, Rückgängig (Undo) im Editor, mehrzeilige Kommentare/Strings im Highlighting, tote Tasten.

### 0.3 Regeln für den Orchestrator

1. Gib genau die 5 Schlüssel `kernel_core`, `sched_abi`, `rust_drivers`, `wm`, `shell_ui` aus. Jeder Schlüssel bekommt genau das Paket §13.1 bis §13.5.
2. Jeder Aufgabentext beginnt mit: *„Lies `.agents/state/architecture_spec.md` (Revision 10) vollständig, insbesondere §0.4, §12 und §13.0. Für Abschnitte mit dem Vermerk ‚unverändert (Rev 9 §x)‘ gilt `.agents/state/architecture_spec_rev9.md`, für dortige Verweise ‚Rev 8 §x‘ … ‚Rev 5 §x‘ die Archive `…_rev8.md` … `…_rev5.md`. Lies außerdem die Post-Pipeline-Fixes in `.agents/state/cr_*.md`. Setze Paket §13.n vollständig um. Keine Rückfragen.“* Danach folgen die Kernpunkte des Pakets, die Ownership-Liste aus §12.2 und die Symbol-Checkliste.
3. Erfinde keine neuen Schnittstellen und verschiebe keine Dateien zwischen Workern.

### 0.4 Regeln für alle Worker (verbindlich)

1. bis 7.: unverändert (Rev 7 §0.4 Nr. 1–7).
8. **Kein Regress:** Alle Funktionen, Marker und Prüfungen bis M7b (`[selftest] 1–48`, `[py] 1–17`, `[js] 1–19`, `[ts] 1–10`, `[pynet]`, `[jsnet] 1–6`, `[nettest]` einschließlich `poll`/`raw`, `JS_ASYNC_OK`, `[kbd]`, `[llm]`, `[llm-stream]`, `[ai-route]`, `[tt_monitor]`, `[tt_files]`, `mathtest`, `fpustress`, Host-Prüfungen, Referenzprüfung, Tastatur-Skript, Lauf B, Release-Smoke) funktionieren unverändert, außer den in §11.3 und §11.4 ausdrücklich geänderten Punkten (Ausführungsreihenfolge, Timeouts, Auslöser).
9. unverändert (Rev 7 §0.4 Nr. 9).
10. **Netzwerkzugriff:** Kein Worker braucht Internet. Neue Crates und Änderungen an `rust_modules/vendor/`, `Cargo.toml`, `Cargo.lock` sind verboten. `fetch_runtimes.py` wird nicht ausgeführt.
11. **Lehren bis M7b (normativ):** wie Rev 9 §0.4 Nr. 11 (Cargo-Target über `rust_target_dir()` unter `%LOCALAPPDATA%`, große Structs nie per Wert auf dem Stack – Rust und C –, `JS_NewTypedArray` mit 3 argv, MicroPython `time` nur `time/ticks_ms/ticks_diff/sleep/sleep_ms/localtime`, Sockets nie mit ungelesenen Daten schließen, Host-Programme nur unter `%LOCALAPPDATA%\TTOS_1-0\hosttest\<worker>`, keine Host-C-Toolchain, Kernel-Stack ≤ 2 KiB pro Frame, große Ring-3-Structs im Heap oder in `.bss`). **Neu aus den M7b-Handfixes:**
    - **Statuszeilen von Ring-3-Apps** (`[tt_<app>] ready`, `… FAIL …`, alle Pflichtzeilen) schreiben Apps **ohne** Cap `console` ausschließlich mit `ttos_log()`. `printf`/`WRITE` auf fd 1/2 ist dort verboten.
    - **Manifest, Grant-Maske, Marker:** Für jede neue App gilt die Tabelle §9.11 Nr. 5. Wer ein Manifest schreibt, rechnet `declared & TTSB_SYSTEM_GRANT` nach und vergleicht mit dem Marker in §11.3. Abweichungen sind ein Spec-Fehler und werden als CR gemeldet, nicht still „repariert“.
    - **Neue Flags/Operationen:** Wer einen FROZEN-Header um ein Flag oder eine Operation erweitert, prüft **alle** Stellen, die das Feld bisher als „muss 0 sein“ bzw. „unbekannt → INVAL“ behandeln (Lehre aus `sys_win_create`).
    - **Cap-Reihenfolge in Syscalls:** unbekannte `op` → `INVAL`, dann Argumentprüfung, dann Cap-Prüfung (Prompt). Ein ungültiger Aufruf öffnet nie ein Popup.
    - Handoff-Structs (4448 Byte) liegen im Kernel in `kmalloc`-Puffern (vor `kfree` nullen), in Ring 3 in `.bss` oder im Heap.

### 0.5 Hinweise zur Pipeline (für den Nutzer, nicht für Worker)

| ID | Befund | Empfehlung |
|---|---|---|
| P1 | `agent_pipeline.py` überschreibt diese Datei mit der End-Ausgabe des Architekten. Rev 9 liegt als `.agents/state/architecture_spec_rev9.md` im Archiv, Rev 8–5 ebenso. | Alle Archive nicht löschen, alle committen. |
| P4 | Die veraltete `tasks.json` wird nur ersetzt, wenn der Orchestrator durchläuft. | Bricht er ab, die Datei vor `--resume` löschen. |
| P5/P11 | Der Build-Schritt der Pipeline ruft `wsl make` auf und scheitert immer. | Ergebnis ignorieren, §11.1 manuell ausführen. |
| P6 | `build/`, `*.iso`, `__pycache__` sind teilweise eingecheckt. | `.gitignore` (Entscheidung des Nutzers). |
| P12 | Der Test öffnet Ports auf `127.0.0.1` (Echo, KI-Mock, QEMU-Monitor). | Windows-Firewall-Abfragen dürfen abgelehnt werden. |
| P13 | `--test` dauert länger (KI-Stream in TT-AI, Passwort-Popups, TT-Code-Run), erwartet 10–13 min unter TCG. | – |
| P14 | Trend Micro blockiert frisch gebaute Host-Programme in `Documents`/`%TEMP%`. | Regel §0.4.11. |
| **P15** | M7a, M6b und M7b sind **nicht committet**. Die Welle **löscht** `kernel/apps/code/**`, `kernel/apps/ai/**`, `kernel/apps/settings/**`. | Vor dem Start committen oder sichern (Entscheidung des Nutzers). |
| P17 | Während `--test` darf niemand Tasten in den Gast senden. | Test nicht parallel interaktiv bedienen. |
| **P18** | Lauf A (normal) ändert das TTFS-Passwort zweimal (`ttos` → `ttos-m7c` → `ttos`). Lauf B bootet dasselbe Image. | Scheitert Lauf A mitten in §11.4 Prüfung 52, ist auch Lauf B rot. Erst Lauf A reparieren. |

---

## 1. Systemüberblick & Schnittstellen-Matrix

```text
Ring 3   /bin/tt_code.elf  /bin/tt_ai.elf  /bin/tt_settings.elf  (C11 + TT-UI, system=1, M7c)
         /bin/tt_monitor.elf  /bin/tt_files.elf (M7b)   python/qjs tt_ui (Listen, Tabs, Menüs, Dialoge, Editor)
         admintest (49-56)  selftest  nettest  llm ...
            │ SYS_CONFIG (64), NET_ADMIN (65), DESKTOP LIST_APPS/HANDOFF/TAKE_HANDOFF, AI_STREAM + NET_POLL(AI)
         userspace/tt_ui (TTUI_EDITOR, ttui_watch, ttui_highlight_line) ─────────────────────────┐
         userspace/libttos (ttos_sys_config, ttos_net_admin, ttos_desk_handoff, …  §10.12) ──────┘
            │  int 0x80  (§4.4, §4.13, §4.15, §4.16)                               Userspace-ABI (§10)
════════════╪═════════════════════════════════════════════════════════════════════════════════════════
Ring 0      ▼
         kernel/syscall   sys_config.cpp (64, 65), sys_admin.cpp (DESKTOP 9-11)            (sched_abi)
         kernel/gui       Handoff-Ablage, Sitzungsaktionen, .ttsh-Regel, Passwort-Popups (wm)
         kernel/apps      Registry (code/ai/settings → program), Launcher (Spotlight → Handoff),
                          TT-Term, TT-Sec (Ring 0 bis M7d, Handoff-Empfänger)               (shell_ui)
            │  extern "C"  (§8, abi/kernel_rust.h, unverändert)
         rust_modules     unverändert (ttnet_set_killswitch, ttnet_conn_abort, ttsb_resolve,
                          ttfs_rust_change_password, ttfs_rust_vault_change_password, ttai_set_route …)
════════════════════════════════════════════════════════════════════════════════════════════════════════
Host     build_iso.py: neue Auslöser (sys_admin, Passwort-Popups, TT-Code, python fs_read),
                       Prüfung des TT-AI-Streams gegen llm_ref                         (kernel_core)
```

| Grenze | Mechanismus | Vertrag | Dateien |
|---|---|---|---|
| Kernel ↔ Ring 3 | `int 0x80`, C11-ABI-Header | §4.4–§4.16, §10 | `abi/{types,syscall,fs,proc,win,caps,net,ai,sys}.h`, `ttos.h` |
| Desktop ↔ Ring-3-App | `DESKTOP`, `TTOS_EV_OPEN_PATH`, **`TTOS_EV_HANDOFF`**, Registry-Feld `program` | §4.13, §6.13, §6.16, §7.21, §7.27 | `registry.hpp`, `wm.hpp`, `abi/sys.h`, `abi/win.h` |
| wm ↔ Ring-0-Apps (Handoff) | `apps::app_handoff` | §7.27 | `registry.hpp` |
| C++ ↔ Rust | `extern "C"` | §8 (unverändert) | `abi/kernel_rust.h` |
| QuickJS-Port intern | C-Funktionen | §7.25, §7.32 | `qjs_port.h` (+ `qjs_loop_step`) |
| TT-UI ↔ Programme | C-API | §7.24, §7.26 | `tt_ui.h` (erweitert) |
| Gast ↔ Test-Harness | Serial-Marker, slirp, QEMU-Monitor `sendkey` | §11 | `scripts/build_iso.py` |

---

## 2. Build- & Toolchain-Vertrag

### 2.1 Kanonischer Build, 2.2 Flags, 2.3 NASM-Subset

unverändert (Rev 9 §2.1–§2.3).

### 2.4 Userspace-Konvention

Wie Rev 9 §2.4. Neu (alle über die bestehende Schleife `userspace/apps/*`, mehrere `*.c` pro Verzeichnis erlaubt):

| Quelle | Ziel in `initrd.tar` |
|---|---|
| `userspace/apps/tt_code/*.c` + `app.manifest` | `bin/tt_code.elf`, `bin/tt_code.manifest` (§7.28) |
| `userspace/apps/tt_ai/*.c` + `app.manifest` | `bin/tt_ai.elf`, `bin/tt_ai.manifest` (§7.29) |
| `userspace/apps/tt_settings/*.c` + `app.manifest` | `bin/tt_settings.elf`, `bin/tt_settings.manifest` (§7.30) |
| `userspace/apps/admintest/*.c` + `app.manifest` | `bin/admintest.elf`, `bin/admintest.manifest` (§11.4) |
| `userspace/share/python/ui_ext_test.py`, `userspace/share/js/ui_ext_test.js` | gleiche Pfade unter `share/` (§11.4) |
| `userspace/share/python/examples/ui_liste.py`, `userspace/share/js/examples/ui_liste.js` | Beispiele (§7.31) |

Erwartet nach M7c: etwa 82 Initrd-Einträge (Grenze 256).

### 2.5 Selbstprüfung pro Worker (schreibt nichts nach `build/`)

Wie Rev 9 §2.5. Ring-3-Apps (auch `tt_settings` durch rust_drivers) werden nach `<TEMP>` übersetzt und gegen libttos + TT-UI + libm testgelinkt (wie `build_iso`). `<TEMP>` = `%LOCALAPPDATA%\TTOS_1-0\hosttest\<worker>\m7c`.

### 2.6–2.8, 2.10, 2.11

unverändert (Rev 9 §2.6–§2.8, §2.10, §2.11).

### 2.9 Release-Build (Owner kernel_core)

Wie Rev 9 §2.9, geändert: `RELEASE.txt` `spec=10`. **Pflicht in der Release-Initrd** (sonst `RuntimeError`): zusätzlich `bin/tt_code.{elf,manifest}`, `bin/tt_ai.{elf,manifest}`, `bin/tt_settings.{elf,manifest}`. **Zusätzlich ausgeschlossen:** `bin/admintest.{elf,manifest}`, `share/python/ui_ext_test.py`, `share/js/ui_ext_test.js`.

---

## 3. Boot-Vertrag

### 3.1–3.3, 3.5, 3.6

unverändert (Rev 9). Es gibt kein neues Cmdline-Token.

### 3.4 Boot-Reihenfolge in `kmain` (normativ)

Wie Rev 9 §3.4, geändert: Schritt 1 loggt **`TTOS_BUILD kind=<dev|release> version=1.0.0 spec=10`**.

---

## 4. CPU, Interrupts, Ausführungsmodell, Syscall-ABI

### 4.1 GDT/TSS, 4.2 IDT & ISR-Stub-Vertrag

unverändert (Rev 9 §4.1, §4.2).

### 4.3 Ausführungsmodell (normativ, zitiert von `proc.hpp` und `kernel_rust.h`)

E1–E19 wie Rev 9 §4.3. Neu:

- **E20 Sitzungsaktionen und Handoffs:** `SYS_CONFIG SET_THEME`, `SYS_CONFIG TTFS_LOCK` und `DESKTOP HANDOFF` rufen im Syscall-Kontext weder `Wm::set_dark`, `Vfs::lock`, `Wm::show_unlock_dialog` noch App-Code. Sie stellen Aufträge in die Desktop-Warteschlange (`Wm::queue_session`, `Wm::queue_handoff`). pid 0 führt sie in `tick_and_render` aus. `Keyboard::set_layout` (zwei Speicherzugriffe) darf direkt gerufen werden.
- **E21 Passwort-Änderung:** `Vfs::change_password` und `Vfs::vault_change_password` (PBKDF2) laufen nur im Tasten-Handler von pid 0 (Passwort-Popup §6.15), nie im Syscall-Kontext. Der wartende Syscall blockiert nach E7 und liest das Ergebnis über `Wm::prompt_state`.

### 4.4 Syscall-ABI (Grenze Kernel ↔ Ring 3, `abi/syscall.h` FROZEN, **erweitert in M7c**)

Konvention, Legende, Nr. 0–63 und FD-Regeln: unverändert (Rev 9 §4.4, mit `KILL` nach A128). **Neu belegt:**

| Nr | Syscall | Cap | Blockiert | Ergebnis / Fehler (Kurzform) |
|---|---|---|---|---|
| 64 | `SYS_CONFIG(op, arg, buf, len)` | je Operation (§4.15) | Prompt / Passwort-Popup | je Operation. `INVAL` (unbekannte `op`) |
| 65 | `NET_ADMIN(op, arg, buf, len)` | `SYS_ADMIN` (§4.16) | Prompt | je Operation. `INVAL` (unbekannte `op`) |

`TTOS_SYS_COUNT` = **66**. Nr. ≥ 66 → `NOSYS` (Belegung ab M7d, §13.7). `DESKTOP` (62) bekommt die Operationen 9–11 (§4.13).

### 4.5 Grenze Kernel ↔ User: Speicherzugriffe

Wie Rev 9 §4.5. Zusätzlich: `DESKTOP HANDOFF`/`TAKE_HANDOFF` kopieren das Struct (4448 Byte) in einem Stück über einen `kmalloc`-Puffer, der vor `kfree` genullt wird.

### 4.6–4.12, 4.14

unverändert (Rev 9 §4.6–§4.12, §4.14). `KILL` (17) nach A128.

### 4.13 `DESKTOP`: Semantik (Owner sched_abi; Ausführung wm)

Operationen 1–8 unverändert (Rev 9 §4.13). Dazu kommt die Regel aus §6.16 Nr. 3 (`.ttsh` aus Ring 3) für `LAUNCH` und `OPEN_PATH`. **Neu:**

| op | Cap | Ablauf |
|---|---|---|
| `TTOS_DESK_LIST_APPS` (9) | `SYSINFO` | `len` ≥ 64 und Vielfaches von 64, sonst `INVAL`. Für jede Registry-App in Dock-Reihenfolge (höchstens `len/64`) ein `ttos_app_entry_t`: `id`, `title` (gekürzt, NUL), `color` = `dock_color`, `flags`: `PROGRAM` bei `AppInfo.program ≠ nullptr`; `RUNNING` bei Ring-3-Apps, wenn `Wm::app_pid(id) ≠ 0`, bei Built-ins, wenn ein Fenster dieser App offen ist (`Wm::list_windows`, `app_id`). `pid` = `Wm::app_pid(id)`. Rückgabe Anzahl. |
| `TTOS_DESK_HANDOFF` (10) | `GUI` | `len` = 4448, sonst `INVAL`. Struct in einen `kmalloc`-Puffer kopieren (`FAULT`). Prüfungen in dieser Reihenfolge: `app_id` NUL-terminiert innerhalb 16 Byte, sonst `INVAL`. Keine Registry-App → `NOENT`. Paar (App, `kind`) nicht in Tabelle §7.27 → `INVAL`. `flags` nicht erlaubt für `kind` → `INVAL`. `text_len` 1…Grenze der Art, gültiges UTF-8 ohne NUL, Zusatzregeln der Art (§7.27), sonst `INVAL`. Danach setzt der Kernel `from_pid` = Aufrufer, nullt `text[text_len…]`, nullt `params` ohne `F_PARAMS` und `split` außer bei `AI_ANSWER`. `Wm::queue_handoff(pid, h)` → 0 oder `LIMIT`. |
| `TTOS_DESK_TAKE_HANDOFF` (11) | keine | `len` ≥ 4448, sonst `INVAL`. `Wm::take_handoff(pid, tmp)` → 1 (Struct kopiert, Ablage geleert) oder 0 (nichts wartet). |

### 4.15 `SYS_CONFIG`: Semantik (neu, normativ, Owner sched_abi; Popups und Sitzungsaktionen wm)

`int64 SYS_CONFIG(uint32 op, int64 arg, void* buf, size_t len)`, implementiert in `kernel/syscall/sys_config.cpp`. Konstanten und Typen: `abi/sys.h` (§10.12). Reihenfolge immer: `op` → Argumente → Cap (§0.4.11).

| op | Cap | Ablauf |
|---|---|---|
| `TTOS_CFG_GET` (1) | `SYSINFO` | `len` = 48, sonst `INVAL`. Füllt `ttos_sysconfig_t`: `dark` = `Wm::is_dark()`, `kbd_layout` = `Keyboard::layout()` (DE → 1, US → 2), `release` = `TTOS_RELEASE`, `stealth` = `Vfs::stats().stealth_mode`, `ttfs_unlocked` = `Vfs::is_unlocked()`, `acpi` = `power::acpi_available()`, `killswitch` = `ttnet_killswitch()`, `ai_route` = `ttai_route()`, `spec_rev` = 10, `ipcfg` = `ttnet_get_ipcfg` (layoutgleich, `static_assert`), `version` = `"1.0.0"`. |
| `TTOS_CFG_SET_THEME` (2) | `SYS_ADMIN` | `arg` ∈ {0, 1}, sonst `INVAL`. `Wm::queue_session(SESSION_THEME, arg)` → 0 / `LIMIT`. Log `TTOS_CONFIG theme=<light\|dark> by=<pid>`. |
| `TTOS_CFG_SET_KBD_LAYOUT` (3) | `SYS_ADMIN` | `arg` ∈ {`TTOS_KBD_DE` 1, `TTOS_KBD_US` 2}, sonst `INVAL`. `Keyboard::set_layout(…)`. Log `TTOS_CONFIG kbd=<de\|us> by=<pid>`. 0. |
| `TTOS_CFG_SET_IPCFG` (4) | `SYS_ADMIN` | `len` = 16, kopieren (`FAULT`). `mode` ∈ {1 DHCP, 2 STATIC}, `persist` ∈ {0, 1}. STATIC: `prefix_len` 1…30, `ip ≠ 0.0.0.0`. Sonst `INVAL`. `source` = `TTNET_IPCFG_SRC_USER`. `ttnet_set_ipcfg` → Ergebnis durchreichen (`NETDOWN` ohne NIC, `INVAL`). Log `TTOS_CONFIG ipcfg mode=<dhcp\|static> persist=<0\|1> by=<pid>` (keine Adressen). |
| `TTOS_CFG_SET_AI_ROUTE` (5) | `SYS_ADMIN` | `route = arg & 0xFF` ∈ {1 LOCAL, 2 HOST}, `arg & ~0x1FF` = 0, sonst `INVAL`. `ttai_set_route(route, arg & TTOS_CFG_PERSIST)` → Ergebnis. Log `TTOS_CONFIG ai_route=<local\|host> persist=<0\|1> by=<pid>`. |
| `TTOS_CFG_AI_MODELS` (6) | `SYSINFO` | `len` ≥ 32 und Vielfaches von 32, sonst `INVAL`. Verzeichnisse unter `/models` (Kernel-Zugriff) mit `model.bin`, alphabetisch ohne Groß-/Kleinschreibung, höchstens 16 bzw. `len/32`. `flags`: `DEFAULT` nach der Regel von Rev 8 §7.18 (`/models/default`, sonst das erste), `LOADED` wenn `ttos_ai_info.local_model` gleich dem Namen. `size_kib` = Größe von `model.bin` / 1024, aufgerundet. Rückgabe Anzahl. sched_abi nutzt `ModelStore` (M6b). |
| `TTOS_CFG_TTFS_LOCK` (7) | `SYS_ADMIN` | Stealth → `PERM`. Bereits gesperrt → 0. Sonst `Wm::queue_session(SESSION_TTFS_LOCK, 0)` → 0 / `LIMIT`. Log `TTOS_TTFS_LOCK by=<pid>`. |
| `TTOS_CFG_TTFS_PASSWORD` (8) | `ttsb_check(SYS_ADMIN) ≠ DENY` (sonst `PERM`, kein Popup) | Stealth → `PERM`. TTFS gesperrt → `LOCKED`. Passwort-Popup Modus `TTFS_CHANGE` (5) über `Wm::vault_prompt_open` (`LIMIT` → warten wie beim Prompt, E7). Ergebnis 1 → 0 und Log `TTOS_CONFIG ttfs_password by=<pid>`, 2 → `PERM`. |
| `TTOS_CFG_VAULT_PASSWORD` (9) | `ttsb_check(VAULT) ≠ DENY` (sonst `PERM`, kein Popup) | TTFS gesperrt → `LOCKED`. Kein Tresor → `NOENT`. Passwort-Popup Modus `VAULT_CHANGE` (4). Ergebnis 1 → 0 und Log `TTOS_CONFIG vault_password by=<pid>`, 2 → `PERM`. Der Sperrzustand des Tresors bleibt unverändert. |

- Theme, Tastaturlayout und IPv4 (`persist=0`) gelten bis zum Neustart (wie bisher in TT-Settings). Gespeichert werden nur IPv4 und KI-Route mit `persist`/`TTOS_CFG_PERSIST` (bestehendes `sandbox.db`-Verhalten).
- Passwörter erscheinen nie im Log, auch nicht ihre Länge.

### 4.16 `NET_ADMIN`: Semantik (neu, normativ, Owner sched_abi)

`int64 NET_ADMIN(uint32 op, int64 arg, void* buf, size_t len)`, ebenfalls in `sys_config.cpp`. Alle Operationen verlangen `SYS_ADMIN` über den Prompt-Fluss (Popup in `DANGER`, nie speicherbar), nach Prüfung von `op` und Argumenten.

| op | Ablauf |
|---|---|
| `TTOS_NETADM_KILLSWITCH` (1) | `arg` ∈ {0, 1}, sonst `INVAL`. `ttnet_set_killswitch(arg, pid)` (net_sec loggt `TTOS_NET_KILLSWITCH on=<0\|1> by=<pid>`). 0. |
| `TTOS_NETADM_CONN_ABORT` (2) | `arg` 1…0xFFFFFFFF (Verbindungs-id aus `NET_CONNS`), sonst `INVAL`. `ttnet_conn_abort(id)` → 0 / `NOENT`. Log `TTOS_NET_ABORT conn=<id> by=<pid>` bei Erfolg. |
| `TTOS_NETADM_REVOKE` (3) | `arg` = pid, `len` = 8, `buf` = `uint64` Cap-Maske (`FAULT`). Maske 0 oder `& ~TTOS_CAP_ALL_DEFINED` → `INVAL`. pid 0 → `PERM`, unbekannt → `SRCH`. `r = maske & ttsb_granted(pid)`. Für jedes Bit in `r`: `ttsb_resolve(pid, bit, false)` (gilt für die Lebensdauer des Prozesses, kein neues Popup). Log `TTOS_SB_REVOKE pid=<n> caps=0x<hex von r> by=<pid>`. Rückgabe 0 (auch bei `r = 0`). Der eigene Prozess ist erlaubt. |
| `TTOS_NETADM_PROC_CAPS` (4) | `arg` = pid, `len` = 32, sonst `INVAL`. pid 0 → `PERM`, unbekannt → `SRCH`. `ttos_proc_caps_t`: `declared = ttsb_declared`, `granted = ttsb_granted`, `denied` = Bits `b` aus `declared` mit `ttsb_check(pid, b) == DENY`. 0. |

---

## 5. Speicher, Initrd, VFS, TTFS, Treiber

unverändert (Rev 9 §5). `Vfs::change_password` und `Vfs::vault_change_password` werden in M7c nur noch vom Passwort-Popup (wm, pid 0) gerufen.

---

## 6. Window-Server & TT-UI (Owner wm)

### 6.1–6.12

unverändert (Rev 9 §6.1–§6.12).

### 6.13 Programm-Apps und User-Fenster

Wie Rev 9 §6.13. Ergänzt:
- Nr. 1: Die Pfad-Ablage und die Handoff-Ablage (§6.16) sind getrennt. Beim Start einer Programm-App aus `handoff` gibt es keinen Pfad.
- Nr. 2: Fenster-Zuordnung gilt für alle Programm-Apps (`code`, `ai`, `settings` ab M7c).
- Nr. 3: `proc_exited` löscht zusätzlich die Handoff-Ablage (genullt).
- **`set_dark`** (auch über `queue_session`) stellt an jedes User-Fenster ein `TTOS_EV_REDRAW` (TT-UI liest dann das Theme neu).

### 6.14 Popups per Tastatur und Tresor-Popup

unverändert (Rev 9 §6.14), ergänzt um die Modi 4 und 5 (§6.15).

### 6.15 Passwort-Popups zum Ändern (neu, normativ, Owner wm)

`Wm::vault_prompt_open(pid, app, mode)` kennt zusätzlich:

| Modus | Text | Felder | Knöpfe |
|---|---|---|---|
| `VAULT_CHANGE` (4) | `<app> (PID n) moechte das Tresor-Passwort aendern.` | Altes Passwort, Neues Passwort, Wiederholen | `[ Abbrechen ]` `[ Aendern ]` |
| `TTFS_CHANGE` (5) | `<app> (PID n) moechte das TTFS-Passwort aendern.` | wie oben | wie oben |

- Gleiche Warteschlange, gleiches Zustandsmodell und gleiche Tasten wie Rev 9 §6.14: Felder `LineEdit` mit `set_secret(true)`, `Tab` wechselt zyklisch Alt → Neu → Wiederholen, **`Enter`** = `[ Aendern ]`, **`Esc`** = `[ Abbrechen ]`, Zeitlimit 60 s.
- **Enter:** Neues Passwort `TTFS_VAULT_PW_MIN`…`TTFS_VAULT_PW_MAX` (4…128) Byte und gleich „Wiederholen“, sonst Fehlerzeile `Mind. 4 Zeichen` bzw. `Passwoerter stimmen nicht ueberein` (kein Versuch gezählt). Altes Feld leer → nichts. Dann (E21) `Vfs::vault_change_password(alt, neu)` bzw. `Vfs::change_password(alt, neu)`: 0 → Ergebnis 1. `PERM` → altes Feld leeren, Zeile `Falsches altes Passwort (noch <k> Versuche)`. Nach **3** Fehlversuchen → Ergebnis 2. Andere Fehler → Ergebnis 2 mit Toast `<Vfs::strerror>`.
- Logs wie Rev 9 §6.14 mit `mode=vault_change` bzw. `mode=ttfs_change`: Öffnen `TTOS_VAULT_PROMPT_OPEN id=<id> pid=<n> app=<name> mode=<m>`, Abschluss `TTOS_VAULT_PROMPT pid=<n> app=<name> mode=<m> result=<allow|deny|timeout> tries=<k>`. Puffer werden nach jeder Prüfung und beim Schließen genullt.
- Nach erfolgreichem `TTFS_CHANGE` Toast `TTFS-Passwort geaendert`, nach `VAULT_CHANGE` `Tresor-Passwort geaendert`.

### 6.16 Handoff-Ablage und Sitzungsaktionen (neu, normativ, Owner wm)

1. **`Wm::handoff(from_pid, h)`** (nur pid 0): Registry-App zu `h.app_id` → sonst `NOENT`. Paar (App, `kind`) nach Tabelle §7.27 → sonst `INVAL`. Log `TTOS_HANDOFF app=<id> kind=<k> from=<pid>` (nie der Text).
   - **Built-in-Ziel** (`create ≠ nullptr`): `apps::app_handoff(id, kind, text, text_len)` (öffnet/fokussiert die App), Ergebnis durchreichen.
   - **Ring-3-Ziel:** läuft der Prozess (`app_pid`), Struct in dessen Ablage legen (ein Platz pro pid, ein neuer Handoff ersetzt den alten, der alte wird genullt), `from_pid` setzen, an das **erste** Fenster `TTOS_EV_HANDOFF` stellen und es fokussieren (auch aus dem minimierten Zustand). Läuft er nicht: `launch_ex(id, nullptr)`, bei Erfolg Struct in die Ablage des neuen pid. Rückgabe 0 bzw. Fehler von `launch_ex`.
   - Ablage-Speicher: `kmalloc` pro Platz (4448 Byte), freigegeben und genullt bei `take_handoff` und in `proc_exited`.
2. **`queue_handoff`**: kopiert das Struct (`kmalloc`) in die Desktop-Warteschlange, höchstens **4** Handoffs gleichzeitig (`LIMIT`), getrennt von den 8 übrigen Aufträgen (Rev 9 §6.13 Nr. 5). `tick_and_render` arbeitet sie in Reihenfolge mit `handoff` ab. Fehler → Toast `Uebergabe an <Titel> fehlgeschlagen`.
3. **`.ttsh` aus Ring 3:** Arbeitet `tick_and_render` einen `LAUNCH` (App `term` mit Pfad) oder einen `OPEN_PATH` ab, der von einem `from_pid ≠ 0` stammt und dessen Pfad auf `.ttsh` endet (ohne Groß-/Kleinschreibung), wird **nicht** `launch("term", pfad)` gerufen, sondern `apps::app_handoff("term", TTOS_HANDOFF_TERM_LINE, "run <pfad>", …)`. Pfade mit Leerzeichen → Toast `Pfad mit Leerzeichen wird nicht unterstuetzt`.
4. **`queue_session(action, arg)`**: `SESSION_THEME` (1) → `set_dark(arg)` + `TTOS_EV_REDRAW` an alle User-Fenster. `SESSION_TTFS_LOCK` (2) → `Vfs::lock()`, dann `show_unlock_dialog()`. Teilt sich die 8 Plätze mit `queue_launch` usw. (`LIMIT`).
5. **`app_pid(id)`**: pid des laufenden Prozesses einer Programm-App, sonst 0.

---

## 7. Apps, Programme & Runtimes

### 7.1 Registry & Dock-Reihenfolge

Wie Rev 9 §7.1. Reihenfolge und ids bleiben (`term code files sec ai monitor settings`). Ab M7c: `code` → `/bin/tt_code.elf`, `ai` → `/bin/tt_ai.elf`, `settings` → `/bin/tt_settings.elf` (`create = nullptr`). Titel, Glyphe, Farbe, Standardgröße und Endungen bleiben (`code` behält `"txt py js ts c h cpp hpp rs md cfg conf ttsh"`).

### 7.2 Built-in-Apps (Ring 0)

Ring 0 bleiben **TT-Term und TT-Sec** mit dem Umfang aus Rev 9 §7.2. Entfernt werden `kernel/apps/code/**`, `kernel/apps/ai/**`, `kernel/apps/settings/**`, die Fabriken `create_code_app`, `create_ai_app`, `create_settings_app` sowie die internen Warteschlangen `enqueue/dequeue_ai_query`, `…_ai_handoff`, `…_settings_tab` (soweit unbenutzt).

| Teil (shell_ui) | Änderung |
|---|---|
| **TT-Term** | Handoff-Empfänger `TERM_LINE`: Text in die Eingabezeile legen (ersetzt den Entwurf, Cursor ans Ende), Fenster fokussieren, **nicht** ausführen. Zeile `Uebergeben von <app>: Enter startet` in `TERM_COL_INFO` (App-Name über `ttos_proc_info`/Registry, `Desktop` bei pid 0). Bestehende Wege (`enqueue_term_command` aus Spotlight `COMMAND`, `on_open_path`) bleiben. |
| **TT-Sec** | Handoff-Empfänger `SEC_SCAN`: Reiter Scanner, Ziel- und Portfeld füllen (Ports leer → `22,80,443,8080`), **kein** `start_scan`. Toast `Scan vorbereitet - Start im Scanner`. Der bisherige Verweis auf TT-Settings (`enqueue_settings_tab(3)`) wird `Wm::handoff(0, {settings, SETTINGS_TAB, "Sicherheit"})`. |
| **Launcher** | `ASSISTANT` → `Wm::handoff(0, {ai, AI_QUERY, text})`. `launcher_answer_to_ai` → `Wm::handoff(0, {ai, AI_ANSWER, flags COMPLETE nur bei Zustand DONE, text = Frage ‖ Antwort, split = Länge der Frage})`, ein laufender Spotlight-Request wird vorher abgebrochen. Handoff-Structs in `.bss` (nicht auf dem Stack). |
| **Registry** | `program` für `code`, `ai`, `settings`. Neue Funktion `app_handoff` (§10.12). |
| alle | Verweise auf die entfernten Apps laufen über `Wm::launch`/`open_path`/`handoff`. |

### 7.3 TT-Shell (in TT-Term)

unverändert (Rev 9 §7.3).

### 7.4 Ring-3-Programme in `/bin`

| Programm | Owner | Manifest | Verhalten |
|---|---|---|---|
| **`tt_code`** | shell_ui | `name=tt_code`, `caps=gui,fs_read,fs_write,vault,clipboard,sysinfo`, `system=1`, `description=TT-Code` | §7.28 |
| **`tt_ai`** | shell_ui | `name=tt_ai`, `caps=gui,fs_read,fs_write,clipboard,sysinfo,net,ai,sys_admin`, `system=1`, `description=TT-AI` | §7.29 |
| **`tt_settings`** | rust_drivers | `name=tt_settings`, `caps=gui,sysinfo,vault,ai,sys_admin`, `system=1`, `description=TT-Settings` | §7.30 |
| **`admintest`** | shell_ui | `name=admintest`, `caps=console,sysinfo,net,sys_admin`, `description=M7c admin syscall test` (kein `system`) | §11.4 |
| `tt_monitor`, `tt_files` | shell_ui | unverändert (Rev 9 §7.4) | unverändert |
| `selftest` | shell_ui | unverändert (Rev 9: … `vault`, ohne `net`, `net_raw`, `sys_admin`) | **Prüfungen 1–56** (§11.4) |
| übrige | wie Rev 9 | wie Rev 9 | unverändert |

**`userspace/share/` (shell_ui):** `python/ui_ext_test.py`, `js/ui_ext_test.js` (§11.4), `python/examples/ui_liste.py`, `js/examples/ui_liste.js` (Fenster mit Liste, Tabs, Menü-Knopf, Bestätigungsdialog und Editor), `README.txt` mit den Abschnitten `TT-Code, TT-AI, TT-Settings als eigene Programme`, `TT-Code: Tastenkuerzel (Ctrl+S, Ctrl+O, F5 = Run)`, `TT-UI in Python/JS: Listen, Tabs, Menues, Dialoge, Editor`, `Uebergaben zwischen Apps (TT-Term-Zeile wird nicht automatisch gestartet)`, `Passwoerter aendern nur im System-Popup`.

### 7.5 Run-Integration (Ring 3, ersetzt Rev 5 §7.5)

| Datei in TT-Code | `> Run` (Knopf, `F5`, `Ctrl+R`) |
|---|---|
| alle | 1. Ohne Pfad → „Speichern unter“ (Datei-Dialog), danach weiter. 2. Ungespeicherte Änderungen speichern (Fehler → Toast, Abbruch). 3. Pfad mit Leerzeichen → Toast `Pfad mit Leerzeichen wird nicht unterstuetzt`, Abbruch. |
| `.py`, `.js`, `.mjs`, `.ts`, `.elf` | `ttos_desk_launch("term", pfad)`. TT-Term startet `python`/`qjs`/das Programm mit Konsole (bestehendes `on_open_path`). Log `[tt_code] run path=<pfad>`. |
| `.ttsh` | `ttos_desk_handoff({term, TERM_LINE, "run <pfad>"})`. TT-Term zeigt die Zeile, `Enter` startet. Toast `In TT-Term vorbereitet - Enter startet`. |
| sonst | Toast `Ausfuehren nur fuer .ttsh, .py, .js und .ts` |

Hinweis: `python`/`qjs` fragen wie bisher beim Laden des Skripts nach `fs_read` (Popup, Rev 5 §7.5).

### 7.6 TT-UI (Ring 3, `tt_ui.h` FROZEN, Owner wm)

Wie Rev 9 §7.6. **Erweitert in Rev 10 nach §7.26.**

### 7.7 MicroPython-Runtime `/bin/python.elf` (Owner sched_abi)

Wie Rev 9 §7.7. Neu: Modul `tt_ui` nach §7.31.

### 7.8 Bekannte Einschränkungen nach M7c (bewusst)

- Wie Rev 9 §7.8, ohne die Zeile „TT-Code, TT-AI, TT-Settings … in Ring 0“.
- TT-Sec und TT-Term laufen weiter in Ring 0 (M7d). Was sie per Handoff bekommen, startet erst nach einer Nutzeraktion.
- `TTUI_EDITOR`: höchstens 48 KiB, kein Undo, Hervorhebung zeilenweise (keine mehrzeiligen Kommentare/Strings), Zeilenumbruch nur im Lesemodus.
- TT-AI in Ring 3 sucht selbst (Apps, `/bin`, `/home` bis Tiefe 4) und nicht mehr über die Spotlight-Suche des Kernels.
- Theme, Layout und Kill-Switch-Aus brauchen in jeder Ring-3-App (auch TT-Settings) einmal pro Prozess das `sys_admin`-Popup.
- KI-Streams in Python/JS weiter nur blockierend (`ttos_ai_*`), keine Event-Quelle (M6c).

### 7.9 QuickJS-Runtime `/bin/qjs.elf` (Owner sched_abi)

Wie Rev 9 §7.9. Neu: `qjs_loop_step` (§7.32). `tt_ui` (wm, `mod_tt_ui.c`) nach §7.31, `Window.run()` nach §7.32.

### 7.10–7.20, 7.22–7.25

unverändert (Rev 9). TT-Monitor und TT-Files bleiben wie in M7b.

### 7.21 Ring-3-Apps: Plattformvertrag

Wie Rev 9 §7.21, geändert bzw. ergänzt:
- Nr. 3, Statuszeile: **`ttos_log("[tt_<app>] ready …")`** nach dem ersten `WIN_PRESENT` (nicht `stdout`, §0.4.11). Ebenso alle `FAIL`-Zeilen.
- Nr. 3 neu: Beim Start und bei jedem `TTOS_EV_HANDOFF`: `ttos_desk_take_handoff` (Struct in `.bss`) und den Auftrag ausführen (Apps ohne Handoff-Arten ignorieren ihn).
- Nr. 6 neu: Ring-3-Apps loggen nie Datei-, Chat- oder Passwortinhalte. Erlaubt sind Pfade, Längen, Zähler und Prüfsummen, soweit §7.28–§7.30 sie festlegen.

### 7.26 TT-UI: Editor, Hervorhebung, Watches (neu, normativ, Owner wm; Header §10.12)

**Editor (`TTUI_EDITOR`):**

1. `ttui_add_editor(win, x, y, w, h, flags, on_change, user)`. `flags`: `TTUI_ED_READONLY`, `TTUI_ED_WRAP` (nur zusammen mit `READONLY`, sonst `INVAL`), `TTUI_ED_NO_GUTTER`. Text-Speicher per `malloc` (bis `TTUI_EDITOR_MAX` = 49152 Byte + Zeilenindex), freigegeben bei `ttui_window_destroy`.
2. **Darstellung:** Font 8 × 16, Zeilenhöhe 18 px, Innenabstand 6 px. Gutter mit Zeilennummern (Breite = Ziffern × 8 + 12 px, `MUTED`, aktuelle Zeile `TEXT`), außer mit `NO_GUTTER`. Aktuelle Zeile leicht hinterlegt (`ACCENT` 8 %). Cursor als 2-px-Balken (nicht im Lesemodus). Auswahl in `ACCENT` 30 %. Senkrechter Scrollbalken 12 px. Ohne `WRAP` waagrechtes Scrollen, das dem Cursor folgt. Mit `WRAP` Umbruch an Leerzeichen, sonst hart an der Spalte.
3. **Tasten** (bei Fokus): Codepoints ≥ 0x20 ohne Ctrl/Alt (UTF-8), `Enter` (übernimmt die führenden Leerzeichen/Tabs der aktuellen Zeile), `Tab` = 4 Leerzeichen, `Backspace`, `Entf`, Pfeile, `Home`/`End` (Zeile), `Ctrl+Home`/`Ctrl+End` (Anfang/Ende des Texts), `Ctrl+Links/Rechts` (Wort), `PageUp/Down`, jeweils mit `Shift` = Auswahl erweitern, `Ctrl+A/C/X/V`. Lesemodus: nur Navigation, `Ctrl+A`, `Ctrl+C`. **Alle anderen Tasten** (z. B. `Ctrl+S`, `Ctrl+O`, `Ctrl+N`, `Ctrl+R`, `F5`, `Esc`) verbraucht der Editor nicht, sie gehen an den `ttui_on_key`-Callback des Fensters.
4. **Maus:** Klick setzt den Cursor, Ziehen wählt aus, Doppelklick wählt ein Wort, Rad 3 Zeilen pro Schritt, Scrollbalken ziehbar.
5. **API:** `ttui_editor_set_text` (setzt Text, Cursor 0/0, `modified` = 0, Auswahl leer), `ttui_editor_get_text` (kopiert NUL-terminiert, Rückgabe volle Länge; `cap` 0 = nur Länge), `ttui_editor_insert` (am Cursor, ersetzt die Auswahl, setzt `modified`), `ttui_editor_set_cursor`/`get_cursor` (Zeile und Spalte ab 0, Spalte in Codepoints, Werte werden begrenzt), `ttui_editor_line_count`, `ttui_editor_set_flags`, `ttui_editor_set_language`, `ttui_editor_set_highlighter`, `ttui_editor_modified`, `ttui_editor_set_modified`, `ttui_editor_scroll_to_end`. Die allgemeinen Funktionen gelten auch für den Editor: `ttui_set_text`/`ttui_get_text` (wie `editor_set_text`/`get_text`), `ttui_append_text` (am Ende, unabhängig vom Cursor, auch im Lesemodus; stand die Ansicht am Ende, bleibt sie dort), `ttui_get_selection`/`ttui_set_selection` (Byte-Offsets), `ttui_copy`/`ttui_cut`/`ttui_paste`, `ttui_focus`.
6. **Grenzen:** Ein Einfügen, das 48 KiB überschreiten würde, wird ganz abgelehnt (`TOOBIG`, Text unverändert, kein `on_change`). `on_change` nach jeder Änderung durch Tasten, Einfügen oder `ttui_editor_insert` (nicht nach `set_text`/`append_text`).
7. **Hervorhebung:** Für jede sichtbare logische Zeile wird ein Klassenfeld (`uint8_t` pro Byte, höchstens 1024 Byte, Rest `TTUI_HL_TEXT`) gefüllt: über den Callback (`ttui_editor_set_highlighter`) oder, wenn keiner gesetzt ist, über die eingebaute Sprache (`ttui_editor_set_language`, Standard `TTUI_LANG_NONE` = alles `TEXT`). Farben je Theme: `KEYWORD` dunkel `0xFFC792EA`/hell `0xFF7C3AED`, `STRING` `0xFFA5E844`/`0xFF15803D`, `COMMENT` = `MUTED`, `NUMBER` `0xFFF78C6C`/`0xFFB45309`, `PREPROC` `0xFF82AAFF`/`ACCENT`, `ACCENT` = `ACCENT`, `TEXT` = `TEXT`.
8. **`ttui_highlight_line(lang, line, len, classes)`**: eingebauter Hervorheber, Regeln **wörtlich** wie bisher `highlight_line_impl` in `kernel/apps/code/code_app.cpp` (Schlüsselwortlisten Python, JS/TS, C/C++, Rust, TTSH, Zeilenkommentare `#` bzw. `//`, Strings mit `"`/`'` und `\`-Escape, Rust-`'` nur mit schließendem `'` innerhalb von 4 Zeichen, Zahlen inkl. `0x…` und `_`, C-Präprozessor `#wort`), aber mit Klassen statt Farben. Unbekannte Sprache → alles `TEXT`, Rückgabe 0. wm übernimmt die Listen vor dem Löschen der Datei (shell_ui löscht sie).

**Watches:**

9. `ttui_watch(kind, handle, events, fn, user)` → id ≥ 1. `kind` ∈ {`TTOS_POLL_SOCKET`, `TTOS_POLL_AI`}, `events` ⊆ `IN|OUT` und ≠ 0, sonst `INVAL`. Höchstens `TTUI_WATCH_MAX` (8) pro Prozess (`LIMIT`). `ttui_unwatch(id)` → 0 / `NOENT`.
10. `ttui_pump` (und `ttui_run`) hängt alle Watches an seinen `NET_POLL` (Fenster + Watches ≤ 12). Watches sind **level-getriggert**: Solange ein Eintrag bereit ist, wird `fn(id, revents, user)` einmal pro Pump-Durchlauf aufgerufen. `revents` mit `NVAL` → Callback einmal, danach wird die Watch automatisch entfernt. Callbacks dürfen `ttui_unwatch` (auch für sich selbst) und alle anderen `ttui_*` außer `ttui_run`/`ttui_pump` rufen.
11. Watches halten `ttui_run` nicht am Leben (Ende, wenn kein Fenster mehr offen ist). `ttui_poll_items` liefert weiterhin nur Fenster (QuickJS nutzt eigene Event-Quellen).

**Sonstiges:**

12. `ttui_focus` gilt für Input, Button, Liste, Textbox und Editor.
13. Schließt ein Elternfenster (`ttui_close`/`ttui_window_destroy`), während ein Dialog offen ist, wird der Dialog geschlossen und sein Callback mit `NULL` bzw. `-1` aufgerufen (Klarstellung zu Rev 9 §7.24 Nr. 8).

### 7.27 App-Übergaben (Handoffs) (neu, normativ)

**Tabelle (FROZEN-Semantik, gilt auch nach dem Umzug von TT-Term/TT-Sec in M7d):**

| `kind` | Ziel-App | Erlaubte `flags` | Text | Wirkung beim Ziel |
|---|---|---|---|---|
| `TERM_LINE` (1) | `term` | 0 | 1…255 Byte, keine Bytes < 0x20 | Zeile in der Eingabezeile, **nicht** ausgeführt (§7.2) |
| `SEC_SCAN` (2) | `sec` | 0 | 1…191 Byte, druckbares ASCII, Form `<ziel>[ <ports>]` | Scanformular gefüllt, **nicht** gestartet (§7.2) |
| `SETTINGS_TAB` (3) | `settings` | 0 | genau einer der Namen `Darstellung`, `Tastatur`, `TTFS`, `Sicherheit`, `Netzwerk`, `KI`, `System`, `Ueber` | Reiter wird aktiv (§7.30) |
| `AI_QUERY` (4) | `ai` | `PARAMS`, `LOG` | 1…4096 Byte (`TTOS_AI_PROMPT_MAX`) | Frage erscheint im Chat und wird gestellt (§7.29) |
| `AI_ANSWER` (5) | `ai` | `COMPLETE` | 2…4352 Byte, `split` 1…255 und `< text_len` | Frage und Antwort erscheinen im Chat; ohne `COMPLETE` wird die Frage neu gestellt (§7.29) |

- Alle anderen Paare (z. B. Ziel `code`, `files`, `monitor`) → `INVAL`.
- Absender: Ring 3 über `DESKTOP HANDOFF` (Cap `gui`, §4.13), Ring 0 über `Wm::handoff(0, …)`.
- Handoff-Texte erscheinen nie im Log. Der Absender bekommt kein Ergebnis zurück, nur 0/Fehler für die Annahme.
- `TTOS_HANDOFF_F_PARAMS`: `params` wird wie bei `AI_STREAM SUBMIT` benutzt (Prüfung dort). `TTOS_HANDOFF_F_LOG`: TT-AI schreibt nach dem Ende die Ergebniszeile (§7.29 Nr. 6).

### 7.28 TT-Code in Ring 3 `/bin/tt_code.elf` (neu, normativ, Owner shell_ui)

Funktionsumfang wie die Ring-0-Version (Rev 5 §7.5, Rev 9 §7.2) mit TT-UI:

1. **Fenster** `TT-Code - <name>[ *]` (`name` = Dateiname oder `Neu`), veränderbar, Registry-Größe 820 × 540.
2. **Kopfzeile:** Menü-Knopf `Datei` (`Neu  Ctrl+N`, `Oeffnen...  Ctrl+O`, `Speichern  Ctrl+S`, `Speichern unter...`, `-`, `Schliessen`), Knopf `> Run` (`F5`, `Ctrl+R`), Pfad als Label (`MUTED`). **Editor** darunter (Anker `LEFT|TOP|RIGHT|BOTTOM`, Fokus beim Start). **Statuszeile:** `Zeile <l>, Spalte <c>  |  <n> B  |  <Sprache>` und `Geaendert` bei Änderungen.
3. **Sprache** nach Endung: `py` → PY, `js`/`ts`/`mjs` → JS, `c`/`h`/`cpp`/`hpp` → C, `rs` → RS, `ttsh` → TTSH, sonst NONE (Label `Text`).
4. **Öffnen:** beim Start `TAKE_PATH` (sonst leeres Dokument `Neu`, Standardordner `/home/projects`), bei `TTOS_EV_OPEN_PATH`, über `Ctrl+O` (`ttui_file_dialog` `OPEN`). Verzeichnis → Toast `Pfad ist ein Verzeichnis`. Größer als 48 KiB → Toast `Datei groesser als 48 KiB`. `\r` wird entfernt, NUL wird zu Leerzeichen. Bei ungespeicherten Änderungen vorher `ttui_confirm` `Aenderungen verwerfen?` mit `[ Abbrechen ] [ Verwerfen ] [ Speichern ]`.
5. **Speichern:** genau der Editortext (kein angehängter Zeilenumbruch), `OPEN(WRITE|CREATE|TRUNC)`. Ohne Pfad → Dialog `SAVE`. Fehler → Toast `ttos_strerror`. Erfolg → Toast `Gespeichert`, `modified` = 0, Log `[tt_code] saved path=<pfad> bytes=<n>`.
6. **Run:** §7.5.
7. **Schließen** (`TTOS_EV_CLOSE`/`Schliessen`) mit ungespeicherten Änderungen → gleiche Rückfrage wie Nr. 4, `Abbrechen` lässt das Fenster offen.
8. **Logs:** `[tt_code] ready path=<pfad|->` nach dem ersten `WIN_PRESENT` (Pfad des Starts), `[tt_code] saved …`, `[tt_code] run path=<pfad>`, `[tt_code] FAIL <grund>` bei Start-Fehlern (Exit 1).

### 7.29 TT-AI in Ring 3 `/bin/tt_ai.elf` (neu, normativ, Owner shell_ui)

1. **Fenster** `TT-AI`, veränderbar, 600 × 460. **Statuszeile** (Timer 1 s, `ttos_ai_info`): Badge `[Lokal]`/`[Host]`, `Engine: <aus|bereit|startet|laeuft|belegt> <modell>`, `<x.y> tok/s`, bei Host `Host: <modell|nicht verbunden>`. **Chat** = Editor mit `READONLY|WRAP|NO_GUTTER`; Nachrichten als Absätze `Du: <text>` bzw. `TT-AI: <text>`, Hervorhebungs-Callback färbt `Du:` als `ACCENT` und `TT-AI:` als `KEYWORD`. Ist der Chat über 40 KiB, werden die ältesten Nachrichten entfernt. **Eingabe** (Input, `Enter`) + `[ Senden ]`, während eines Requests `[ Stopp ]`. Menü-Knopf `Mehr`: `Code in TT-Code oeffnen`, `Code kopieren` (deaktiviert ohne Code-Block), `Chat leeren`, `KI-Einstellungen...`.
2. **Lokale Regeln** (wie Rev 9/Ring 0, Texte gleich), Ausführung in Ring 3:
   - `hilfe`/`help`/`?`: Liste wie bisher, `ping` und `scanne` mit dem Zusatz `(vorbereitet, Start im Zielfenster)`.
   - `dunkel`/`hell` (+ Varianten): `SYS_CONFIG SET_THEME` (`sys_admin`-Popup beim ersten Mal). `PERM` → `Design nicht geaendert (abgelehnt).`
   - `netz aus`/`kill-switch`/`offline`: `ttos_net_killswitch(TTOS_NET_KILL_ON)` (`net`). `netz an`: Hinweistext wie bisher. `netz status`/`ip`: `NET_INFO`, Text wie bisher.
   - `scanne <ziel> [ports]`: Handoff `SEC_SCAN`, Antwort `Scanner in TT-Sec vorbereitet - Start dort.` `ping <host>`: Handoff `TERM_LINE "ping <host>"`, Antwort `Ping in TT-Term vorbereitet - Enter startet.`
   - `zeige prozesse`/`prozesse`/`ps`: `PROC_LIST`, Text wie bisher.
   - `oeffne <app>`/`open <app>`: `DESKTOP LIST_APPS`, Treffer über id, Titel oder Teilstring des Titels (ohne Groß-/Kleinschreibung) → `ttos_desk_launch(id, NULL)`.
   - `starte <prog> [args]`/`run …`: Pfadauflösung wie bisher (`.py`/`.js`/`.mjs`/`.ts` relativ zu `/home`, sonst `/bin/<prog>[.elf]`, Laufzeit muss existieren). Ohne Argumente → `ttos_desk_launch("term", pfad)` (`.ttsh` → Handoff `TERM_LINE "run <pfad>"`). Mit Argumenten → Handoff `TERM_LINE "<python|qjs|prog> <pfad> <args>"` und `… vorbereitet - Enter startet.`
   - `suche <text>`/`find <text>`: Apps (`LIST_APPS`), `/bin/*.elf`, Dateien und Ordner unter `/home` (Tiefe ≤ 4, höchstens 256 besuchte Verzeichnisse, Name enthält den Text ohne Groß-/Kleinschreibung), höchstens 8 Treffer, Format wie bisher (`[APP ]`, `[PROG]`, `[FILE]`).
3. **Frage an die KI** (alles andere): `ttos_ai_params_init(&p)` (bzw. Handoff-`params`), `ttos_ai_submit(&p, text, len, 0)`. `AGAIN` → `KI belegt, bitte gleich nochmal`, `NOENT`/`NETDOWN`/`PERM` → Texte wie bisher. Erfolg → leere Antwort `TT-AI: ` anhängen, `ttui_watch(TTOS_POLL_AI, id, IN, …)`.
4. **Stream:** Im Watch-Callback `ttos_ai_read(id, buf, 1024, 0)` in einer Schleife: > 0 → Bytes an die Antwort anhängen (`ttui_append_text`, ungültiges UTF-8 als U+FFFD nur in der Anzeige), Zähler `chunks++`, `bytes += n`, FNV-1a-32 über die **rohen** Bytes fortschreiben; `AGAIN` → zurück; 0 → fertig; < 0 → Fehlertext (wie bisher) anhängen, fertig. Fertig → `ttui_unwatch`, Code-Block suchen (erstes ```` ``` ```` … ```` ``` ````, Endung aus der Sprachangabe, sonst `txt`), Knöpfe aktivieren. `[ Stopp ]` → `ttos_ai_cancel`, Zusatz ` (abgebrochen)`.
5. **Code-Block:** `Code in TT-Code oeffnen` → `/tmp/ai_snippet.<ext>` schreiben (`fs_write`), `ttos_desk_launch("code", pfad)`. `Code kopieren` → `ttos_clipboard_set`. `KI-Einstellungen...` → Handoff `SETTINGS_TAB "KI"`.
6. **Handoffs:** `AI_QUERY` → Frage wie getippt stellen (mit `params` bei `F_PARAMS`). `AI_ANSWER` → Frage und Antwort anzeigen; ohne `COMPLETE` die Frage neu stellen. Läuft gerade ein Request, wartet **ein** Handoff (der neueste) bis zum Ende. Mit `F_LOG` nach dem Ende **genau eine** Zeile über `ttos_log`: `[tt_ai] answer route=<local|host> chunks=<n> bytes=<b> fnv=<8 hex klein>` (Route aus `ttos_ai_info` beim Submit bzw. `params.route`), bei Fehler `[tt_ai] answer error=<code>`. FNV-1a-32: Startwert `0x811c9dc5`, je Byte `h ^= b; h *= 0x01000193` (mod 2³²).
7. **Logs:** `[tt_ai] ready` nach dem ersten `WIN_PRESENT`, `[tt_ai] FAIL <grund>` bei Start-Fehlern. Keine Fragen oder Antworten im Log.

### 7.30 TT-Settings in Ring 3 `/bin/tt_settings.elf` (neu, normativ, Owner rust_drivers)

1. **Fenster** `TT-Settings`, veränderbar, 760 × 520, `TTUI_TABS` mit den Reitern `Darstellung`, `Tastatur`, `TTFS & Tresor`, `Sicherheit`, `Netzwerk`, `KI`, `System`, `Ueber` (Handoff-Namen §7.27: `TTFS` = `TTFS & Tresor`). Werte des sichtbaren Reiters werden jede Sekunde neu gelesen (`ttui_add_timer`). Fehler → Toast (`ttos_strerror`), `PERM` → `Abgelehnt`.
2. **Darstellung:** aktueller Modus aus `ttos_cfg_get`, `[ Hell ] [ Dunkel ]` → `SET_THEME`.
3. **Tastatur:** `Aktuell: <Deutsch (QWERTZ)|US (QWERTY)>`, `[ Deutsch ] [ US ]` → `SET_KBD_LAYOUT`, Hinweis `Umlaute direkt, Euro mit AltGr+E`.
4. **TTFS & Tresor:** `FS_CTL STATS` (Blöcke belegt/gesamt, Inodes, verifizierte Lesezugriffe, verschlüsselte Schreibzugriffe, Modus `normal`/`stealth`). `[ TTFS sperren ]` → `ttui_confirm` → `SYS_CONFIG TTFS_LOCK`. `[ TTFS-Passwort aendern... ]` → `SYS_CONFIG TTFS_PASSWORD`. Im Stealth-Modus beide deaktiviert mit `Stealth: kein Passwort`. Tresor nach `FS_CTL VAULT_STATE`: `NONE` → `[ Tresor einrichten... ]` (`VAULT_SETUP`), `LOCKED` → `[ Entsperren ]` (`VAULT_UNLOCK`), `UNLOCKED` → `[ Sperren ]` (`VAULT_LOCK`), außer bei `NONE` zusätzlich `[ Tresor-Passwort aendern... ]` (`SYS_CONFIG VAULT_PASSWORD`). TT-Settings fragt **nie** selbst nach einem Passwort.
5. **Sicherheit:** Liste `App`, `Pfad`, `Erlaubt`, `Verweigert`, `Geaendert` aus `SB_DB_LIST` (Keywords aller 13 Caps), geladen beim ersten Öffnen des Reiters und mit `[ Aktualisieren ]`. `[ Entfernen ]` (Auswahl) → `SB_DB_REMOVE(pfad)`, `[ Alle zuruecksetzen ]` → `ttui_confirm` → `SB_DB_REMOVE(NULL)`. `LOCKED` → `TTFS gesperrt`.
6. **Netzwerk:** `NET_INFO` (NIC, Link, IP/Präfix, Gateway, DNS, Verbindungen), Kill-Switch-Zustand mit `[ Kill-Switch an ]`/`[ Kill-Switch aus ]` → `NET_ADMIN KILLSWITCH`. IPv4: `[ DHCP ] [ Statisch ]`, Felder `IP/Praefix` (`a.b.c.d/n`), `Gateway`, `DNS`, Checkbox `dauerhaft speichern`, `[ Uebernehmen ]` → `SET_IPCFG` (Syntaxfehler → Toast `Ungueltige Eingabe` ohne Syscall). Startwerte aus `ttos_cfg_get().ipcfg`.
7. **KI:** `ttos_ai_info` (Route und Quelle `Standard`/`Benutzer`/`gespeichert`, Engine-Zustand, Modell, tok/s, Host-Modell), `[ Lokal ] [ Host-Bridge ]`, Checkbox `dauerhaft speichern`, `[ Uebernehmen ]` → `SET_AI_ROUTE`. Liste der Modelle aus `SYS_CONFIG AI_MODELS` (`Name`, `Groesse`, `Standard`/`geladen`).
8. **System:** `TTOS <version> (<dev|release>), Spec Rev <spec_rev>` aus `ttos_cfg_get`, Laufzeit, RAM, Desktop-FPS (`DESKTOP PERF`), `ACPI: verfuegbar|nicht verfuegbar`, `[ Neu starten ]`/`[ Ausschalten ]` → `ttui_confirm` → `ttos_power`.
9. **Ueber:** `TTOS 1.0`, `MicroPython 1.24.1`, `QuickJS 2025-04-26`, `llama2.c 350e04f`, `Font: UTF-8 (Latin-1)`, `Zwischenablage: UTF-8, 16 KiB`.
10. **Handoff `SETTINGS_TAB`:** Reiter aktivieren, Log `[tt_settings] tab=<handoff-name>`.
11. **Logs:** `[tt_settings] ready tab=Darstellung` nach dem ersten `WIN_PRESENT`, `[tt_settings] FAIL <grund>`.

### 7.31 Python- und JS-Modul `tt_ui`: Erweiterungen (neu, normativ; Python sched_abi, JS wm)

Beide Bindings bilden dieselbe API auf die TT-UI-C-Funktionen ab (§7.24, §7.26). Namen identisch, Callbacks laufen in `pump`/`run`. Fehler werfen wie bisher (Python `OSError` mit dem TTOS-Code, JS `ttos.OSError` mit `code`). Text-Offsets (Auswahl, Cursor-Spalte) sind in Python/JS **Codepoint-Indizes** (Umrechnung im Binding).

| Objekt | Neu |
|---|---|
| Modul | Konstanten `ANCHOR_LEFT/TOP/RIGHT/BOTTOM`, `FD_OPEN/FD_SAVE/FD_DIR`, `LANG_NONE/PY/JS/C/RS/TTSH`, `ED_READONLY/ED_WRAP/ED_NO_GUTTER`, `HL_TEXT … HL_ACCENT`, `KEY_HOME/END/PAGE_UP/PAGE_DOWN/DELETE/F5` |
| `Window` | Konstruktor mit 4. Argument `resizable` (Python auch als Keyword, Standard `False`). `on_resize(fn(w, h))`. `add_list(x, y, w, h, columns=None)` (`columns` = Liste von `(titel, breite)`), `add_tabs(x, y, w, h, labels, on_change=None)`, `add_scroll(x, y, w, h)`, `add_menu_button(text, x, y, w, items, on_pick)`, `add_editor(x, y, w, h, flags=0, on_change=None)`, `popup_menu(x, y, items, on_pick)`, `file_dialog(mode, title, start_dir, extensions, on_done)`, `confirm(title, text, buttons, on_done)`, `input_dialog(title, label, initial, on_done)` |
| `Widget` (alle) | `set_rect(x, y, w, h)`, `set_anchor(anchors)`, `set_parent(parent, page=0)`, `get_selection()` → `(start, end)`, `set_selection(start, end)` (Input, Textbox, Editor) |
| Liste | `add_row(cells, data=0)` → Zeile, `set_cell(row, col, text)`, `get_cell(row, col)`, `get_data(row)`, `remove_row(row)`, `clear()`, `count()`, `selected()` (−1 = keine), `select(row)`, `sort(col, ascending=True)`, `on_select(fn(row))`, `on_activate(fn(row))`, `on_context(fn(row))` |
| Tabs / Scroll | `get_value()`/`set_value(i)`; Scroll: `set_content(höhe)`, `scroll_to(offset)`, `get_value()` |
| Editor | `set_text`, `get_text`, `insert(text)`, `append(text)`, `cursor()` → `(zeile, spalte)`, `set_cursor(zeile, spalte)`, `line_count()`, `set_language(lang)`, `set_flags(flags)`, `modified()`, `set_modified(b)`, `scroll_to_end()` (kein Highlighting-Callback in Python/JS) |

Dialog-Callbacks: `file_dialog`/`input_dialog` → `str` oder `None`/`null`, `confirm` → Index oder −1. Ein zweiter Dialog am selben Fenster → `LIMIT` (−18). Größenbegrenzungen wie §7.24/§7.26.

### 7.32 JS `Window.run()` mit Event-Quellen (neu, normativ; `qjs_loop_step` sched_abi, `run()` wm)

1. **`qjs_loop_step(ctx, max_wait_ms)`** (`loop.c`, §10.12): ein Durchlauf der Hauptschleife aus Rev 9 §7.25 (Jobs, fällige JS-Timer, Warten über **einen** `NET_POLL` auf TT-UI-Fenster und Event-Quellen mit der Frist min(`max_wait_ms`, nächster JS-Timer, `ttui_next_timer_ms()`, früheste Quellen-Frist, 0 bei wartenden Jobs), danach `ttui_pump(0)` bzw. Quellen-Callbacks). Rückgabe 1 (etwas lief), 0 (Frist ohne Ereignis), −1 (nichts mehr, worauf gewartet werden kann). `qjs_loop_run` nutzt intern dieselbe Funktion.
2. **`Window.run()`** (`mod_tt_ui.c`): `while (Fenster offen) { qjs_loop_step(ctx, -1); prune_closed_windows(); }`. Fehler und unbehandelte Ablehnungen wie bisher. Damit erfüllen sich Promise-Sockets auch während `run()`.
3. Aufruf von `run()` aus einem Callback bleibt `INVAL` (bestehende Regel).

---

## 8. Grenze C++ ↔ Rust (`abi/kernel_rust.h` FROZEN, **unverändert in M7c**)

Wie Rev 9 §8. Neu nur Aufrufregeln:
- **R22:** `ttfs_rust_change_password`/`ttfs_rust_vault_change_password` (über `Vfs`) ruft nur das Passwort-Popup von wm in pid 0 (E21). `ttsb_resolve(…, false)` zum Widerrufen ruft zusätzlich `NET_ADMIN REVOKE` (sched_abi). `ttnet_set_killswitch(false, pid)` ruft zusätzlich `NET_ADMIN KILLSWITCH`.
- **R23:** `ttnet_set_killswitch(on, by_pid)` loggt `TTOS_NET_KILLSWITCH on=<0|1> by=<pid>` für beide Richtungen (rust_drivers prüft das, keine Änderung erwartet).

---

## 9. Sandbox & Security

### 9.1–9.4, 9.7–9.10

unverändert (Rev 9). Keine neuen Caps. Die Vorab-Freigabe im Selftest-Baum bleibt (ohne `FS_SYSTEM`, `VAULT`, `NET_RAW`, `SYS_ADMIN`).

### 9.5 Invarianten (alle Worker)

Wie Rev 9 §9.5. Neu:
- **Passwörter ändern** nur im Kernel-Popup (§6.15). Ring 3 sieht weder altes noch neues Passwort.
- **Handoffs führen nichts aus.** TT-Term- und TT-Sec-Aufträge aus Ring 3 werden nur vorbereitet, `.ttsh` aus Ring-3-Aufträgen nie direkt gestartet (§6.16 Nr. 3).
- **`SYS_CONFIG`/`NET_ADMIN`** prüfen `op` und Argumente vor dem Popup. Ungültige Aufrufe zeigen nie ein Popup.
- **Widerrufene Caps** bleiben für die Lebensdauer des Prozesses verweigert.

### 9.6 Bekannte Einschränkungen (bewusst)

Wie Rev 9 §9.6. Neu: Jede App mit `gui` kann TT-AI eine Frage stellen lassen (kostet Rechenzeit der Engine, der Absender erhält keine Antwort). TT-Term und TT-Sec haben in M7c weiter Kernel-Rechte, nehmen aus Ring 3 aber nur vorbereitete Aufträge an. Ein Programm mit erteiltem `sys_admin` kann Netzkonfiguration, Theme und Rechte anderer Prozesse ändern.

### 9.11 Systemrechte für mitgelieferte Apps

Wie Rev 9 §9.11. Nr. 5 (erwartete Werte, `declared & TTSB_SYSTEM_GRANT`, `TTSB_SYSTEM_GRANT = 0x66f`):

| App | deklariert | `caps=` im Log |
|---|---|---|
| `tt_files` | gui fs_read fs_write vault clipboard proc sysinfo ai | `0x66e` |
| `tt_monitor` | gui sysinfo ai sys_admin | `0x442` |
| **`tt_code`** | gui fs_read fs_write vault clipboard sysinfo | **`0x24e`** |
| **`tt_ai`** | gui fs_read fs_write clipboard sysinfo net ai sys_admin | **`0x64e`** |
| **`tt_settings`** | gui sysinfo vault ai sys_admin | **`0x442`** |

---

## 10. Userspace-ABI (libttos, `ttos.h` FROZEN; Implementierung kernel_core, libm rust_drivers)

### 10.1–10.11

unverändert (Rev 9 §10.1–§10.11).

### 10.12 Header-Änderungen in Rev 10 (wörtlich)

**`kernel/include/ttos/abi/syscall.h`** (sched_abi):
1. Kopfkommentar `spec rev 9 §4.4, §4.6-§4.14` → `spec rev 10 §4.4, §4.6-§4.16`. In der Liste der blockierenden Aufrufe `SYS_CONFIG, NET_ADMIN` nach `FS_CTL` ergänzen.
2. Die Zeile `#define TTOS_SYS_COUNT           64` ersetzen durch:

```c
#define TTOS_SYS_SYS_CONFIG      64  /* (uint32 op, int64 arg, void* buf, size_t len)  abi/sys.h  per op           */
#define TTOS_SYS_NET_ADMIN       65  /* (uint32 op, int64 arg, void* buf, size_t len)  abi/sys.h  (sys_admin)      */
#define TTOS_SYS_COUNT           66
```

**`kernel/include/ttos/abi/sys.h`** (sched_abi):
1. Kopfkommentar `spec rev 9 §4.12-§4.14` → `spec rev 9 §4.12-§4.14, rev 10 §4.13, §4.15, §4.16, §7.27`, Zeile `User side: …` um `ttos_sys_config, ttos_net_admin, ttos_desk_handoff` ergänzen.
2. Nach `#include "ttos/abi/types.h"` einfügen: `#include "ttos/abi/ai.h"`.
3. Am Dateiende einfügen:

```c
/* ==== rev 10 additions (spec rev 10 §4.13, §4.15, §4.16, §7.27) ================ */

/* more TTOS_SYS_DESKTOP operations */
#define TTOS_DESK_LIST_APPS      9u  /* buf = ttos_app_entry_t[] -> count                   (sysinfo)  */
#define TTOS_DESK_HANDOFF       10u  /* buf = ttos_desk_handoff_t, delivered by the desktop  (gui)      */
#define TTOS_DESK_TAKE_HANDOFF  11u  /* buf = ttos_desk_handoff_t out -> 1 taken, 0 none               */

#define TTOS_APP_F_PROGRAM      0x01u  /* ring-3 app (registry "program")                              */
#define TTOS_APP_F_RUNNING      0x02u  /* ring-3: process alive; built-in: window open                 */

typedef struct ttos_app_entry {
    char     id[16];       /* registry id, NUL-terminated                                  */
    char     title[32];    /* "TT-Code", NUL-terminated                                    */
    uint32_t pid;          /* running ring-3 process, 0 = none or built-in                 */
    uint32_t flags;        /* TTOS_APP_F_*                                                 */
    uint32_t color;        /* dock colour 0xFFRRGGBB                                       */
    uint32_t _pad;
} ttos_app_entry_t;
TTOS_STATIC_ASSERT(sizeof(ttos_app_entry_t) == 64, "ttos_app_entry_t must be 64 bytes");

/* handoff kinds, [target app] (spec rev 10 §7.27). Handoffs never execute anything. */
#define TTOS_HANDOFF_TERM_LINE     1u  /* [term] command line placed in the input line, not run      */
#define TTOS_HANDOFF_SEC_SCAN      2u  /* [sec] "<target>[ <ports>]" fills the scanner, not started   */
#define TTOS_HANDOFF_SETTINGS_TAB  3u  /* [settings] tab name: Darstellung Tastatur TTFS Sicherheit
                                        *            Netzwerk KI System Ueber                       */
#define TTOS_HANDOFF_AI_QUERY      4u  /* [ai] question, asked at once                               */
#define TTOS_HANDOFF_AI_ANSWER     5u  /* [ai] question text[0..split) + answer text[split..len)      */

#define TTOS_HANDOFF_F_PARAMS      0x01u  /* AI_QUERY: use params instead of the defaults            */
#define TTOS_HANDOFF_F_LOG         0x02u  /* AI_QUERY: TT-AI logs "[tt_ai] answer ..." (no content)  */
#define TTOS_HANDOFF_F_COMPLETE    0x04u  /* AI_ANSWER: answer finished, otherwise asked again       */

#define TTOS_HANDOFF_TEXT_MAX      4352u

typedef struct ttos_desk_handoff {
    char             app_id[16];  /* target registry id, NUL-terminated                       */
    uint32_t         kind;        /* TTOS_HANDOFF_*                                           */
    uint32_t         flags;       /* TTOS_HANDOFF_F_*                                         */
    uint32_t         text_len;    /* bytes of UTF-8 text, no NUL                              */
    uint32_t         split;       /* AI_ANSWER: length of the question, else 0                */
    ttos_ai_params_t params;      /* AI_QUERY with TTOS_HANDOFF_F_PARAMS, else zero           */
    uint32_t         from_pid;    /* set by the kernel (0 = desktop)                          */
    uint8_t          _pad[12];
    char             text[TTOS_HANDOFF_TEXT_MAX];
} ttos_desk_handoff_t;
TTOS_STATIC_ASSERT(sizeof(ttos_desk_handoff_t) == 4448, "ttos_desk_handoff_t must be 4448 bytes");

/* TTOS_SYS_SYS_CONFIG operations (spec rev 10 §4.15) */
#define TTOS_CFG_GET             1u  /* buf = ttos_sysconfig_t                            (sysinfo)    */
#define TTOS_CFG_SET_THEME       2u  /* arg = 0 light, 1 dark                             (sys_admin)  */
#define TTOS_CFG_SET_KBD_LAYOUT  3u  /* arg = TTOS_KBD_*                                  (sys_admin)  */
#define TTOS_CFG_SET_IPCFG       4u  /* buf = ttos_ipcfg_t                                (sys_admin)  */
#define TTOS_CFG_SET_AI_ROUTE    5u  /* arg = TTOS_AI_ROUTE_LOCAL/HOST [| TTOS_CFG_PERSIST] (sys_admin) */
#define TTOS_CFG_AI_MODELS       6u  /* buf = ttos_ai_model_t[] -> count                  (sysinfo)    */
#define TTOS_CFG_TTFS_LOCK       7u  /* lock TTFS, show the unlock dialog                 (sys_admin)  */
#define TTOS_CFG_TTFS_PASSWORD   8u  /* kernel popup old/new/repeat         (sys_admin declared)       */
#define TTOS_CFG_VAULT_PASSWORD  9u  /* kernel popup old/new/repeat         (vault declared)           */

#define TTOS_CFG_PERSIST         0x100  /* SET_AI_ROUTE: also store in /system/sandbox.db               */
#define TTOS_KBD_DE              1u
#define TTOS_KBD_US              2u
#define TTOS_IPCFG_DHCP          1u
#define TTOS_IPCFG_STATIC        2u

typedef struct ttos_ipcfg {       /* layout identical to ttnet_ipcfg_t (kernel_rust.h)        */
    uint8_t  mode;                /* TTOS_IPCFG_*                                             */
    uint8_t  prefix_len;          /* STATIC: 1..30                                            */
    uint8_t  persist;             /* 1 = store in /system/sandbox.db                          */
    uint8_t  source;              /* GET: 0 user, 1 cmdline, 2 sandbox.db; ignored on SET     */
    uint8_t  ip[4];
    uint8_t  gateway[4];          /* 0.0.0.0 = no default route                               */
    uint8_t  dns[4];              /* 0.0.0.0 = no DNS server                                  */
} ttos_ipcfg_t;
TTOS_STATIC_ASSERT(sizeof(ttos_ipcfg_t) == 16, "ttos_ipcfg_t must be 16 bytes");

typedef struct ttos_sysconfig {
    uint8_t      dark;            /* 1 = dark theme                                           */
    uint8_t      kbd_layout;      /* TTOS_KBD_*                                               */
    uint8_t      release;         /* 1 = release build                                        */
    uint8_t      stealth;         /* 1 = stealth (RAM-only) mode                              */
    uint8_t      ttfs_unlocked;
    uint8_t      acpi;            /* 1 = ACPI power-off available                             */
    uint8_t      killswitch;      /* 1 = network kill switch on                               */
    uint8_t      ai_route;        /* TTOS_AI_ROUTE_LOCAL / _HOST                              */
    uint32_t     spec_rev;        /* 10                                                       */
    uint32_t     _pad;
    ttos_ipcfg_t ipcfg;
    char         version[16];     /* "1.0.0", NUL-terminated                                  */
} ttos_sysconfig_t;
TTOS_STATIC_ASSERT(sizeof(ttos_sysconfig_t) == 48, "ttos_sysconfig_t must be 48 bytes");

#define TTOS_AI_MODEL_F_DEFAULT  0x01u  /* /models/default, else the first model                  */
#define TTOS_AI_MODEL_F_LOADED   0x02u  /* currently loaded by the engine                         */

typedef struct ttos_ai_model {
    char     name[TTOS_AI_MODEL_NAME_MAX];  /* directory name below /models, NUL-terminated     */
    uint32_t flags;                         /* TTOS_AI_MODEL_F_*                                 */
    uint32_t size_kib;                      /* size of model.bin, rounded up                     */
} ttos_ai_model_t;
TTOS_STATIC_ASSERT(sizeof(ttos_ai_model_t) == 32, "ttos_ai_model_t must be 32 bytes");

/* TTOS_SYS_NET_ADMIN operations (spec rev 10 §4.16), all need sys_admin */
#define TTOS_NETADM_KILLSWITCH   1u  /* arg = 0 off, 1 on                                         */
#define TTOS_NETADM_CONN_ABORT   2u  /* arg = connection id (ttos_net_conn_t.id)                  */
#define TTOS_NETADM_REVOKE       3u  /* arg = pid, buf = uint64_t cap mask, len 8                 */
#define TTOS_NETADM_PROC_CAPS    4u  /* arg = pid, buf = ttos_proc_caps_t                         */

typedef struct ttos_proc_caps {
    uint32_t pid;
    uint32_t _pad;
    uint64_t declared;            /* manifest caps                                            */
    uint64_t granted;             /* currently granted                                        */
    uint64_t denied;              /* declared caps answered with deny (prompt or sandbox.db)  */
} ttos_proc_caps_t;
TTOS_STATIC_ASSERT(sizeof(ttos_proc_caps_t) == 32, "ttos_proc_caps_t must be 32 bytes");
```

**`kernel/include/ttos/abi/win.h`** (wm): Kopfkommentar um ` * Rev 10: TTOS_EV_HANDOFF (spec rev 10 §6.16).` ergänzen. Nach `#define TTOS_EV_OPEN_PATH  11 …` einfügen:

```c
#define TTOS_EV_HANDOFF    12   /* a handoff waits: TTOS_SYS_DESKTOP / TTOS_DESK_TAKE_HANDOFF  */
```

**`kernel/gui/wm.hpp`** (wm):
1. Bei den Includes `#include "ttos/abi/sys.h"` ergänzen.
2. Kommentar von `vault_prompt_open` → `// Kernel-drawn vault/password popup (spec rev 9 §6.14, rev 10 §6.15). mode: 1 access, 2 unlock, 3 setup, 4 vault password change, 5 TTFS password change.`
3. Vor `static void proc_exited(uint32_t pid);` einfügen:

```cpp
    // ---- Rev 10: handoffs & session actions (spec rev 10 §4.13, §4.15, §6.16, §7.27) ----
    // pid 0 only. Built-in target -> apps::app_handoff(); ring-3 target -> stored for its
    // process (started if needed, one slot, newest wins), TTOS_EV_HANDOFF to its first
    // window, window focused. 0, TTOS_ERR_NOENT (unknown app), TTOS_ERR_INVAL (kind not
    // accepted by the app) or the error of launch_ex.
    static int64_t handoff(uint32_t from_pid, const ttos_desk_handoff_t& h);
    // Syscall side: copies h into the desktop queue (max 4 handoffs). 0 or TTOS_ERR_LIMIT.
    static int64_t queue_handoff(uint32_t from_pid, const ttos_desk_handoff_t& h);
    // Copies and clears the stored handoff of pid. 1 = copied, 0 = none.
    static int64_t take_handoff(uint32_t pid, ttos_desk_handoff_t* out);
    // Session actions of TTOS_SYS_SYS_CONFIG, executed by pid 0 in tick_and_render.
    static constexpr uint32_t SESSION_THEME     = 1;   // arg 0 light / 1 dark, REDRAW to user windows
    static constexpr uint32_t SESSION_TTFS_LOCK = 2;   // Vfs::lock() + show_unlock_dialog()
    static int64_t queue_session(uint32_t action, int64_t arg);   // 0 or TTOS_ERR_LIMIT
    // pid of the running process of a ring-3 app, 0 if none or built-in.
    static uint32_t app_pid(const char* app_id);
```

**`kernel/apps/registry.hpp`** (shell_ui): vor `} // namespace ttos::apps` einfügen:

```cpp
// ---- Handoffs to built-in apps (spec rev 10 §7.27), called by wm in pid 0 ----------
// "term" + TTOS_HANDOFF_TERM_LINE: input line prefilled, not executed.
// "sec"  + TTOS_HANDOFF_SEC_SCAN : scanner form filled, scan not started.
// Opens/focuses the app. Returns 0, TTOS_ERR_INVAL (kind not accepted) or TTOS_ERR_NOENT.
int32_t app_handoff(const char* app_id, uint32_t kind, const char* text, size_t len);
```

**`userspace/tt_ui/include/tt_ui.h`** (wm): Kopfkommentar `spec rev 7 §7.6, rev 9 §7.24` → `spec rev 7 §7.6, rev 9 §7.24, rev 10 §7.26`. Kommentar von `ttui_focus` → `/* input, button, list, textbox or editor */`, von `ttui_append_text` → `/* textbox or editor */`. Vor `TTOS_EXTERN_C_END` einfügen:

```c
/* ==== rev 10 additions (spec rev 10 §7.26) ==================================== */

#define TTUI_EDITOR       12
#define TTUI_EDITOR_MAX   49152u     /* bytes of text (= TTOS_FILE_MAX)                  */

#define TTUI_ED_READONLY  0x01u
#define TTUI_ED_WRAP      0x02u      /* soft wrap, only together with TTUI_ED_READONLY    */
#define TTUI_ED_NO_GUTTER 0x04u      /* no line-number column                             */

#define TTUI_LANG_NONE    0u
#define TTUI_LANG_PY      1u
#define TTUI_LANG_JS      2u         /* also TypeScript                                   */
#define TTUI_LANG_C       3u         /* also C++                                          */
#define TTUI_LANG_RS      4u
#define TTUI_LANG_TTSH    5u

#define TTUI_HL_TEXT      0u         /* highlight classes, one per byte                   */
#define TTUI_HL_KEYWORD   1u
#define TTUI_HL_STRING    2u
#define TTUI_HL_COMMENT   3u
#define TTUI_HL_NUMBER    4u
#define TTUI_HL_PREPROC   5u
#define TTUI_HL_ACCENT    6u

#define TTUI_WATCH_MAX    8

/* classes[0..len) is preset to TTUI_HL_TEXT; len <= 1024 */
typedef void (*ttui_highlight_fn)(const char* line, size_t len, uint8_t* classes, void* user);
/* level-triggered; revents = TTOS_POLL_* bits; NVAL removes the watch after the call */
typedef void (*ttui_watch_fn)(int32_t watch_id, uint32_t revents, void* user);

/* editor */
ttui_id_t ttui_add_editor(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height,
                          uint32_t flags, ttui_event_fn on_change, void* user);
int64_t   ttui_editor_set_text(ttui_window_t* win, ttui_id_t id, const char* text, size_t len);
int64_t   ttui_editor_get_text(const ttui_window_t* win, ttui_id_t id, char* buf, size_t cap); /* full length */
int64_t   ttui_editor_insert(ttui_window_t* win, ttui_id_t id, const char* text, size_t len);
int64_t   ttui_editor_set_cursor(ttui_window_t* win, ttui_id_t id, int32_t line, int32_t col);
int64_t   ttui_editor_get_cursor(const ttui_window_t* win, ttui_id_t id, int32_t* line, int32_t* col);
int64_t   ttui_editor_line_count(const ttui_window_t* win, ttui_id_t id);
int64_t   ttui_editor_set_flags(ttui_window_t* win, ttui_id_t id, uint32_t flags);
int64_t   ttui_editor_set_language(ttui_window_t* win, ttui_id_t id, uint32_t lang);
int64_t   ttui_editor_set_highlighter(ttui_window_t* win, ttui_id_t id, ttui_highlight_fn fn, void* user);
int64_t   ttui_editor_modified(const ttui_window_t* win, ttui_id_t id);                /* 1 / 0 */
int64_t   ttui_editor_set_modified(ttui_window_t* win, ttui_id_t id, bool modified);
int64_t   ttui_editor_scroll_to_end(ttui_window_t* win, ttui_id_t id);

/* built-in highlighter (TTUI_LANG_*), fills classes[0..len); 0 */
int64_t   ttui_highlight_line(uint32_t lang, const char* line, size_t len, uint8_t* classes);

/* extra NET_POLL sources of ttui_pump/ttui_run: TTOS_POLL_SOCKET or TTOS_POLL_AI */
int32_t   ttui_watch(uint32_t kind, int64_t handle, uint32_t events, ttui_watch_fn fn, void* user);
int64_t   ttui_unwatch(int32_t watch_id);
```

**`userspace/runtimes/quickjs/port/qjs_port.h`** (sched_abi): direkt nach der Deklaration von `qjs_cancel_event_sources_for` einfügen:

```c
/* One iteration of the main loop for blocking callers such as tt_ui Window.run()
 * (spec rev 10 §7.32): runs jobs and due JS timers, waits at most max_wait_ms
 * (-1 = until something happens) on TT-UI windows/timers, JS timers and event
 * sources, dispatches what became ready. Returns 1 if anything ran, 0 on timeout,
 * -1 if nothing is left to wait for. Not from a callback of the loop itself. */
int     qjs_loop_step(JSContext* ctx, int64_t max_wait_ms);
```

**`userspace/libttos/include/ttos.h`** (kernel_core): Kopfkommentar `spec rev 9 §10` → `spec rev 10 §10`. Nach dem Block `events, ring-3 network tools, administration` einfügen:

```c
/* ---- configuration, network administration, handoffs (spec rev 10 §4.13, §4.15, §4.16) -- */
int64_t ttos_sys_config(uint32_t op, int64_t arg, void* buf, size_t len);
int64_t ttos_cfg_get(ttos_sysconfig_t* out);
int64_t ttos_net_admin(uint32_t op, int64_t arg, void* buf, size_t len);
int64_t ttos_desk_list_apps(ttos_app_entry_t* out, size_t max);              /* count */
int64_t ttos_desk_handoff(const ttos_desk_handoff_t* h);
int64_t ttos_desk_take_handoff(ttos_desk_handoff_t* out);                     /* 1 taken, 0 none */
```

**Semantik der Wrapper** (kernel_core): `ttos_cfg_get(out)` = `ttos_sys_config(TTOS_CFG_GET, 0, out, 48)`. `ttos_desk_list_apps` übergibt `len = max × 64`. `ttos_desk_handoff`/`take_handoff` übergeben `len = sizeof(ttos_desk_handoff_t)`. `ttos_desk_handoff(NULL)` → `FAULT` ohne Syscall. Alle liefern den rohen Rückgabewert.

---

## 11. Integration, Test & Abnahme

### 11.1 Ablauf nach der Welle

1. `python scripts/build_iso.py --test` (Referenzprüfung, Lauf A + Lauf B)
2. `python scripts/build_iso.py --test --stealth`
3. `python scripts/build_iso.py --release`

Fehlerzuordnung wie Rev 9 §11.1. Zusätzlich: `TTOS_CONFIG`, `TTOS_NET_ABORT`, `TTOS_SB_REVOKE`, `NOSYS`/`INVAL` bei 64/65, `DESKTOP` 9–11, `qjs_loop_step`, `[pyui]` → sched_abi. Editor, Watches, `TTOS_HANDOFF`, Passwort-Popups, `.ttsh`-Regel, `[jsui]` → wm. `[tt_code]`, `[tt_ai]`, Selftest 49–56, `admintest`, Handoff-Empfänger in TT-Term/TT-Sec/Launcher → shell_ui. `[tt_settings]`, `TTOS_NET_KILLSWITCH on=0` → rust_drivers. Auslöser, Timeouts, Prüfung des TT-AI-Streams → kernel_core.

### 11.2 QEMU & Host-Harness (Owner kernel_core in `build_iso.py`)

Wie Rev 9 §11.2, geändert: **Gesamt-Timeouts** bis `TTOS_USER_OK`/`_FAIL`: Lauf A (normal und stealth) **660 s**, Lauf B **300 s**. Danach wie bisher 45 s für das Ausschalten.

**Neue Host-Prüfung „TT-AI-Stream“** (Lauf A normal und stealth, nach dem Lauf): erste Zeile mit `[tt_ai] answer ` parsen. Erwartet `route=local`, `bytes=164` (= Länge des Referenztexts aus §11.8), `fnv=` = FNV-1a-32 (§7.29 Nr. 6) über die Referenz-Bytes (aus `llm_ref.py`/§11.8), `chunks ≥ 2`. Ausgabe `[TTOS][PASS] tt_ai stream: bytes=164 fnv=<x> chunks=<n>` bzw. `[TTOS][FAIL] tt_ai stream: <grund>` (Lauf rot).

### 11.3 Erwartete Marker & Pflichtzeilen (Owner der Prüfung: kernel_core)

**Lauf A – Marker:** wie Rev 9 §11.3 (Reihenfolge unverändert).

**Lauf A – Pflichtzeilen** (beliebige Reihenfolge, vor `TTOS_USER_OK`), zusätzlich zu Rev 9 §11.3, **beide Modi**:
- `[selftest] 49 sys_m7c ok`, `[selftest] 50 tt_ui_editor ok`, `[selftest] 51 ui_ext ok`, `[selftest] 52 admin ok`, `[selftest] 53 tt_ai_stream ok`, `[selftest] 54 tt_code ok`, `[selftest] 55 tt_settings ok`, `[selftest] 56 vault_passwd skip`
- `[admintest] deny ok`, `[admintest] allow ok`, `[admintest] ttfs ok`
- `cap=sys_admin result=deny`, `cap=sys_admin result=allow`, `cap=fs_read result=allow`
- `TTOS_CONFIG theme=dark by=`, `TTOS_CONFIG kbd=us by=`, `TTOS_NET_KILLSWITCH on=0 by=`, `TTOS_SB_REVOKE pid=`
- `[pyui] ok`, `[jsui] ok`, `[jsui] run_async ok`
- `TTOS_APP_OPEN id=ai pid=`, `TTOS_APP_WINDOW id=ai pid=`, `[tt_ai] ready`, `[tt_ai] answer route=local`, `app=tt_ai caps=0x64e`
- `TTOS_APP_OPEN id=code pid=`, `TTOS_APP_WINDOW id=code pid=`, `[tt_code] ready path=/tmp/m7c_run.py`, `[tt_code] saved path=/tmp/m7c_run.py`, `[tt_code] run path=/tmp/m7c_run.py`, `[m7c] run ok`, `app=tt_code caps=0x24e`
- `TTOS_APP_OPEN id=settings pid=`, `TTOS_APP_WINDOW id=settings pid=`, `[tt_settings] ready tab=Darstellung`, `[tt_settings] tab=KI`, `app=tt_settings caps=0x442`
- **nur normal:** `[admintest] ttfs ok changed=2`, `mode=ttfs_change result=allow tries=1`, `TTOS_CONFIG ttfs_password by=`
- **nur stealth:** `[admintest] ttfs ok stealth`

**Lauf B – Marker:** wie Rev 9 §11.3 (unverändert).

**Lauf B – Pflichtzeilen** (vor `TTOS_USER_OK`), zusätzlich zu Rev 9: `[selftest] 49 sys_m7c skip` … `[selftest] 55 tt_settings skip` (alle sieben), `[selftest] 56 vault_passwd ok`, `app=selftest mode=vault_change result=allow tries=1`, `TTOS_CONFIG vault_password by=`.

**Verboten in allen Läufen** (zusätzlich zu Rev 9 §11.3): `[tt_code] FAIL`, `[tt_ai] FAIL`, `[tt_ai] answer error=`, `[tt_settings] FAIL`, `[admintest] FAIL`, `[pyui] FAIL`, `[jsui] FAIL`, `TTOS_HANDOFF_FAIL`.

**Lauf B, weiterhin verboten:** `TTOS_PROMPT ` (Tresor-/Passwort-Popups loggen `TTOS_VAULT_PROMPT…` und sind erlaubt), `TTOS_PROC_PREGRANT`, `TTOS_PROC_SYSGRANT`.

**Erlaubt:** `TTOS_PROC_EXIT pid=<n> code=-9` für alle `tt_*`-Apps und `python` beim Herunterfahren, `TTOS_APP_EXIT id=`.

**Release-Smoke** (§11.7): unverändert.

### 11.4 Prüfumfang von `selftest` (Owner shell_ui)

Format und Prüfungen 1–48 **unverändert** (Rev 9 §11.4). **Ausführungsreihenfolge (neu, normativ):**

- **Normalmodus:** `1–33`, `41, 42, 43, 44, 45`, **`49, 50, 51, 52`**, `34, 35, 36(skip), 37(skip), 38, 39, 40, 46, 47`, **`53, 55, 54`**, `48(skip)`, **`56(skip)`**. Begründung: 51 braucht Netz (vor dem Kill-Switch in 34), 52 schaltet Layout und Theme vor 46 zurück, 54 zuletzt, damit TT-Code das jüngste Fenster mit Fokus ist.
- **`persist=2`:** `1–35 skip`, `36, 37, 40`, `48`, **`56`**, dazu `38, 39, 41–47, 49–55` als `skip`.

| Nr | Name | Prüfung |
|---|---|---|
| 49 | `sys_m7c` | a) `ttos_syscall0(66)` = `NOSYS`. b) `ttos_cfg_get(&c)` = 0, `c.spec_rev == 10`, `c.kbd_layout == TTOS_KBD_DE`, `c.ttfs_unlocked == 1`, `c.release == 0`, `c.version` = `"1.0.0"`. c) `ttos_sys_config(SET_THEME, 1, NULL, 0)` = `PERM` (kein Popup), `ttos_sys_config(TTFS_PASSWORD, 0, NULL, 0)` = `PERM`, `ttos_sys_config(99, 0, NULL, 0)` = `INVAL`, `ttos_sys_config(SET_THEME, 7, NULL, 0)` = `INVAL`. d) `ttos_net_admin(KILLSWITCH, 0, NULL, 0)` = `PERM`, `ttos_net_admin(99, …)` = `INVAL`. e) `ttos_desk_list_apps(a, 16)` = 7, ids in Reihenfolge `term code files sec ai monitor settings`, `PROGRAM` genau bei `code files ai monitor settings`. f) `ttos_desk_take_handoff(&h)` = 0. Handoff `{app "nope"}` = `NOENT`, `{app "ai", kind 99}` = `INVAL`, `{app "term", kind AI_QUERY}` = `INVAL`, `{app "settings", SETTINGS_TAB, "Foo"}` = `INVAL`. g) `ttos_sys_config(AI_MODELS, 0, m, 16 × 32)` ≥ 1, ein Eintrag `stories260K` mit `DEFAULT`. Handoff-Structs in `.bss`. |
| 50 | `tt_ui_editor` | Fenster 480 × 320. Editor (Flags 0) ≥ 1. `set_text("def f():\n    return '\xc3\xa4'\n# x")` → `line_count == 3`, `get_text` gleich. `set_cursor(1, 4)` → `get_cursor == (1, 4)`. `insert("x")` → Länge + 1, `modified == 1`. `ttui_set_selection(0, 3)` + `insert("fn")` → Text beginnt mit `fn f`. `ttui_highlight_line(PY, "def f(): # c", 12, cls)` → `cls[0..2] == KEYWORD`, `cls[4] == TEXT`, `cls[9..11] == COMMENT`. `ttui_highlight_line(JS, "let s = \"a\";", 12, cls)` → `cls[0..2] == KEYWORD`, `cls[8..10] == STRING`. Eigener Callback (zählt Aufrufe) setzen, `ttui_pump(0)` → Zähler ≥ 1. Einfügen von 49153 Byte → `TOOBIG`, Länge unverändert. `ttui_editor_set_flags(WRAP)` = `INVAL`. `ttui_watch(SOCKET, 999, IN, cb)` ≥ 1, `ttui_pump(0)` → `cb` einmal mit `NVAL`, danach `ttui_unwatch(id)` = `NOENT`. `ttui_watch(7, …)` = `INVAL`. Fenster schließen. |
| 51 | `ui_ext` | `python /share/python/ui_ext_test.py` (60 s) Status 0, dann `qjs /share/js/ui_ext_test.js <echo_port>` (60 s) Status 0. |
| 52 | `admin` | `admintest deny` (60 s) Status 0, `admintest allow` (90 s) Status 0, `admintest ttfs` (120 s) Status 0. Popups bedient die Harness (§11.9). |
| 53 | `tt_ai_stream` | a) `ttos_ai_info(&i)`, `i.local_state ≠ NONE`, `r0 = i.local_requests`. b) Handoff `{app "ai", AI_QUERY, flags PARAMS|LOG, text "Once upon a time", params route LOCAL, max_tokens 60, temperature_milli 0, top_p_milli 0, seed 1, model "stories260K"}` = 0. c) bis 20 s Fenster mit `app_id "ai"` (`LIST_WINDOWS`). d) bis 180 s warten, bis `local_requests > r0` und `local_state ∉ {STARTING, BUSY}`. e) 1000 ms schlafen. Ausgabe `[selftest] 53 tt_ai_stream ok ai=<pid>`. Die Antwort prüft die Harness (§11.2). |
| 55 | `tt_settings` | `ttos_desk_launch("settings", NULL)` = 0, bis 20 s Fenster `app_id "settings"`. Handoff `{settings, SETTINGS_TAB, "KI"}` = 0. 2000 ms schlafen. `[selftest] 55 tt_settings ok settings=<pid>`. |
| 54 | `tt_code` | a) `/tmp/m7c_run.py` schreiben: `import ttos\nttos.log("[m7c] run ok")\n`. b) `ttos_desk_launch("code", "/tmp/m7c_run.py")` = 0. c) bis 60 s alle 500 ms lesen, bis der Inhalt = alter Inhalt + `"\n# \xc3\xa4\xc3\xb6"` ist (Harness tippt und speichert). d) bis 60 s alle 200 ms `ttos_proc_list`: ein Prozess `python` muss erscheinen und danach wieder verschwinden. Ausgabe `[selftest] 54 tt_code ok code=<pid>`. Fehler `[selftest] 54 tt_code FAIL <schritt>`. |
| 56 | `vault_passwd` | Nur `persist=2`, nach 48. a) `ttos_fs_ctl(VAULT_STATE)` = `LOCKED`. b) `ttos_sys_config(VAULT_PASSWORD, 0, NULL, 0)` → Popup `vault_change` (Harness) → 0. c) `FS_CTL VAULT_LOCK` = 0. d) `ttos_open("/home/vault/m7.txt", READ)` → Popup `unlock` (Harness tippt das **neue** Passwort) → fd ≥ 3, Inhalt `TTOS-VAULT-M7\n`. e) `VAULT_LOCK` = 0. |

**`admintest`** (shell_ui, `userspace/apps/admintest/`), Ausgaben über `stdout` (hat `console`), Fehler `[admintest] FAIL <befehl> <schritt>` und Exit 1:
- `admintest deny`: `ttos_sys_config(SET_THEME, 1, …)` → Popup (Harness `Esc`) → `PERM`. `ttos_net_admin(KILLSWITCH, 1, …)` → `PERM` **ohne** neues Popup. `[admintest] deny ok`.
- `admintest allow`: `g = ttos_cfg_get`. `SET_THEME(1)` → Popup (Harness `Alt+E`) → 0; nach ≤ 2 s (alle 100 ms) `ttos_cfg_get().dark == 1`; `SET_THEME(g.dark)` = 0. `SET_KBD_LAYOUT(US)` = 0, `kbd_layout == US`, `SET_KBD_LAYOUT(DE)` = 0. `SET_AI_ROUTE(g.ai_route)` = 0 (ohne `PERSIST`), `SET_AI_ROUTE(9)` = `INVAL`. `SET_IPCFG({STATIC, prefix 0, ip 10.0.2.15})` = `INVAL`. `NET_ADMIN KILLSWITCH(1)` = 0, `ttos_net_info().killswitch == 1`, `KILLSWITCH(0)` = 0, `killswitch == 0`. `CONN_ABORT(0xFFFFFF)` = `NOENT`. `PROC_CAPS(getpid())` = 0 mit `SYS_ADMIN` in `declared` und `granted`. `PROC_CAPS(999)` = `SRCH`, `PROC_CAPS(0)` = `PERM`. `REVOKE(getpid(), NET)` = 0, danach `ttos_net_socket(TCP)` = `PERM`. `REVOKE(0, NET)` = `PERM`. `[admintest] allow ok`.
- `admintest ttfs`: `ttos_cfg_get().stealth == 1` → `TTFS_PASSWORD` = `PERM` (kein Popup) → `[admintest] ttfs ok stealth`. Sonst `TTFS_PASSWORD` → Popup (Harness: `ttos` → `ttos-m7c`) → 0, nochmals → Popup (Harness: `ttos-m7c` → `ttos`) → 0 → `[admintest] ttfs ok changed=2`.

**`/share/python/ui_ext_test.py`** (shell_ui), Ausgabe `[pyui] ok` bzw. `[pyui] FAIL <schritt>` + Exit 1: Fenster `resizable=True`. Liste mit 2 Spalten, 20 Zeilen (`data = i`, Zelle 1 = `str(20 - i)`), `sort(1, True)` → `get_data(0) == 19`, `count() == 20`, `select(3)`, `selected() == 3`. Tabs `["A", "B"]`, Label mit `set_parent(tabs, 1)`, `set_value(1)`, `get_value() == 1`. Scroll `set_content(1000)`, `scroll_to(300)`, `get_value() == 300`. Editor `set_text("def f():\n    pass\n")`, `line_count() == 3`, `set_language(LANG_PY)`, `set_cursor(1, 4)`, `insert("x")`, `get_text() == "def f():\n    xpass\n"`, `modified()`. Input `"häl"`, `set_selection(1, 2)`, `get_selection() == (1, 2)`. `add_menu_button` liefert ein Widget. `confirm(…, cb)` ok, zweiter Dialog → `OSError` mit −18, `close()` → `cb(-1)` wurde gerufen.

**`/share/js/ui_ext_test.js`** (shell_ui), Argument `<echo_port>`: dieselben Schritte → `[jsui] widgets ok`. Dann **run_async**: neues Fenster, `socket.connect_async("10.0.2.2", port, 5000)` → Banner per `recv_text_async` bis `\n` = `TTOS-ECHO 1\n` → Socket schließen → Fenster schließen; Schutz-Timer 15 s schließt das Fenster ebenfalls. `win.run()` kehrt zurück, Banner korrekt → `[jsui] run_async ok`. Am Ende `[jsui] ok`, Fehler `[jsui] FAIL <schritt>` + Exit 1.

### 11.5 `fpustress`, 11.7 Release-Smoke, 11.8 Referenzwerte

unverändert (Rev 9). §11.8 liefert zusätzlich die Referenz für §11.2 (TT-AI-Stream).

### 11.6 Manuelle Checkliste (nach bestandenem `--test`)

Offene Punkte aus Rev 9 §11.6 bleiben. **Neu in M7c** (mit `--run`):
- [ ] Dock: TT-Code, TT-AI, TT-Settings starten als Prozesse (sichtbar in TT-Monitor), zweiter Klick fokussiert.
- [ ] TT-Code: Datei öffnen (Dialog), Umlaute tippen, Auswahl mit Shift, `Ctrl+C/V`, Speichern unter, `F5` auf `.py` (TT-Term startet), auf `.ttsh` (Zeile vorbereitet, Enter startet), Schließen mit Rückfrage.
- [ ] TT-AI: Frage lokal (Stream sichtbar, `Stopp`), `oeffne files`, `suche hallo`, `dunkel` (Popup), Code-Block → TT-Code.
- [ ] Spotlight: Frage → „In TT-AI weiter“ übergibt Frage und Antwort.
- [ ] TT-Settings: alle Reiter, Theme/Layout (Popup einmal), TTFS-Passwort ändern und zurück, Tresor-Passwort ändern, Kill-Switch aus, IPv4 statisch, KI-Route dauerhaft.
- [ ] `qjs /share/js/examples/ui_liste.js`, `python /share/python/examples/ui_liste.py`.

### 11.9 Tastatur-Skript der Harness (Owner kernel_core)

Mechanik wie Rev 9 §11.9. **Erweitert:** Ein Auslöser hat eine **Liste von Teilstrings**, die alle in derselben Serial-Zeile vorkommen müssen, und die Vorkommensnummer k bezieht sich auf Zeilen, die alle Teilstrings enthalten.

**Lauf A normal** (in dieser Reihenfolge erwartet):

| # | Auslöser (Teilstrings, Vorkommen) | Tasten |
|---|---|---|
| 1 | `TTOS_PROMPT_OPEN` + `cap=net_raw`, 1 | `esc` |
| 2 | `TTOS_PROMPT_OPEN` + `cap=net_raw`, 2 | `alt-e` |
| 3 | `TTOS_PROMPT_OPEN` + `app=admintest` + `cap=sys_admin`, 1 | `esc` |
| 4 | `TTOS_PROMPT_OPEN` + `app=admintest` + `cap=sys_admin`, 2 | `alt-e` |
| 5 | `TTOS_VAULT_PROMPT_OPEN` + `mode=ttfs_change`, 1 | `t t o s tab t t o s slash m 7 c tab t t o s slash m 7 c ret` |
| 6 | `TTOS_VAULT_PROMPT_OPEN` + `mode=ttfs_change`, 2 | `t t o s slash m 7 c tab t t o s tab t t o s ret` |
| 7 | `[kbd] ready`, 1 | wie Rev 9 §11.9 |
| 8 | `[tt_code] ready path=/tmp/m7c_run.py`, 1 | `ctrl-end ret backslash spc apostrophe semicolon ctrl-s` (DE: `backslash` = `#`, ergibt `\n# äö`) |
| 9 | `[tt_code] saved path=/tmp/m7c_run.py`, 1 | `f5` |
| 10 | `TTOS_PROMPT_OPEN` + `app=python` + `cap=fs_read`, 1 | `alt-e` |

**Lauf A stealth:** Auslöser 1–4 und 7–10 (keine Passwort-Popups).

**Lauf B:**

| # | Auslöser | Tasten |
|---|---|---|
| 1 | `TTOS_VAULT_PROMPT_OPEN` + `mode=access`, 1 | `t r e s o r slash t e s t ret` |
| 2 | `TTOS_VAULT_PROMPT_OPEN` + `mode=unlock`, 1 | `esc` |
| 3 | `TTOS_VAULT_PROMPT_OPEN` + `mode=vault_change`, 1 | `t r e s o r slash t e s t tab t r e s o r slash m 7 c tab t r e s o r slash m 7 c ret` |
| 4 | `TTOS_VAULT_PROMPT_OPEN` + `mode=unlock`, 2 | `t r e s o r slash m 7 c ret` |

`verify_key_scripts()` (Start von `--test`) prüft zusätzlich mit dem Host-Modell von §5.14: Auslöser 5/6 ergeben `ttos`, `ttos-m7c`; Lauf-B-Auslöser 3/4 ergeben `tresor-test`, `tresor-m7c`; Auslöser 8 ergibt als Text `\n# äö` (`ret`, `#`, Leerzeichen, `ä`, `ö`). Ergebniszeile wie Rev 9 (`[TTOS][PASS] keys: <n> triggers fired`).

---

## 12. Ownership

### 12.1 FROZEN (nur der Architekt ändert)

| Datei | Umfang | M7c |
|---|---|---|
| `kernel/include/ttos/abi/syscall.h` | komplett | **ändert sched_abi wörtlich** (§10.12: 64, 65, COUNT 66) |
| `kernel/include/ttos/abi/sys.h` | komplett | **ändert sched_abi wörtlich** (§10.12) |
| `kernel/include/ttos/abi/win.h` | komplett | **ändert wm wörtlich** (`TTOS_EV_HANDOFF`) |
| `kernel/include/ttos/abi/{types,fs,proc,ai,net,caps}.h`, `kernel_rust.h` | komplett | unverändert |
| `kernel/gui/wm.hpp` | komplett | **ändert wm wörtlich** (§10.12) |
| `kernel/apps/registry.hpp` | komplett | **ändert shell_ui wörtlich** (`app_handoff`) |
| `userspace/tt_ui/include/tt_ui.h` | komplett | **ändert wm wörtlich** (§10.12) |
| `userspace/runtimes/quickjs/port/qjs_port.h` | komplett | **ändert sched_abi wörtlich** (`qjs_loop_step`) |
| `userspace/libttos/include/ttos.h` | komplett | **ändert kernel_core wörtlich** (§10.12) |
| `kernel/drivers/keyboard.hpp`, `kernel/power/power.hpp`, `kernel/gui/ui.hpp`, `kernel/proc/proc.hpp`, `kernel/fs/{sbdb,vfs,initrd}.hpp`, übrige aus Rev 9 §12.1 | wie Rev 9 | unverändert |
| `docs/**`, `PLAN.md`, diese Datei, Archive Rev 5–9 | komplett | – |

### 12.2 Schreibrechte pro Worker (exklusiv)

**kernel_core:** wie Rev 9 §12.2; neu `userspace/libttos/src/config.c` (Wrapper §10.12).

**sched_abi:** wie Rev 9 §12.2; neu **`kernel/syscall/sys_config.cpp`**, `sys.h`/`syscall.h`/`qjs_port.h` nur nach §10.12, `userspace/runtimes/micropython/port/modtt_ui.c` (Python-`tt_ui`, war schon sched_abi), `quickjs/port/loop.c`.

**rust_drivers:** wie Rev 9 §12.2; neu **`userspace/apps/tt_settings/**`**.

**wm:** wie Rev 9 §12.2 (`kernel/gui/**`, `userspace/tt_ui/**`, `quickjs/port/mod_tt_ui.c`, `win.h` nur nach Spec); neu z. B. `userspace/tt_ui/src/ttui_editor.c`, `ttui_highlight.c`.

**shell_ui:** wie Rev 9 §12.2 (`kernel/apps/**`, `userspace/apps/**` außer `mathtest/`, `uidemo/`, **`tt_settings/`**, `userspace/share/**` außer `share/js/tests/**`); neu **`userspace/apps/tt_code/**`**, **`userspace/apps/tt_ai/**`**, **`userspace/apps/admintest/**`**, Share-Dateien §7.4. **Löscht** `kernel/apps/code/**`, `kernel/apps/ai/**`, `kernel/apps/settings/**`.

Niemand schreibt in M7c in `rust_modules/**` (außer rust_drivers bei einem echten Fehler nach R23), `userspace/tt_ai/`, `docs/`, `.agents/prompts/`, `agent_pipeline.py`. Ausnahmen mit Vertrag: `Wm::*` (wm, genutzt von sched_abi und shell_ui), `apps::app_handoff` (shell_ui, genutzt von wm), `Keyboard::set_layout`/`layout` (kernel_core, genutzt von sched_abi), `power::acpi_available`, `ModelStore` (sched_abi).

### 12.3 Abhängigkeiten zur Link-Zeit

| Konsument | benötigt von |
|---|---|
| kernel_core (libttos) | sched_abi (`syscall.h`, `sys.h`) |
| kernel_core (Harness) | shell_ui (Selftest-Marker, `admintest`, Share-Skripte, Apps), rust_drivers (`tt_settings`), sched_abi (`llm_ref` unverändert) |
| sched_abi (Kernel) | wm (`queue_handoff`, `take_handoff`, `queue_session`, `app_pid`, `vault_prompt_open` Modi 4/5, `prompt_state`, `list_windows`, `is_dark`), kernel_core (`Keyboard`, `power::acpi_available`), rust_drivers (bestehende A.1–A.6b) |
| sched_abi (`qjs.elf`, `python.elf`) | wm (TT-UI §7.26, `mod_tt_ui.c`), kernel_core (libttos) |
| wm (Kernel) | shell_ui (`apps::app_handoff`, `AppInfo.program`), rust_drivers (`Vfs::change_password`, `vault_change_password`, `lock`) |
| wm (`mod_tt_ui.c`) | sched_abi (`qjs_loop_step`) |
| shell_ui (Kernel) | wm (`Wm::handoff`) |
| shell_ui, rust_drivers (Ring 3) | kernel_core (neue `ttos_*`), wm (TT-UI §7.26) |

---

## 13. Arbeitspakete M7c

### 13.0 Definition of Done (für alle Pakete)

1. Alle Symbole der Checkliste sind implementiert und signaturgleich mit den FROZEN-Headern.
2. Selbstprüfung (§2.5) für **jede** geänderte oder neue Datei grün, ohne Warnungen aus `-Wall -Wextra` in eigenem Code, Kernel mit `-Wframe-larger-than=2048`.
3. Keine Datei außerhalb der eigenen Ownership verändert, außer den wörtlichen FROZEN-Änderungen aus §12.1. Keine weak-Symbole, keine Platzhalter.
4. Die eigenen Marker und Pflichtzeilen werden exakt so geloggt (§4.13–§4.16, §6.15, §6.16, §7.28–§7.30, §9.11, §11.3, §11.4). Ring-3-Statuszeilen über `ttos_log` (§0.4.11).
5. Kein Regress gegenüber M7b (§0.4.8). Regeln §0.4.11 eingehalten.
6. Abschlussbericht nach §0.4.7, Klarstellungen und CRs in `.agents/state/cr_<worker>.md` (Abschnitt „M7c“).

M5a–M7b sind abgeschlossen. Die dort genannten Symbole bestehen und behalten ihre Signaturen (außer den in §10.12 genannten Erweiterungen).

### 13.1 `kernel_core`: libttos, Harness

1. **Zuerst:** `ttos.h` nach §10.12.
2. **libttos:** `src/config.c` mit den sechs Wrappern (Semantik §10.12).
3. **`main.cpp`:** `TTOS_BUILD … spec=10`.
4. **`build_iso.py`:** Timeouts 660/300 s (§11.2), Auslöser mit Teilstring-Listen und die neuen Tastenfolgen (§11.9) inkl. `verify_key_scripts`-Erweiterung, Pflichtzeilen/Verbote je Modus (§11.3), Host-Prüfung TT-AI-Stream (FNV-1a-32 über die Referenz-Bytes, §11.2), Release: `spec=10`, Pflichtliste `tt_code`/`tt_ai`/`tt_settings`, Ausschlüsse `admintest`, `ui_ext_test.{py,js}` (§2.9).
5. **Eigene Prüfung:** `main.cpp` Syntaxprüfung (dev/release), libttos nach `<TEMP>` + Testprogramm mit allen sechs Wrappern (`llvm-nm`), `python -m py_compile scripts/build_iso.py`, Host-Selbsttest: Auslöser mit mehreren Teilstrings und Vorkommen (synthetisches Log, auch Zeilen mit nur einem der Teilstrings), Tastentexte nach §11.9, Pflicht-/Verbotslisten je Modus (keine Pflichtzeile trifft ein Verbot; `[tt_ai] answer route=local` vs. Verbot `[tt_ai] answer error=`), FNV-Prüfung gegen ein synthetisches Log (Treffer + 3 Negativfälle), Release-Listen.

**Symbole:** `ttos_sys_config`, `ttos_cfg_get`, `ttos_net_admin`, `ttos_desk_list_apps`, `ttos_desk_handoff`, `ttos_desk_take_handoff`; Python: erweiterte `KeyTrigger` (Teilstring-Liste), Prüffunktion TT-AI-Stream, erweiterte Listen.

### 13.2 `sched_abi`: Syscalls 64/65, DESKTOP 9–11, Python-`tt_ui`, `qjs_loop_step`

1. **Zuerst:** `syscall.h`, `sys.h`, `qjs_port.h` wörtlich nach §10.12.
2. **`sys_config.cpp`:** `SYS_CONFIG` (§4.15) und `NET_ADMIN` (§4.16), Dispatcher 64/65, `static_assert(TTOS_SYS_COUNT == 66)`, `static_assert` Layout `ttos_ipcfg_t` ↔ `ttnet_ipcfg_t`, Reihenfolge op → Argumente → Cap. Passwort-Ops mit Neustart-Kontext (Popup-id) nach E7/E21.
3. **`sys_admin.cpp`:** `DESKTOP` 9–11 (§4.13) mit Handoff-Prüfung nach Tabelle §7.27 (statische Tabelle im Kernel), `kmalloc`-Puffer.
4. **QuickJS:** `qjs_loop_step` in `loop.c`, `qjs_loop_run` darauf umstellen (§7.32). **MicroPython:** `modtt_ui.c` nach §7.31.
5. **Eigene Prüfung:** Header einzeln (C11 und C++), Kernel-Syntaxprüfung (`sys_config.cpp`, `sys_admin.cpp`, `syscall.cpp`) mit `-Wframe-larger-than=2048`, `qjs.elf` und `python.elf` in `<TEMP>` testlinken (braucht wm §7.26), Python-`tt_ui` gegen §7.31 (Liste der Methoden).

**Symbole:** Dispatcher 64/65, `sys_sys_config`, `sys_net_admin` (Namen frei, ein Einstieg je Syscall), DESKTOP 9–11, `qjs_loop_step`, Python `Window(…, resizable)`, `add_list`, `add_tabs`, `add_scroll`, `add_menu_button`, `add_editor`, `popup_menu`, `file_dialog`, `confirm`, `input_dialog`, `on_resize`, Widget-Methoden §7.31.

### 13.3 `rust_drivers`: TT-Settings in Ring 3

1. **`/bin/tt_settings.elf`** nach §7.21/§7.30 mit `app.manifest` (§7.4). Große Structs (`SB_DB`-Liste 32 × 344 Byte, Modelle) in `.bss`.
2. **Prüfung der Rust-Seite (ohne Änderung erwartet):** `ttnet_set_killswitch(false, pid)` loggt `TTOS_NET_KILLSWITCH on=0 by=<pid>` (R23). `ttsb_resolve(pid, bit, false)` auf ein erteiltes Bit führt zu `ttsb_check == DENY` für die Lebensdauer des Prozesses. `ttfs_rust_change_password`/`…vault_change_password` lassen den Zustand korrekt. Abweichung → minimaler Fix in `rust_modules` und Eintrag in `cr_rust_drivers.md`.
3. **Eigene Prüfung:** `tt_settings` nach `<TEMP>` übersetzen und gegen libttos + TT-UI + libm linken (braucht kernel_core und wm, §0.4.9), Grant-Maske `0x442` aus dem Manifest nachrechnen; `cargo check` nur, falls Nr. 2 eine Änderung brauchte.

**Symbole:** `main` in `tt_settings`, Reiter-Funktionen nach §7.30 (Namen frei).

### 13.4 `wm`: Editor, Watches, Handoff-Ablage, Passwort-Popups, JS-`tt_ui`

1. **Zuerst:** `win.h`, `wm.hpp`, `tt_ui.h` nach §10.12.
2. **TT-UI:** `TTUI_EDITOR`, `ttui_highlight_line` (Regeln aus `code_app.cpp`, vor dessen Löschung übernehmen), Watches in `ttui_pump`, `ttui_focus`/`ttui_append_text`/`ttui_set_text`/`ttui_get_text`/Auswahl/Clipboard für den Editor, Dialog-Schließen mit dem Elternfenster (§7.26).
3. **Kernel:** `Wm::handoff`, `queue_handoff`, `take_handoff`, `queue_session`, `app_pid`, `TTOS_EV_HANDOFF`, `.ttsh`-Regel, REDRAW bei Theme-Wechsel (§6.13, §6.16), Passwort-Popups Modi 4/5 (§6.15, E21).
4. **JS `tt_ui`** (`mod_tt_ui.c`): API nach §7.31, `Window.run()` über `qjs_loop_step` (§7.32).
5. **Eigene Prüfung:** C++-Syntaxprüfung `kernel/gui/**` (braucht `registry.hpp` von shell_ui), TT-UI nach `<TEMP>` warnungsfrei, Testlink eines Programms mit allen neuen `ttui_*`, `mod_tt_ui.c` ohne Warnungen (Pragma-Muster aus `cr_sched_abi.md`).

**Symbole:** `Wm::handoff`, `Wm::queue_handoff`, `Wm::take_handoff`, `Wm::queue_session`, `Wm::app_pid`, geändertes `Wm::vault_prompt_open`, alle neuen `ttui_*` aus §10.12, JS-Methoden §7.31.

### 13.5 `shell_ui`: Registry, TT-Code, TT-AI, Ring-0-Anpassungen, Tests

1. **Zuerst:** `registry.hpp` wörtlich nach §10.12.
2. **Registry/Ring 0:** `program` für `code`, `ai`, `settings`. `kernel/apps/{code,ai,settings}/**` und Fabriken entfernen (wm übernimmt vorher die Highlighting-Regeln, §13.6). `apps::app_handoff` (TT-Term `TERM_LINE`, TT-Sec `SEC_SCAN`), Launcher (`ASSISTANT`, `launcher_answer_to_ai`) und TT-Sec-Verweis auf TT-Settings über `Wm::handoff` (§7.2).
3. **`/bin/tt_code.elf`** (§7.28), **`/bin/tt_ai.elf`** (§7.29), **`/bin/admintest.elf`** (§11.4), Manifeste nach §7.4.
4. **Selftest:** Prüfungen 49–56 und Reihenfolge nach §11.4. **Share:** `ui_ext_test.py`, `ui_ext_test.js`, Beispiele `ui_liste.{py,js}`, `README.txt` (§7.4).
5. **Eigene Prüfung:** C++-Syntaxprüfung `kernel/apps/**`, `tt_code`, `tt_ai`, `admintest`, `selftest` nach `<TEMP>` übersetzen und gegen libttos + TT-UI linken (braucht kernel_core und wm), Grant-Masken `0x24e`/`0x64e` nachrechnen, JS-Dateien ASCII ohne Konstrukte aus Rev 5 §7.10.5, Python-Skript mit `python -m py_compile` auf dem Host.

**Symbole:** `apps::app_handoff`, `main` in `tt_code`, `tt_ai`, `admintest`, `selftest`, geänderte `AppInfo`-Tabelle, geänderte `TermApp`/`SecApp`/Launcher-Funktionen.

### 13.6 Integrationsreihenfolge

Alle Pakete laufen parallel. Innerhalb der Welle: sched_abi **zuerst** `syscall.h`, `sys.h`, `qjs_port.h`; wm **zuerst** `win.h`, `wm.hpp`, `tt_ui.h`; shell_ui **zuerst** `registry.hpp`; kernel_core **zuerst** `ttos.h`. **shell_ui löscht `kernel/apps/code/code_app.cpp` erst, nachdem wm `ttui_highlight_line` geliefert hat** (sonst die Datei vorher nach `<TEMP>` kopieren; die Regeln stehen auch im Archiv der Quellen im Arbeitsverzeichnis-Backup). Nach der Welle gilt §11.1. Bei Fehlern startet eine **Reparaturwelle** nur mit den betroffenen Ownern und dem Build- bzw. Serial-Log.

### 13.7 Folge-Meilensteine (Vorschau, **nicht** eingefroren, in M7c nicht implementieren)

| Meilenstein | Inhalt | Geplante Schnittstellen |
|---|---|---|
| **M7d Ring-3-Apps II** | **TT-Sec** (`/bin/tt_sec.elf`: Firewall/Events über 55–57, Capture/Scanner über 49–54, Sandbox über 58–60 und `NET_ADMIN REVOKE/PROC_CAPS/CONN_ABORT`, Hash-/Hex-Werkzeuge über `CRYPTO_HASH`, Handoff `SEC_SCAN` wie §7.27), zuletzt **TT-Term** (`/bin/tt_term.elf`: Konsolen-Host und TT-Shell in Ring 3, Handoff `TERM_LINE` wie §7.27). Danach enthält `kernel/apps/` nur noch Registry, Launcher und `common/`. Die `.ttsh`-Regel §6.16 Nr. 3 entfällt (Skripte laufen sandboxed). | `CRYPTO_HASH` (geplant Nr. 66: SHA-256/BLAKE3 über Puffer oder Datei), `CONSOLE` (geplant Nr. 67, op-basiert: Konsole anlegen, `spawn` mit Konsole, lesen/schreiben, Vordergrund-pid, Ctrl+C), `NET_POLL` `kind CONSOLE` (4), Grant-Masken neu festlegen. |
| **M6c TT-AI Ausbau** (optional) | wie Rev 9 §13.7 | `AI_STREAM` in Python/JS über die Event-Quellen (`kind AI`) |

---

## 14. Änderungen & Klarstellungen gegenüber Headern und Docs

| ID | Betrifft | Festlegung |
|---|---|---|
| A1–A127 | wie Rev 3–9 | gelten weiter (Archive Rev 5 §14 bis Rev 9 §14) |
| A128 | `cr_*.md` M7b (Handfixes und Entscheidungen) | normativ: `KILL` auf fremde Prozesse braucht nur `sys_admin`; `sys_win_create` akzeptiert `TTOS_WIN_F_RESIZABLE`; Statuszeilen von Ring-3-Apps ohne `console` über `ttos_log` |
| A129 | Rev 9 §13.7 (M7c als eine Welle) | geteilt in M7c (diese Revision) und M7d (§13.7) |
| A130 | `syscall.h` (`COUNT` 64, „≥ 64 ab M7c“) | 64 `SYS_CONFIG`, 65 `NET_ADMIN`, `COUNT` 66 |
| A131 | Rev 9 §13.7 (`NET_ADMIN` erst mit TT-Sec) | `NET_ADMIN` vollständig in M7c |
| A132 | Rev 9 §13.7 (`SYS_CONFIG` komplett mit `sys_admin`) | Lesen mit `sysinfo`, Passwort-Ops mit deklariertem `sys_admin` bzw. `vault` und Kernel-Popup statt Cap-Popup |
| A133 | Rev 9 §7.21 Nr. 3 (`ready` auf `stdout`) | `ttos_log` (§7.21) |
| A134 | `queues.cpp`-Übergaben (`enqueue_ai_query`, `…_settings_tab`, `…_sec_scan`, `…_term_command` aus Ring-3-Sicht) | Handoffs §7.27; aus Ring 3 nie ausgeführt |
| A135 | Rev 9 §4.13 `LAUNCH`/`OPEN_PATH` mit `.ttsh` | aus Ring 3 nur vorbereitet (§6.16 Nr. 3) |
| A136 | Rev 9 §6.14 (Tresor-Popup Modi 1–3) | Modi 4 `vault_change`, 5 `ttfs_change` (§6.15) |
| A137 | `tt_ui.h` Rev 9 (kein Editor, `ttui_pump` nur Fenster) | `TTUI_EDITOR`, Hervorhebung, Watches (§7.26) |
| A138 | Rev 9 §7.24 Nr. 8 (Dialog beim Schließen des Elternfensters offen) | Dialog wird geschlossen, Callback mit `NULL`/−1 |
| A139 | `qjs_port.h`, `cr_sched_abi.md` M7b Hinweis 1 (`Window.run()` ohne Event-Quellen) | `qjs_loop_step` (§7.32) |
| A140 | Rev 5 §7.5 (Run über `enqueue_term_command`) | Ring 3 über `DESKTOP LAUNCH("term", pfad)` bzw. Handoff (§7.5) |
| A141 | Rev 9 §7.2 (TT-Code, TT-AI, TT-Settings in Ring 0) | Ring 3 (§7.28–§7.30), Ring-0-Quellen entfernt |
| A142 | Rev 7 §7.11 / Rev 9 (Python/JS `tt_ui` nur Rev-7-Widgets) | Erweiterungen §7.31 |
| A143 | Rev 9 §11.2/§11.4/§11.9 (Timeouts, Reihenfolge, Auslöser nach einem Teilstring) | 660/300 s, Reihenfolge §11.4, Auslöser mit Teilstring-Listen |
| A144 | `PLAN.md`/`docs/GUI_AND_APPS.md` (alle 7 Apps sandboxed) | M7b: 2, M7c: weitere 3, M7d: TT-Sec, TT-Term |
| A145 | `docs/GUI_AND_APPS.md` (TT-Code „Run“ startet sofort) | `.py/.js/.ts/.elf` sofort in TT-Term, `.ttsh` erst nach Enter (§7.5) |
