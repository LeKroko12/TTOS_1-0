# TTOS 1.0 – Architektur-Spezifikation (Interface-Vertrag)

**Revision 9 · Stand 2026-11-30 · Owner: System-Architekt · Gültig für Meilenstein M7b „Ring-3-Plattform“ (nach M7a und M6b, vor M7c)**

> Verbindlich für Orchestrator und alle Worker. Rangfolge bei Widersprüchen:
> (1) diese Spec → (2) FROZEN-Header (§12.1) → (3) Archiv Rev 8 (`.agents/state/architecture_spec_rev8.md`) → (4) Archiv Rev 7 (`…_rev7.md`) → (5) Archiv Rev 6 (`…_rev6.md`) → (6) Archiv Rev 5 (`…_rev5.md`) → (7) `docs/*.md` → (8) `PLAN.md`.
> Rev 9 ersetzt Rev 8. **Alle Verträge aus Rev 5 bis Rev 8 gelten weiter**, soweit Rev 9 sie nicht ausdrücklich ändert (Liste: §14, A104 ff.). Der Stand im Arbeitsverzeichnis (M7a + M6b, abgenommen, **noch nicht committet**) ist der Ist-Stand und darf nicht regressieren.
> Steht bei einem Abschnitt nur „unverändert (Rev 8 §x)“, gilt er **wörtlich** wie im Archiv Rev 8. Verweist Rev 8 dort auf „Rev 7 §x“, „Rev 6 §x“ bzw. „Rev 5 §x“, gilt das jeweilige Archiv.
> Die Abschnittsnummern §4.3, §4.4, §4.6, §5.4, §5.6, §6, §6.4, §7, §7.6, §8.4 und §10 werden von FROZEN-Headern zitiert und bleiben stabil. **Neue Abschnitte in Rev 9:** §4.10–§4.14, §5.14, §6.13, §6.14, §7.21–§7.25, §8.14, §9.11, §10.11, §11.9.
> M7b (Vorschau Rev 8 §13.7 → Rev 7 §13.7) ist für eine Welle zu groß und wird geteilt (§0.2). **Diese Welle setzt M7b um.** M7c bleibt Vorschau (§13.7) und wird **nicht** implementiert.
> Die `tasks.json` aus der M6b-Welle ist **veraltet**. Der Orchestrator ersetzt sie nach §0.3.

---

## 0. Lagebild & Auftrag

### 0.1 Ist-Stand (am 30.11.2026 im Arbeitsverzeichnis geprüft)

| Bereich | Stand |
|---|---|
| M7a (Rev 7) und M6b (Rev 8) | implementiert und **abgenommen**: `python scripts/build_iso.py --test` (Lauf A mit E1000, Lauf B mit VirtIO/statischer IP/Persistenz), `--test --stealth` (ohne COM2) und `--release` (Smoke-Boot) bestehen. **Nicht committet** (letzter Commit `eecf10c` = M6). |
| Normative Klarstellungen | `cr_kernel_core.md` (M7a Nr. 1–16, M6b Nr. 1–9), `cr_sched_abi.md` (M7a Nr. 1–9, M6b Nr. 1–11), Post-Pipeline-Fixes in `cr_*.md`. Sie gelten ab Rev 9 als normativ (A104). |
| Syscalls | 0–47, `TTOS_SYS_COUNT` = 48. `KILL` (17) erlaubt nur eigene Kinder. `NET_KILLSWITCH` (43) aus Ring 3 nur „an“. |
| Caps | Bit 0–10, `TTOS_CAP_ALL_DEFINED = 0x7FF`, Bit 11 im Kommentar für `NET_RAW` reserviert. AUTO = `CONSOLE|GUI|SYSINFO|AI`. `TTSB_PERSISTABLE = FS_READ|FS_WRITE|PROC|NET|CLIPBOARD`. Vorab-Freigabe im Selftest-Baum: alle deklarierten Caps außer `FS_SYSTEM`. |
| Built-in-Apps | 7 Dock-Apps in Ring 0 (`kernel/apps/**`, ~12 700 Zeilen C++: TT-Term 2824, TT-Sec 2694, TT-Settings 1674, TT-AI 1208, TT-Files 1002, TT-Code 795, TT-Monitor 519). `Wm::launch` erzeugt `ui::App`-Objekte. Neue User-Fenster bekommen den Fokus (`focus_slot` in `uwin_create`). |
| User-Fenster | feste Größe (Surface beim Anlegen), kein Resize-Griff, kein Mausrad (Rad nur für Built-in-Fenster), `ttos_win_desc_t.flags` muss 0 sein. |
| Tastatur | `KeyEvent.ch` nur ASCII. DE-AltGr liefert `@ { [ ] } \ ~ |`. Umlaute, `ß`, `€` erzeugen kein Zeichen. `ttos_event_t.ch` = ASCII 0x20–0x7E. |
| Popups | Sandbox-Popup: Tastatur nur `Esc` (= Ablehnen), `Enter` wird ignoriert. Log `TTOS_PROMPT pid=<n> cap=<kw> result=<deny\|allow\|allow_always\|timeout>` beim Abschluss. Kein Log beim Öffnen. |
| Tresor | Passwort nur in TT-Files/TT-Settings (Ring 0). Ring-3-Zugriff unter `/home/vault` braucht `vault` (ASK, nicht speicherbar). Gesperrter Tresor → `LOCKED`. Auto-Lock nach 10 min. |
| Netz-Werkzeuge | Capture-Ring und Scanner (Rust `net_sec`) sind global, nur TT-Sec (pid 0) nutzt sie. Firewall-Regeln nur über TT-Sec/TT-Settings. |
| QuickJS | Modul `socket` nur blockierend. Die Schleife (`loop.c`) kennt Timer, Jobs und TT-UI-Fenster, keine Event-Quellen. |
| TT-UI | Widgets Label, Button, Input, Checkbox, Textbox, Progress, Canvas. Keine Listen, Tabs, Menüs, Scrollbereiche, Dialoge, keine Textauswahl, kein Resize. |
| Test | Lauf A (normal/stealth) Timeout 420 s, Lauf B 200 s. Selftest 1–40. `34 killswitch` schaltet den Kill-Switch ein (danach kein Netz mehr in Lauf A). Lauf B verbietet `TTOS_PROMPT ` und `TTOS_PROC_PREGRANT`. Der QEMU-Monitor wird nur im Release-Smoke benutzt. |
| Umgebung | Windows nativ, LLVM unter `C:\Program Files\LLVM\bin`, QEMU unter `C:\Program Files\qemu` (TCG, **ohne KVM**), Rust nightly. **Kein WSL**. **Keine Host-C-Toolchain** (Host-Tests von C-Code sind unmöglich, nur Gast-Tests oder Python-Prüfungen). Trend-Micro-Ordnerschutz auf `Documents` und teils `%TEMP%`. |

### 0.2 Aufteilung von M7b und Ziel dieser Welle

Rev 7 schätzt allein den App-Umzug auf rund 10 000 Zeilen, tatsächlich sind es ~12 700. M7b wird deshalb geteilt:

- **M7b (diese Welle) „Ring-3-Plattform“:** alle Plattform-Schnittstellen, die die Apps in Ring 3 brauchen, und die **ersten zwei Apps** TT-Monitor und TT-Files als Prozesse.
- **M7c (Folgewelle) „Ring-3-Apps“:** TT-Code, TT-AI, TT-Settings, TT-Sec, zuletzt TT-Term (§13.7). Bis dahin laufen diese fünf Apps **unverändert in Ring 0**.

Nach M7b gilt:

- **Ring-3-Apps:** `/bin/tt_monitor.elf` und `/bin/tt_files.elf` (C11 + TT-UI, eigene Manifeste). Registry, Dock, Spotlight und `Wm::open_path` starten sie als Prozesse (Einzelinstanz, Pfadübergabe über eine Warteschlange). Die Ring-0-Versionen entfallen (§7.21–§7.23).
- **Systemrechte:** Programme aus dem Boot-Modul mit `system=1` im Manifest bekommen ihre unkritischen deklarierten Caps beim Start ohne Popup. `vault`, `net_raw`, `sys_admin`, `net` und `fs_system` fragen weiterhin (§9.11).
- **Neue Caps:** `TTOS_CAP_NET_RAW` = Bit 11 (ASK, Keyword `net_raw`, dauerhaft speicherbar) für Capture und Scanner aus Ring 3. `TTOS_CAP_SYS_ADMIN` = Bit 12 (ASK, Keyword `sys_admin`, **nie** speicherbar) für Firewall-Änderungen, `sandbox.db`, Ausschalten, fremde Prozesse und Fenster (§9.1).
- **Syscalls 48–63** (§4.4): `NET_POLL`, `NET_CAP_START/READ/STOP`, `NET_SCAN_START/STATUS/RESULTS`, `NET_FW_LIST/ADD/REMOVE`, `SB_DB_LIST/SET/REMOVE`, `POWER`, `DESKTOP`, `FS_CTL`. `KILL` darf mit `sys_admin` auch fremde Prozesse beenden.
- **`NET_POLL`** wartet auf Sockets, Fenster und KI-Streams gleichzeitig (§4.10).
- **Promise-basierte JS-Sockets** (`connect_async`, `recv_async`, `send_async`, `accept_async`, `recv_from_async`) über Event-Quellen in `qjs_port.h`. Die QuickJS-Schleife wartet über **einen** `NET_POLL` auf Sockets und TT-UI-Fenster (§7.25).
- **UTF-8-Tastatureingabe:** DE-Umlaute, `ß`, `€` und weitere Latin-1-Zeichen. `KeyEvent.cp` (Kernel) und Unicode-Codepoint in `ttos_event_t.ch` (Ring 3). Kernel-Widgets, TT-UI, Python und JS übernehmen die Zeichen (§5.14).
- **TT-UI-Erweiterungen:** Listen/Tabellen, Tabs, Menüs, Scrollbereiche, Mausrad, Fenster-Resize mit Ankern, Datei-Dialog, Bestätigungs- und Eingabedialog, Textauswahl in Eingabefeld und Textbox (§7.24).
- **User-Fenster:** veränderbare Größe (`TTOS_WIN_F_RESIZABLE`), Mausrad-Ereignisse, Ereignis „Pfad öffnen“ (§6.13).
- **Tresor-Passwort im Popup:** Ring-3-Zugriffe auf den Tresor öffnen ein vom Kernel gezeichnetes Popup mit Passwortfeld. Ring-3-Programme sehen das Passwort nie (§4.14, §6.14).
- **Popups per Tastatur:** `Esc` = Ablehnen, `Alt+E` = Einmal erlauben, `Alt+I` = Immer erlauben. `Enter` bleibt ohne Wirkung (§6.14).
- **Automatischer Test:** Selftest-Prüfungen 41–48. Die Harness bedient Popups und tippt UTF-8-Text über den QEMU-Monitor (`sendkey`). Neue Marker für Ring-3-Apps (§11).

Abnahme (§11): `python scripts/build_iso.py --test` (Lauf A + B), `--test --stealth` und `--release` bestehen.

**Entscheidungen:**

| Punkt | Entscheidung | Begründung |
|---|---|---|
| Teilung | M7b = Plattform + TT-Monitor + TT-Files, M7c = übrige Apps | Monitor und Files brauchen fast alle neuen Plattformteile (Listen, Tabs, Menüs, Resize, Rad, Tresor-Popup, `sys_admin`), sind aber klein. Jede Hälfte ist für sich testbar. |
| Erste Apps | TT-Monitor, TT-Files (Reihenfolge laut Auftrag) | TT-Code braucht einen mehrzeiligen Editor in TT-UI, TT-AI braucht Streams im UI. Beides passt besser in M7c. |
| Sprache der Ring-3-Apps | C11 mit TT-UI | Schnellster Start, kein Interpreter-Speicher, Fehlerfälle liegen im eigenen Code. |
| Rechte der System-Apps | Manifest-Schlüssel `system=1`, nur bei ELF aus dem Boot-Modul wirksam, Maske `TTSB_SYSTEM_GRANT` ohne `vault/net/net_raw/sys_admin/fs_system` | Ein Popup beim Start des Dateimanagers wäre Lärm. Die Initrd ist vertrauenswürdig und unveränderlich. Gefährliche Caps fragen weiter. |
| `sys_admin` | eine neue Cap (Bit 12), ASK, nie speicherbar, nie vorab erteilt | Firewall, Rechte-DB, Ausschalten und fremde Prozesse sind Systemverwaltung. Pro Prozess einmal bewusst bestätigen. |
| `net_raw` | Bit 11, ASK, speicherbar wie `net` | Capture und Scanner sind Werkzeuge für TT-Sec und Skripte. „Immer erlauben“ ist für den Nutzer sinnvoll. |
| Besitz von Capture und Scanner | in Rust (`net_sec`) mit Besitzer-id, pid 0 = TT-Sec über `TTNET_OWNER_SEC` | Es gibt je einen globalen Puffer. Konflikte zwischen TT-Sec (Ring 0) und Ring-3-Programmen werden an einer Stelle entschieden. Prozessende räumt auf. |
| Ereignis-Multiplexing | ein Syscall `NET_POLL` für Sockets, Fenster und KI-Streams | Die JS-Schleife braucht genau einen blockierenden Aufruf. Fenster und KI-Streams kosten im Kernel nur eine Abfrage. |
| JS-Event-Quellen | einmalig (one-shot) mit Frist, in `qjs_port.h` | Promises werden genau einmal erfüllt. Keine Endlosschleifen durch Level-Trigger. |
| Resize von User-Fenstern | Flag `TTOS_WIN_F_RESIZABLE`: Surface wird einmal in Maximalgröße angelegt (`stride_px` = 1024), Resize ändert nur die sichtbare Größe | Kein Umbilden und Neu-Mappen der Surface. 2,7 MiB pro veränderbarem Fenster sind vertretbar. |
| Codepoint in `ttos_event_t` | Feld `ch` bleibt, Bedeutung wird „Unicode-Codepoint“ | Layout und Quelltexte bleiben kompatibel. Alte Programme filtern 0x20–0x7E und ignorieren den Rest. |
| Codepoint im Kernel | neues Feld `KeyEvent.cp`, `ch` bleibt ASCII (0 für Nicht-ASCII) | Bestehende Ring-0-Apps bleiben unverändert korrekt. |
| Tote Tasten (`^`, `´`, `` ` ``) | keine Komposition, die Taste liefert das Zeichen sofort | einfach, deterministisch. Komposition folgt bei Bedarf später. |
| Tresor-Passwort | Kernel-Popup (wm) prüft das Passwort selbst (`Vfs::vault_unlock`) | Das Passwort berührt nie Ring 3. Gleiches Muster wie der TTFS-Unlock-Dialog. |
| Popup-Tastatur | `Alt+E`/`Alt+I` statt `Enter` | Ein Popup, das während des Tippens erscheint, darf nicht versehentlich erlaubt werden. Gezielte Kürzel sind trotzdem bedienbar und testbar. |
| Desktop-Aktionen aus Syscalls | `DESKTOP LAUNCH/OPEN_PATH/CLOSE_WINDOW` werden in eine Warteschlange gestellt und von pid 0 ausgeführt | App-Code (`ui::App`) läuft so nie im Syscall-Kontext. |
| Test der Eingabe | QEMU-Monitor `sendkey` (echter PS/2-Pfad), gesteuert durch Serial-Marker | prüft Treiber, Layout, Window-Server, Ereignis-ABI und Popups ohne Test-Hintertür im Kernel. |
| Neue Crates | **keine** | `Cargo.toml` bleibt unverändert. Kein Internet. |

**Nicht Teil von M7b** (siehe §13.7): Umzug von TT-Code, TT-AI, TT-Settings, TT-Sec, TT-Term. Mehrzeiliger Editor in TT-UI. TT-UI-Erweiterungen in Python/JS (nur Tastatur-Codepoints werden durchgereicht). `NET_ADMIN` (Kill-Switch aus, Verbindung abbrechen, Rechte widerrufen aus Ring 3), `SYS_CONFIG` (Theme, Layout, IP, KI-Route aus Ring 3), Krypto-Syscalls, Konsolen-Host in Ring 3. Textauswahl in den Ring-0-Widgets `LineEdit`/`TextBuffer`. Tote Tasten. Promise-Sockets in Python.

### 0.3 Regeln für den Orchestrator

1. Gib genau die 5 Schlüssel `kernel_core`, `sched_abi`, `rust_drivers`, `wm`, `shell_ui` aus. Jeder Schlüssel bekommt genau das Paket §13.1 bis §13.5.
2. Jeder Aufgabentext beginnt mit: *„Lies `.agents/state/architecture_spec.md` (Revision 9) vollständig, insbesondere §0.4, §12 und §13.0. Für Abschnitte mit dem Vermerk ‚unverändert (Rev 8 §x)‘ gilt `.agents/state/architecture_spec_rev8.md`, für dortige Verweise ‚Rev 7 §x‘, ‚Rev 6 §x‘ bzw. ‚Rev 5 §x‘ die Archive `…_rev7.md`, `…_rev6.md` bzw. `…_rev5.md`. Setze Paket §13.n vollständig um. Keine Rückfragen.“* Danach folgen die Kernpunkte des Pakets, die Ownership-Liste aus §12.2 und die Symbol-Checkliste.
3. Erfinde keine neuen Schnittstellen und verschiebe keine Dateien zwischen Workern.

### 0.4 Regeln für alle Worker (verbindlich)

1. bis 7.: unverändert (Rev 7 §0.4 Nr. 1–7).
8. **Kein Regress:** Alle Funktionen, Marker und Prüfungen bis M6b (`[selftest] 1–40`, `[py] 1–17`, `[js] 1–19`, `[ts] 1–10`, `[pynet]`, `[jsnet] 1–6`, `[nettest]`, `[llm]`, `[llm-stream]`, `[ai-route]`, `mathtest`, `fpustress`, Host-Prüfungen, Referenzprüfung, Lauf B, Release-Smoke) funktionieren unverändert, außer den in §11.3 und §11.4 ausdrücklich geänderten Punkten (Ausführungsreihenfolge des Selftests, Timeouts). Selftest-Prüfung 9 (`deny_cap_net`) bleibt gültig.
9. unverändert (Rev 7 §0.4 Nr. 9).
10. **Netzwerkzugriff:** Kein Worker braucht Internet. Neue Crates und Änderungen an `rust_modules/vendor/`, `Cargo.toml`, `Cargo.lock` sind verboten. `fetch_runtimes.py` wird nicht ausgeführt.
11. **Lehren aus M6 bis M6b (normativ):** wie Rev 8 §0.4 Nr. 11 (Cargo-Target-Verzeichnis über `rust_target_dir()`, große Rust-Structs nie per Wert, `JS_NewTypedArray` mit 3 argv, MicroPython `time` nur `time/ticks_ms/ticks_diff/sleep/sleep_ms/localtime`, Sockets nie mit ungelesenen Daten schließen, selbst gebaute Host-Programme nur unter `%LOCALAPPDATA%\TTOS_1-0\hosttest\<worker>`). **Neu:**
    - Es gibt **keine Host-C-Toolchain**. C-Code wird nur mit `clang --target=x86_64-unknown-none -fsyntax-only` bzw. als Objekt für das Gast-Target geprüft. Logik in C wird im Gast getestet (Selftest), Python-Logik mit Python.
    - **Neue Rust-Zustände** (Besitzer von Capture/Scanner, Systemrechte-Flag) werden feldweise gesetzt, nie per Wert-Zuweisung großer Structs.
    - **Große C-Structs in Ring 3** (Listen-Zeilen, Datei-Dialog, Capture-Puffer) liegen im Heap (`malloc`) oder in `.bss`, nie auf dem Stack (User-Stack 64 KiB).
    - **Kernel-Stack-Budget** neuer Syscalls: höchstens 2 KiB Frame, Puffer über `kmalloc` (genullt vor `kfree`, wenn sie Nutzerdaten enthalten).
    - **QEMU-Monitor in der Harness:** jede Antwort bis zum nächsten `(qemu)`-Prompt lesen, am Ende `shutdown(SHUT_WR)`, dann schließen (CR kernel_core M7a).

### 0.5 Hinweise zur Pipeline (für den Nutzer, nicht für Worker)

| ID | Befund | Empfehlung |
|---|---|---|
| P1 | `agent_pipeline.py` überschreibt diese Datei mit der End-Ausgabe des Architekten. Rev 8 liegt als `.agents/state/architecture_spec_rev8.md` im Archiv (vom Architekten vor dieser Ausgabe angelegt), Rev 7, 6 und 5 ebenso. | Alle vier Archive nicht löschen, alle committen. |
| P4 | Die veraltete `tasks.json` wird nur ersetzt, wenn der Orchestrator durchläuft. | Bricht er ab, die Datei vor `--resume` löschen. |
| P5/P11 | Der Build-Schritt der Pipeline ruft `wsl make` auf und scheitert immer. | Ergebnis ignorieren, §11.1 manuell ausführen. |
| P6 | `build/`, `*.iso`, `__pycache__` sind teilweise eingecheckt. | `.gitignore` (Entscheidung des Nutzers). |
| P12 | Der Test öffnet Ports auf `127.0.0.1` (jetzt auch den QEMU-Monitor in Lauf A und B). | Windows-Firewall-Abfragen dürfen abgelehnt werden. |
| P13 | `--test` dauert länger (zusätzliche Prüfungen, Tastatur-Injektion), erwartet 8–11 min unter TCG. | – |
| P14 | Trend Micro blockiert frisch gebaute Host-Programme in `Documents`/`%TEMP%`. | Regel §0.4.11. |
| **P15** | M7a und M6b sind **nicht committet**. Die Welle ändert viele derselben Dateien und **löscht** `kernel/apps/monitor/**` und `kernel/apps/files/**`. | Vor dem Start der Welle committen (Entscheidung des Nutzers), sonst ist ein Rückweg schwer. |
| **P17** | Während `--test` darf das QEMU-Fenster bzw. der Host keine Tasten in den Gast senden. Die Harness tippt selbst über den Monitor. | Test nicht parallel interaktiv bedienen. |

---

## 1. Systemüberblick & Schnittstellen-Matrix

```text
Ring 3   /bin/tt_monitor.elf  /bin/tt_files.elf   (C11 + TT-UI, system=1)        /bin/qjs.elf (socket *_async)
         /bin/nettest.elf (poll, raw)  selftest (41-48)  python  llm  ...
            │ NET_POLL, NET_CAP_*, NET_SCAN_*, NET_FW_*, SB_DB_*, POWER, DESKTOP, FS_CTL, KILL(sys_admin)
         userspace/tt_ui (Listen, Tabs, Menüs, Scroll, Resize, Dialoge, Auswahl, ttui_poll_items) ──┐
         userspace/libttos (ttos_net_poll, ttos_net_cap_*, ttos_desk_*, ttos_fs_ctl, … §10.11) ─────┘
            │  int 0x80  (§4.4, §4.10–§4.14)                                    Userspace-ABI (§10)
════════════╪═════════════════════════════════════════════════════════════════════════════════════════
Ring 0      ▼
         kernel/syscall   sys_netraw.cpp (48-54), sys_admin.cpp (55-63), KILL, Tresor-Fluss,
                          Systemrechte in spawn                                              (sched_abi)
         kernel/gui       Programm-Apps starten, Resize/Rad/OPEN_PATH für User-Fenster,
                          Popups per Tastatur, Tresor-Popup, Desktop-Warteschlange, UTF-8-Eingabe (wm)
         kernel/apps      Registry (+program), 5 Ring-0-Apps (TT-Term, TT-Code, TT-AI,
                          TT-Settings, TT-Sec), Launcher                                     (shell_ui)
         kernel/drivers   Tastatur: KeyEvent.cp, DE-Latin-1-Ebene                          (kernel_core)
            │  extern "C"  (§8, abi/kernel_rust.h, neu A.3c, A.5c)
         rust_modules     net_sec: Socket-Bereitschaft, Besitzer von Capture/Scanner
                          sandbox: NET_RAW, SYS_ADMIN, system=1, TTSB_SYSTEM_GRANT          (rust_drivers)
                          ttfs: vault_unlock prüft auch bei offenem Tresor
════════════════════════════════════════════════════════════════════════════════════════════════════════
Host     build_iso.py: QEMU-Monitor + Tastatur-Skript (sendkey), neue Marker              (kernel_core)
```

| Grenze | Mechanismus | Vertrag | Dateien |
|---|---|---|---|
| Kernel ↔ Ring 3 | `int 0x80`, C11-ABI-Header | §4.4–§4.14, §10 | `abi/{types,syscall,fs,proc,win,caps,net,ai,sys}.h`, `ttos.h` |
| Desktop ↔ Ring-3-App | `DESKTOP`-Syscall, `TTOS_EV_OPEN_PATH`, Registry-Feld `program` | §4.13, §6.13, §7.21 | `registry.hpp`, `wm.hpp`, `abi/sys.h` |
| C++ ↔ Rust | `extern "C"`, (ptr, len), `TTOS_ERR_*` | §8, §8.14 | `abi/kernel_rust.h`, `rust_modules/abi.rs` |
| C++ ↔ C++ (zwischen Workern) | FROZEN-C++-Header | §5, §6, §7, §10.11 | wie Rev 8, geändert: `keyboard.hpp` (`cp`), `wm.hpp`, `registry.hpp`, `power.hpp` (Kommentar), `ui.hpp` (Kommentare) |
| QuickJS-Port intern | C-Funktionen | §7.25 | `qjs_port.h` (erweitert) |
| TT-UI ↔ Programme | C-API | §7.24 | `tt_ui.h` (erweitert) |
| Gast ↔ Test-Harness | Serial-Marker, slirp, **QEMU-Monitor `sendkey`** | §11 | `scripts/build_iso.py` |

**Welche Sprache wofür:** wie Rev 8 §1. Neu: Die ersten Desktop-Apps sind C11-Programme in Ring 3. Bereitschaft von Sockets und Besitz der Netzwerkwerkzeuge liegen in Rust (`net_sec`), die Manifest-Auswertung (`system=1`) ebenfalls (`sandbox`).

---

## 2. Build- & Toolchain-Vertrag

### 2.1 Kanonischer Build

unverändert (Rev 8 §2.1). Es gibt keine neuen Aufrufe.

### 2.2 Flags, 2.3 NASM-Subset

unverändert (Rev 8 §2.2, §2.3).

### 2.4 Userspace-Konvention

Wie Rev 8 §2.4. Neu bzw. geändert (alle über die bestehende Schleife `userspace/apps/*`, mehrere `*.c` pro Verzeichnis erlaubt):

| Quelle | Ziel in `initrd.tar` |
|---|---|
| `userspace/apps/tt_monitor/*.c` + `app.manifest` | `bin/tt_monitor.elf`, `bin/tt_monitor.manifest` (§7.22) |
| `userspace/apps/tt_files/*.c` + `app.manifest` | `bin/tt_files.elf`, `bin/tt_files.manifest` (§7.23) |
| `userspace/apps/selftest/app.manifest` | Caps um `vault` erweitert |
| `userspace/apps/nettest/app.manifest` | Caps um `net_raw` erweitert |
| `userspace/share/js/net_async.js` | `share/js/net_async.js` (§11.4) |

Erwartet nach M7b: etwa 70 Initrd-Einträge (Grenze 256). Die Release-Initrd enthält `tt_monitor` und `tt_files` (Produktprogramme). Die Ausschlussliste von Rev 7 §2.9 bleibt unverändert, `share/js/net_async.js` kommt dazu (Testskript).

### 2.5 Selbstprüfung pro Worker (schreibt nichts nach `build/`)

Wie Rev 8 §2.5. Ergänzungen:

```text
Ring-3-Apps : clang --target=x86_64-unknown-none <Userspace-Flags> -c userspace/apps/tt_<app>/*.c -o <TEMP>/...
              danach Testlink mit libttos + TT-UI + libm (wie build_iso), nur in <TEMP>
TT-UI       : alle userspace/tt_ui/src/*.c nach <TEMP>, warnungsfrei mit -Wall -Wextra
Harness     : python -m py_compile scripts/build_iso.py; Host-Selbsttest der Tastatur-Skripte und
              Marker-Listen mit einem kleinen Python-Skript in <TEMP> (ohne QEMU)
```

### 2.6–2.8, 2.10, 2.11

unverändert (Rev 8 §2.6–§2.8, §2.10, §2.11).

### 2.9 Release-Build (Owner kernel_core)

Wie Rev 8 §2.9, geändert: `RELEASE.txt` `spec=9` statt `spec=8`. Die Release-Initrd enthält `bin/tt_monitor.{elf,manifest}` und `bin/tt_files.{elf,manifest}`. Zusätzlich ausgeschlossen: `share/js/net_async.js`. Kontrolle nach dem Bau: fehlt `bin/tt_files.elf` oder `bin/tt_monitor.elf` in der Release-Initrd → `RuntimeError`.

---

## 3. Boot-Vertrag

### 3.1–3.3

unverändert (Rev 8 §3.1–§3.3). Es gibt **kein** neues Cmdline-Token.

### 3.4 Boot-Reihenfolge in `kmain` (normativ)

Wie Rev 8 §3.4, geändert: Schritt 1 loggt **`TTOS_BUILD kind=<dev|release> version=1.0.0 spec=9`**. Alle übrigen Schritte unverändert.

### 3.5 Hauptschleife von pid 0

unverändert (Rev 8 §3.5). Die Desktop-Warteschlange (§4.13) arbeitet wm in `Compositor::tick_and_render` ab.

### 3.6 Ablauf am Ende des Selftests

unverändert (Rev 8 §3.6).

---

## 4. CPU, Interrupts, Ausführungsmodell, Syscall-ABI

### 4.1 GDT/TSS, 4.2 IDT & ISR-Stub-Vertrag

unverändert (Rev 8 §4.1, §4.2).

### 4.3 Ausführungsmodell (normativ, zitiert von `proc.hpp` und `kernel_rust.h`)

E1–E16 wie Rev 8 §4.3. Neu:

- **E17 Desktop-Aktionen:** Syscalls erzeugen nie `ui::App`-Objekte und rufen nie `App`-Methoden auf. `DESKTOP LAUNCH`, `OPEN_PATH` und `CLOSE_WINDOW` stellen einen Auftrag in die Desktop-Warteschlange von wm (höchstens 8 Einträge). pid 0 arbeitet sie in `tick_and_render` ab. `proc::spawn` für Ring-3-Apps ruft also immer pid 0 auf.
- **E18 Tresor-Popup:** Die Passwortprüfung (`Vfs::vault_unlock`/`vault_setup`, PBKDF2) läuft im Tasten-Handler von pid 0, nie im Syscall-Kontext. Der wartende Syscall blockiert nach E7 (restartable) und liest das Ergebnis über `Wm::prompt_state`.
- **E19 `NET_POLL`:** wartet nach E7. Jeder Neustart wertet alle Einträge neu aus. Es gibt keine Wartelisten im Kernel.

### 4.4 Syscall-ABI (Grenze Kernel ↔ Ring 3, `abi/syscall.h` FROZEN, **erweitert in M7b**)

Konvention, Legende, Nr. 0–47 und FD-Regeln: unverändert (Rev 8 §4.4). **Geändert bzw. neu belegt:**

| Nr | Syscall | Cap | Blockiert | Ergebnis / Fehler (Kurzform) |
|---|---|---|---|---|
| 17 | `KILL(pid)` | `PROC`; **nicht eigenes Kind → zusätzlich `SYS_ADMIN`** (Prompt) | Prompt | wie bisher. Bisher `PERM` für fremde Prozesse, jetzt `PERM` nur noch ohne `sys_admin` (§4.12) |
| 48 | `NET_POLL(items, n, to)` | keine | ja | Anzahl Einträge mit `revents ≠ 0` (0 = Frist abgelaufen). `INVAL`, `FAULT` (§4.10) |
| 49 | `NET_CAP_START(filter_or_null)` | `NET_RAW` | Prompt | 0. `LIMIT` (anderer Besitzer), `NETDOWN` (keine NIC), `INVAL`, `FAULT` (§4.11) |
| 50 | `NET_CAP_READ(after_seq, buf, len)` | `NET_RAW` + Besitzer | nein | Bytes (0 = nichts Neues). `NOENT` (nicht Besitzer), `INVAL`, `FAULT` |
| 51 | `NET_CAP_STOP(flags)` | `NET_RAW` + Besitzer | nein | 0, `NOENT`, `INVAL` |
| 52 | `NET_SCAN_START(req)` | `NET_RAW` | Prompt | 0. `LIMIT`, `INVAL`, `NETDOWN`, `FAULT` |
| 53 | `NET_SCAN_STATUS(out_or_null, flags)` | `NET_RAW` + Besitzer | nein | 0, `NOENT`, `INVAL`, `FAULT` |
| 54 | `NET_SCAN_RESULTS(out, start, max)` | `NET_RAW` + Besitzer | nein | Anzahl, `NOENT`, `INVAL`, `FAULT` |
| 55 | `NET_FW_LIST(what, out, max)` | `SYSINFO` | nein | Anzahl. `INVAL`, `FAULT` |
| 56 | `NET_FW_ADD(rule)` | `SYS_ADMIN` | Prompt | Regel-id ≥ 1. `INVAL`, `LIMIT`, `EXIST`, `FAULT` |
| 57 | `NET_FW_REMOVE(rule_id)` | `SYS_ADMIN` | Prompt | 0, `NOENT` |
| 58 | `SB_DB_LIST(out, max)` | `SYS_ADMIN` | Prompt | Anzahl. `LOCKED` (TTFS gesperrt), `INVAL`, `FAULT` |
| 59 | `SB_DB_SET(entry)` | `SYS_ADMIN` | Prompt | 0. `INVAL`, `LIMIT`, `LOCKED`, `FAULT` |
| 60 | `SB_DB_REMOVE(path, len)` | `SYS_ADMIN` | Prompt | 0, `NOENT`, `LOCKED`, `NAMETOOLONG`, `FAULT` |
| 61 | `POWER(action)` | `SYS_ADMIN` | Prompt | 0 (Ausführung durch pid 0). `INVAL` |
| 62 | `DESKTOP(op, arg, buf, len)` | je Operation (§4.13) | Prompt | je Operation |
| 63 | `FS_CTL(op, buf, len)` | je Operation (§4.14) | Prompt/Tresor-Popup | je Operation |

`TTOS_SYS_COUNT` = **64**. Nr. ≥ 64 → `NOSYS` (Belegung ab M7c, §13.7). „Prompt“ = Cap-Prüfung über den Prompt-Fluss (Rev 7 §9.4), restartable (E7).

### 4.5 Grenze Kernel ↔ User: Speicherzugriffe

Wie Rev 8 §4.5. Zusätzlich: `NET_POLL` kopiert das ganze Feld `items` (höchstens 32 × 16 Byte) in einen Kernel-Puffer und schreibt es zurück. `NET_CAP_READ` füllt einen `kmalloc`-Puffer (höchstens 64 KiB) und kopiert ihn in einem Stück.

### 4.6 Netz-Syscalls: Semantik

Wie Rev 8 §4.6. Ergänzt: Die Netz-Syscalls 29–42 verhalten sich unverändert. `NET_CONNECT` mit `to = 0` startet den Verbindungsaufbau und liefert `AGAIN`, solange er läuft (bestehendes Verhalten). Ein folgender Aufruf mit `to = 0` liefert 0 (verbunden) oder den Fehler. So nutzen die Promise-Sockets `NET_POLL` + `NET_CONNECT(…, 0)`.

### 4.7–4.9

unverändert (Rev 8 §4.7–§4.9).

### 4.10 `NET_POLL`: Semantik (neu, normativ, Owner sched_abi; Rust-Seite rust_drivers, Fenster wm)

`int64 NET_POLL(ttos_poll_item_t* items, size_t n, int64 timeout_ms)` (Typen in `abi/net.h`, §10.11):

1. `n` = 0 oder > `TTOS_POLL_MAX` (32) → `INVAL`. `items` muss `n × 16` Byte les- und schreibbar sein, sonst `FAULT`. `to`: 0, 1…600000 oder −1, sonst `INVAL`.
2. Feld kopieren. Für jeden Eintrag `revents = 0`, dann nach `kind`:
   - `TTOS_POLL_SOCKET`: `m = ttnet_sock_poll(pid, (int32)handle)`. `BADF` → `revents = TTOS_POLL_NVAL`. Sonst `revents = m & (events | TTOS_POLL_ERR | TTOS_POLL_HUP)`.
   - `TTOS_POLL_WINDOW`: `Wm::uwin_pending(pid, handle)`. `BADF` → `NVAL`. 1 und `events & IN` → `IN`.
   - `TTOS_POLL_AI`: `handle ≠ Task.ai_stream_id` → `NVAL`. Sonst `IN`, wenn `ttai_read(id, ai_stream_off, tmp, 1, &st)` ein Byte liefert oder `st ≠ RUNNING` (Ende oder Fehler).
   - anderer `kind` → `NVAL`.
   - Gesetzte Bits in `events` außer `IN`/`OUT` werden ignoriert. `ERR`, `HUP`, `NVAL` meldet der Kernel immer.
3. Mindestens ein `revents ≠ 0` → Feld zurückkopieren, Rückgabe = Anzahl dieser Einträge.
4. Sonst: `to` = 0 → Feld zurückkopieren, Rückgabe 0. Frist abgelaufen → ebenso 0. Sonst warten (E7, E19).
5. Bedeutung bei Sockets (`ttnet_sock_poll`, §8.14): TCP lauschend: `IN` = eine Verbindung wartet auf `ACCEPT`. TCP im Aufbau: `OUT` = Aufbau fertig (verbunden **oder** gescheitert; `ERR` zusätzlich bei Ablehnung/Reset). TCP verbunden: `IN` = Daten im Empfangspuffer oder FIN der Gegenseite (dann auch `HUP`), `OUT` = Platz im Sendepuffer, `ERR` = Reset. UDP: `IN` = Datagramm wartet, `OUT` = immer, sobald ein lokaler Port gebunden ist. Geschlossener oder fremder Handle → `NVAL`.
6. Kein Cap-Check: Ein Socket-Handle entsteht nur mit `net`, Fenster nur mit `gui`, ein Stream nur über `AI_STREAM`.

### 4.11 Netzwerkwerkzeuge in Ring 3: Capture & Scanner (neu, normativ, Owner sched_abi; Rust rust_drivers)

Typen: `abi/net.h` (§10.11), layoutgleich mit den `ttnet_*`-Typen aus `kernel_rust.h` (sched_abi prüft das mit `static_assert` auf `sizeof` und `offsetof`). Besitzer = pid des Aufrufers (§8.14).

| Syscall | Ablauf |
|---|---|
| `NET_CAP_START(filter)` | Cap `NET_RAW` (Prompt). `filter` = NULL → alles. Sonst 8 Byte kopieren (`FAULT`), `proto` ∈ {0, 1, 2, 3, 4} und `has_addr` ∈ {0, 1}, sonst `INVAL`. Keine NIC → `NETDOWN`. `ttnet_cap_acquire(pid, &f)`: 0 (Ring geleert, Aufzeichnung läuft; ein zweites `START` desselben Besitzers startet neu) oder `LIMIT` (anderer Besitzer). Log `TTOS_NETRAW cap start pid=<n>`. |
| `NET_CAP_READ(after_seq, buf, len)` | Cap `NET_RAW`. `ttnet_cap_owner() ≠ pid` → `NOENT`. `len` 2048…65536, sonst `INVAL`. Bereich prüfen (`FAULT`). `ttnet_cap_list` (alle Metadaten, älteste zuerst) in einen `kmalloc`-Puffer. Für jeden Eintrag mit `seq > after_seq` (aufsteigend) einen Datensatz anhängen: `ttos_capture_meta_t` (32 Byte), danach `caplen = min(meta.len, TTOS_CAPTURE_SNAPLEN)` Bytes aus `ttnet_cap_data(seq, …)` (liefert es `NOENT`, wird der Eintrag übersprungen), dann Nullbytes bis zur nächsten durch 8 teilbaren Länge. Passt der nächste Datensatz nicht mehr ganz: aufhören. Rückgabe = Bytes (0 = nichts Neues). Puffer vor `kfree` nullen. |
| `NET_CAP_STOP(flags)` | Cap `NET_RAW`. `flags & ~TTOS_CAPTURE_RELEASE` → `INVAL`. `ttnet_cap_release(pid, flags & RELEASE)`: ohne `RELEASE` stoppt die Aufzeichnung, Besitz und Ring bleiben (`READ` geht weiter). Mit `RELEASE`: Stopp, Ring nullen, Besitz frei. `NOENT`, wenn nicht Besitzer. Log `TTOS_NETRAW cap stop pid=<n> release=<0\|1>`. |
| `NET_SCAN_START(req)` | Cap `NET_RAW` (Prompt). 44 Byte kopieren. `ttnet_scan_acquire(pid, &req)` → 0, `LIMIT` (anderer Besitzer), `INVAL` (Grenzen wie Rev 6 §8.5, in Rust geprüft), `NETDOWN` (Kill-Switch oder keine Adresse). Log `TTOS_NETRAW scan start pid=<n> hosts=<h> mode=<tcp\|ping>`. Kein Log der Zieladressen. |
| `NET_SCAN_STATUS(out, flags)` | Cap `NET_RAW`. `flags & ~(TTOS_SCAN_STOP\|TTOS_SCAN_RELEASE)` → `INVAL`. `ttnet_scan_owner() ≠ pid` → `NOENT`. `STOP` → `ttnet_scan_release(pid, false)` (Scan endet, Ergebnisse und Besitz bleiben). `RELEASE` → `ttnet_scan_release(pid, true)` (Ergebnisse genullt, Besitz frei, danach nur noch `NOENT`). `out ≠ NULL` → `ttnet_scan_status` kopieren (vor `RELEASE`). Rückgabe 0. |
| `NET_SCAN_RESULTS(out, start, max)` | Cap `NET_RAW`, Besitzer (`NOENT`). `max` 1…256, sonst `INVAL`. `ttnet_scan_results(…, start, max)` über einen `kmalloc`-Puffer, Rückgabe Anzahl. |

- Prozessende: `ttnet_proc_exited(pid)` gibt Capture und Scanner des Prozesses mit Löschen frei (§8.14).
- Der Kill-Switch stoppt laufende Scans (bestehendes Verhalten). Capture läuft weiter und zeigt verworfene Frames (`verdict = 1`).
- **Datenschutz:** Capture-Inhalte erscheinen in keinem Log. Ring 3 bekommt sie nur mit `net_raw`.

### 4.12 Verwaltungs-Syscalls (neu, normativ, Owner sched_abi)

Alle verlangen `SYS_ADMIN` über den Prompt-Fluss (Popup „System verwalten …“, nur `[ Ablehnen ]` und `[ Einmal erlauben ]`), außer `NET_FW_LIST` (`SYSINFO`).

| Syscall | Ablauf |
|---|---|
| `KILL(pid)` (17, geändert) | Cap `PROC` wie bisher. `pid` 0 → `PERM`. Unbekannt → `SRCH`. Eigenes Kind → wie bisher. **Sonst Cap `SYS_ADMIN`** (Prompt), dann `proc::kill`. Ohne deklariertes `sys_admin` bleibt das Ergebnis `PERM` (wie bisher). Log `TTOS_PROC_KILL pid=<ziel> by=<pid>` bei fremden Zielen. |
| `NET_FW_LIST(what, out, max)` | `what` = `TTOS_FW_LIST_RULES` (1) → `ttnet_fw_list`, `TTOS_FW_LIST_EVENTS` (2) → `ttnet_fw_events` (neueste zuerst). `max` 1…32, sonst `INVAL`. Einträge à 56 Byte. |
| `NET_FW_ADD(rule)` | 56 Byte kopieren, `id` und `hits` werden ignoriert. `ttnet_fw_add` → id oder Fehler. Regeln mit `TTNET_FW_F_PERSIST` markieren `sandbox.db` dirty (bestehendes Verhalten). Log `TTOS_FW_ADD id=<id> by=<pid>`. |
| `NET_FW_REMOVE(id)` | `ttnet_fw_remove`. Log `TTOS_FW_REMOVE id=<id> by=<pid>`. |
| `SB_DB_LIST(out, max)` | TTFS gesperrt → `LOCKED`. `max` 1…32. `ttsb_db_list` über `kmalloc`, kopieren (344 Byte pro Eintrag). |
| `SB_DB_SET(entry)` | TTFS gesperrt → `LOCKED`. 344 Byte kopieren. `ttsb_db_set` (prüft `app`/`path` NUL-terminiert, `path` absolut normalisiert, `allow ⊆ TTSB_PERSISTABLE`, `deny ⊆ TTOS_CAP_ALL_DEFINED`, `allow & deny = 0`) → 0, `INVAL`, `LIMIT`. Log `TTOS_SBDB_SET app=<app> by=<pid>`. |
| `SB_DB_REMOVE(path, len)` | TTFS gesperrt → `LOCKED`. `len` 0 → `ttsb_db_clear()`, 0, Log `TTOS_SBDB_CLEAR by=<pid>`. `len` ≥ 256 → `NAMETOOLONG`. Sonst kopieren, `ttsb_db_remove`. |
| `POWER(action)` | `action` ∈ {`TTOS_POWER_OFF` 1, `TTOS_POWER_REBOOT` 2}, sonst `INVAL`. `ttos::power::request(action, Reason::USER)` (nur Merken, §10.11 `power.hpp`), Log `TTOS_POWER_REQUEST action=<poweroff\|reboot> by=<pid>`, Rückgabe 0. Den Ablauf führt pid 0 aus (Rev 7 §5.12). |

### 4.13 `DESKTOP`: Semantik (neu, normativ, Owner sched_abi; Ausführung wm)

`int64 DESKTOP(uint32 op, int64 arg, void* buf, size_t len)`. Konstanten und Typen: `abi/sys.h` (§10.11). Unbekannte `op` → `INVAL`.

| op | Cap | Ablauf |
|---|---|---|
| `TTOS_DESK_NOTIFY` (1) | `GUI` | `arg` = Stufe 0–3 (`NotifyLevel`), sonst `INVAL`. `buf` = UTF-8-Text 1…120 Byte ohne Steuerzeichen < 0x20, sonst `INVAL`. Toast `<manifest-name>: <text>` über `Wm::notify`. Höchstens 4 Toasts pro Sekunde und Prozess, sonst `AGAIN`. |
| `TTOS_DESK_LAUNCH` (2) | `GUI` | `buf` = `ttos_desk_launch_t` (272 Byte, `len` muss passen, sonst `INVAL`). `app_id` NUL-terminiert (unbekannte ids meldet `queue_launch` mit `NOENT`). `path` leer oder absolut (normalisiert, ≤ 255). Mit Pfad: Lese-Cap des Pfades über den Prompt-Fluss (§9.3). `Wm::queue_launch(pid, app_id, path)` → 0, `NOENT` (keine Registry-App) oder `LIMIT` (Warteschlange voll). |
| `TTOS_DESK_OPEN_PATH` (3) | Lese-Cap des Pfades; `.elf` zusätzlich `PROC` | `buf` = Pfad (1…255 Byte, mit `user_path` normalisiert). `Vfs::stat` → Fehler durchreichen. `Wm::queue_open_path(pid, norm)` → 0 / `LIMIT`. |
| `TTOS_DESK_TAKE_PATH` (4) | keine | `len` ≥ 256, sonst `INVAL`. `Wm::take_open_path(pid, tmp, 256)` → Länge (0 = nichts wartet), Pfad mit NUL kopieren. |
| `TTOS_DESK_LIST_WINDOWS` (5) | `SYSINFO` | `len` ≥ 96 und Vielfaches von 96, sonst `INVAL`. `Wm::list_windows` (höchstens 16), Felder in `ttos_win_list_entry_t` übertragen, Rückgabe Anzahl. |
| `TTOS_DESK_CLOSE_WINDOW` (6) | `SYS_ADMIN` | `arg` = Fenster-id. Unbekannt → `NOENT`. `Wm::queue_close_window(id)` → 0. (Eigene Fenster schließt ein Programm mit `WIN_DESTROY`.) |
| `TTOS_DESK_PERF` (7) | `SYSINFO` | `len` = 24, sonst `INVAL`. `Wm::perf` → `ttos_wm_perf_t`. |
| `TTOS_DESK_UNLOCK_DIALOG` (8) | `GUI` | TTFS gesperrt → `Wm::show_unlock_dialog()`. Rückgabe 0 (auch wenn schon entsperrt). |

### 4.14 `FS_CTL` und Tresor-Zugriff aus Ring 3 (neu, normativ, Owner sched_abi; Popup wm; Rust rust_drivers)

`int64 FS_CTL(uint32 op, void* buf, size_t len)`. Unbekannte `op` → `INVAL`.

| op | Cap | Ablauf |
|---|---|---|
| `TTOS_FSCTL_STATS` (1) | `SYSINFO` | `len` = 64, sonst `INVAL`. `Vfs::stats` → `ttos_fs_stats_t` (layoutgleich `ttfs_stats_t`). |
| `TTOS_FSCTL_VAULT_STATE` (2) | `SYSINFO` | TTFS gesperrt → `LOCKED`. Sonst `TTOS_VAULT_NONE` 0, `TTOS_VAULT_LOCKED` 1, `TTOS_VAULT_UNLOCKED` 2. |
| `TTOS_FSCTL_VAULT_UNLOCK` (3) | `ttsb_check(VAULT) ≠ DENY` (sonst `PERM`) | TTFS gesperrt → `LOCKED`. Kein Tresor → `NOENT`. Sonst Tresor-Popup (Modus `access`, wenn `vault` noch nicht erteilt, sonst `unlock`) **auch wenn der Tresor offen ist** (bewusste Bestätigung). Ergebnis 1 → 0, 2 → `PERM`. |
| `TTOS_FSCTL_VAULT_LOCK` (4) | `vault` deklariert | TTFS gesperrt → `LOCKED`. Kein Tresor → `NOENT`. `Vfs::vault_lock()`, 0. Log `TTOS_VAULT_LOCK by=<pid>`. |
| `TTOS_FSCTL_VAULT_SETUP` (5) | `vault` deklariert | TTFS gesperrt → `LOCKED`. Stealth → `PERM`. Tresor existiert → `EXIST`. Sonst Tresor-Popup Modus `setup`. Ergebnis 1 → 0 (Tresor eingerichtet und offen, `vault` erteilt), 2 → `PERM`. |

**Tresor-Fluss bei Pfad-Syscalls** (ersetzt für `/home/vault…` den einfachen Prompt-Fluss; gilt für `OPEN`, `STAT`, `READDIR`, `MKDIR`, `UNLINK`, `RENAME`, `MAP_FILE`, `DESKTOP OPEN_PATH/LAUNCH`):

1. `cap = ttsb_cap_for_path(norm, write)`. Ist `cap ≠ VAULT`: unverändert (Rev 7 §9.4).
2. TTFS gesperrt → `LOCKED`.
3. `d = ttsb_check(pid, VAULT)`. `DENY` → `PERM`.
4. `st = Vfs::vault_state()`. `st == NONE` → einfacher Prompt-Fluss wie bisher (Popup ohne Passwort, Ergebnis wie Rev 7).
5. `d == ALLOW` und `st == UNLOCKED` → weiter.
6. Sonst Tresor-Popup: `Wm::vault_prompt_open(pid, app, mode)` mit `mode = (d == ALLOW) ? UNLOCK : ACCESS`. `LIMIT` → `AGAIN`-ähnlich warten wie beim normalen Prompt (E7). Warten auf `Wm::prompt_state` (restartable, Popup-id im Neustart-Kontext).
7. Ergebnis 1: bei `ACCESS` → `ttsb_resolve(pid, VAULT, true)`. Weiter mit der Operation (der Tresor ist jetzt offen).
8. Ergebnis 2: bei `ACCESS` → `ttsb_resolve(pid, VAULT, false)` (Ablehnung gilt für die Lebensdauer des Prozesses wie bei jedem Popup). Bei `UNLOCK` bleibt das Recht bestehen. Rückgabe `PERM`.

- Der Tresor bleibt nach dem Entsperren offen, bis ihn jemand sperrt (TT-Files, `FS_CTL VAULT_LOCK`, TT-Settings), der Auto-Lock (10 min) greift, TTFS gesperrt wird oder das System herunterfährt.
- `vault` bleibt nicht dauerhaft speicherbar und wird nie vorab erteilt (§9.4, §9.11).

---

## 5. Speicher, Initrd, VFS, TTFS, Treiber

### 5.1–5.5, 5.7–5.13

unverändert (Rev 8 §5.1–§5.13). Ergänzung zu §5.11 (Tresor, rust_drivers): **`ttfs_rust_vault_unlock` bei offenem Tresor** prüft das Passwort (gleiche KDF) und liefert 0 bzw. `PERM`, ohne den Zustand zu ändern. `Vfs::vault_unlock` reicht das durch.

### 5.6 Tastatur (`keyboard.hpp` FROZEN-Teile, Owner kernel_core)

Wie Rev 5 §5.6, geändert durch §5.14.

### 5.14 UTF-8-Tastatureingabe (neu, normativ, Owner kernel_core; Verbraucher wm, shell_ui, sched_abi)

**`KeyEvent.cp`** (neues Feld, §10.11): Unicode-Codepoint des erzeugten Zeichens.

| Regel | Festlegung |
|---|---|
| Wertebereich | 0x20–0x7E oder 0xA0–0xFFFF (keine Surrogates). 0 bei Sondertasten (`special ≠ NONE`), reinen Modifikatoren, Steuerzeichen und Tasten ohne Belegung. |
| `ch` | `ch = cp` für `cp < 0x80`, sonst `ch = 0`. Damit bleiben alle bisherigen ASCII-Verbraucher unverändert korrekt. |
| Ctrl | Bei gedrücktem Ctrl gilt weiter Rev 5 §5.6 (`ch` = Kleinbuchstabe der Taste). `cp` = 0. |
| Alt (links) | `cp` wie ohne Alt, `alt = true` (bestehende Semantik für Shortcuts). |
| Caps Lock | wirkt auf Buchstaben einschließlich `ä ö ü` (→ `Ä Ö Ü`). Nicht auf `ß`. |
| Tote Tasten | keine Komposition. Die Taste liefert sofort ihr Zeichen. |
| US-Layout | unverändert, nur ASCII. |
| `typed_text()` | bleibt ASCII (Nicht-ASCII wird dort nicht gespeichert). |

**DE-QWERTZ, zusätzliche Belegung** (Scancode Set 1, Codepoints hexadezimal):

| Scancode | ohne Shift | Shift | AltGr |
|---|---|---|---|
| 0x28 | `ä` E4 | `Ä` C4 | – |
| 0x27 | `ö` F6 | `Ö` D6 | – |
| 0x1A | `ü` FC | `Ü` DC | – |
| 0x0C | `ß` DF | `?` 3F (wie bisher) | `\` (wie bisher) |
| 0x29 | `^` 5E (wie bisher) | `°` B0 | – |
| 0x0D | `´` B4 | `` ` `` 60 | – |
| 0x04 (3) | `3` | `§` A7 | `³` B3 |
| 0x03 (2) | `2` | `"` (wie bisher) | `²` B2 |
| 0x12 (E) | `e` | `E` | `€` 20AC |
| 0x32 (M) | `m` | `M` | `µ` B5 |

Bestehende AltGr-Zeichen (`@ { [ ] } \ ~ |`) bleiben. Alle anderen Tasten unverändert.

**Weitergabe:**
- **wm:** `LineEdit::handle_key` und `TextBuffer::handle_key` fügen `cp ≥ 0xA0` als UTF-8 ein (ohne Ctrl, mit oder ohne AltGr). Spotlight-Eingabe, Unlock-Dialog, Tresor-Popup ebenso. `ttos_event_t.ch` für User-Fenster = `cp` (§6.13).
- **shell_ui:** Ring-0-Apps mit eigener Zeichenverarbeitung (TT-Term-Eingabezeile und Konsolen-Weitergabe an Ring-3-Prozesse, Such- und Eingabefelder ohne `LineEdit`) nutzen `cp` und schreiben UTF-8. TT-Term schickt UTF-8-Bytes in `stdin` der Prozesse.
- **sched_abi:** Python `tt_ui`: Tastaturereignisse liefern `ch` als `str` mit genau dem Codepoint (`""` bei 0). **wm:** JS `tt_ui` (`mod_tt_ui.c`) ebenso als String. Eingabefelder in Python/JS profitieren über TT-UI.
- **Font:** Darstellung wie Rev 7 §6.10 (alle Zeichen dieser Tabelle sind im Font enthalten).

---

## 6. Window-Server & TT-UI (Owner wm)

### 6.1–6.3, 6.5, 6.8–6.12

unverändert (Rev 8 §6.1–§6.12).

### 6.4 Globale Shortcuts & Eingabe-Routing (normativ)

Wie Rev 8 §6.4. Geändert: **Priorität 1 (Popup)** reagiert auf die Tasten aus §6.14. Ist ein Tresor-Popup aktiv, gehen alle Zeichen in dessen Passwortfeld.

### 6.6 Popups

Wie Rev 7 §6.6, ergänzt durch §6.14.

### 6.7 Top-Bar, Dock, Overlays

Wie Rev 8 §6.7. Ergänzt: Der Dock-Punkt „läuft“ gilt für Programm-Apps, solange ihr Prozess lebt. Klick auf das Dock-Symbol → `Wm::launch(id, nullptr)` (Einzelinstanz, §6.13).

### 6.13 Programm-Apps und User-Fenster (neu, normativ, Owner wm)

**Programm-Apps** (Registry-Eintrag mit `program ≠ nullptr`, §7.21):

1. **`Wm::launch(id, path)`** (und `launch_ex`): Für Programm-Apps gilt:
   - Läuft ein Prozess dieser App (wm merkt sich pro App-id den pid, gesetzt beim Start, gelöscht in `proc_exited`): Ist `path ≠ nullptr`, wird er in die Pfad-Ablage dieses pid gelegt (ein Eintrag, 256 Byte, ein neuer Pfad ersetzt den alten) und an das **erste** Fenster des pid ein Ereignis `TTOS_EV_OPEN_PATH` gestellt. Das erste Fenster wird fokussiert (auch aus dem minimierten Zustand). Rückgabe pid.
   - Sonst: `proc::spawn(program, nullptr, nullptr, 0)`. Erfolg → pid merken, Pfad (falls vorhanden) in die Ablage, Log `TTOS_APP_OPEN id=<id> pid=<n>`. Fehler → Log `TTOS_APP_FAIL id=<id> err=<e>`, Toast `<Titel> konnte nicht starten`, Rückgabe Fehler.
   - Einzelinstanz gilt auch, solange der Prozess noch kein Fenster hat.
   - Built-in-Apps: unverändert, Rückgabe 0, Log wie bisher `TTOS_APP_OPEN id=<id>`.
2. **Fenster-Zuordnung:** Das erste `uwin_create` eines gemerkten pid setzt `WinListEntry.app_id` = Registry-id (sonst `"user"`) und loggt `TTOS_APP_WINDOW id=<id> pid=<n> win=<win_id>`. Weitere Fenster desselben pid bekommen dieselbe app_id (Dialoge).
3. **Prozessende:** `Wm::proc_exited(pid)` löscht die Zuordnung und die Pfad-Ablage, Log `TTOS_APP_EXIT id=<id> pid=<n>` (nur für Programm-Apps).
4. **`Wm::open_path`:** wie Rev 5, die Handler-App kann eine Programm-App sein (z. B. Verzeichnis → `files`).
5. **Desktop-Warteschlange** (E17): `queue_launch`, `queue_open_path`, `queue_close_window` legen höchstens 8 Aufträge ab (`LIMIT`). `tick_and_render` arbeitet pro Frame alle ab: `launch`, `open_path`, `close_window`. Toasts bei Fehlern wie oben.

**User-Fenster:**

6. **Resize:** `ttos_win_desc_t.flags` darf `TTOS_WIN_F_RESIZABLE` enthalten (andere Bits → `INVAL`). Dann wird die Surface in **Maximalgröße** angelegt (`TTOS_WIN_MAX_W × TTOS_WIN_MAX_H`, `stride_px` = `TTOS_WIN_MAX_W`), die Inhaltsgröße ist zunächst die angeforderte. Das Fenster bekommt den Resize-Griff (12 × 12 px) und den Maximieren-Knopf wie Built-in-Fenster. Grenzen: `TTOS_WIN_MIN_*` … `TTOS_WIN_MAX_*` und die Arbeitsfläche. Jede Größenänderung stellt `TTOS_EV_RESIZE` mit `x = Breite`, `y = Höhe` (Inhalt) in die Warteschlange (zusammengefasst: höchstens ein RESIZE wartet, der neueste gewinnt). Der Compositor zeigt den Bereich `(0, 0, w, h)` der Surface. `WIN_PRESENT` mit Rechteck wird auf die aktuelle Größe beschnitten. Fenster ohne Flag: unverändert.
7. **Mausrad:** Rad-Ereignisse über einem User-Fenster (oberstes Fenster unter dem Zeiger, mit oder ohne Fokus) → `TTOS_EV_WHEEL` mit `x`, `y` = Inhaltsposition, `key` = Schritte als `int32` (+1 = nach oben, −1 = nach unten), `buttons`, `mods`. Aufeinanderfolgende Rad-Ereignisse werden zusammengefasst (Summe), solange keines abgeholt wurde.
8. **`uwin_pending(pid, handle)`:** 1, wenn die Ereigniswarteschlange des Fensters nicht leer ist, sonst 0. `BADF` für fremde oder ungültige Handles.
9. **`ttos_event_t.ch`** bei `KEY_DOWN` = `KeyEvent.cp` (Unicode-Codepoint, §5.14), bei allen anderen Ereignissen 0.

### 6.14 Popups per Tastatur und Tresor-Popup (neu, normativ, Owner wm)

**Sandbox-Popup** (Rev 7 §6.6):
- Beim Öffnen Log `TTOS_PROMPT_OPEN id=<id> pid=<n> app=<name> cap=<kw>`. Der Abschluss-Log `TTOS_PROMPT pid=<n> cap=<kw> result=<…>` bleibt **wörtlich** wie bisher.
- Tasten: `Esc` → Ablehnen (wie bisher). **`Alt+E`** (linkes Alt, `ch == 'e'`) → Einmal erlauben. **`Alt+I`** → Immer erlauben, nur wenn der Knopf angezeigt wird, sonst ohne Wirkung. `Enter` und alle anderen Tasten: ohne Wirkung.
- Die Knöpfe tragen den Hinweis `(Alt+E)` bzw. `(Alt+I)` in `MUTED` darunter.
- `SYS_ADMIN`-Popups zeigen den Text in `DANGER`-Farbe und nie `[ Immer erlauben ]` (nicht speicherbar).

**Tresor-Popup** (`Wm::vault_prompt_open`, gleiche Warteschlange und gleiches Zustandsmodell wie Sandbox-Popups, eigenes Layout, modal):

| Modus | Text | Felder | Knöpfe |
|---|---|---|---|
| `ACCESS` (1) | `<app> (PID n) moechte auf den Tresor (/home/vault) zugreifen.` | Passwort | `[ Ablehnen ]` `[ Entsperren ]` |
| `UNLOCK` (2) | `Tresor ist gesperrt. <app> (PID n) braucht das Tresor-Passwort.` | Passwort | wie oben |
| `SETUP` (3) | `<app> (PID n) moechte einen Tresor einrichten.` | Passwort, Wiederholen | `[ Abbrechen ]` `[ Einrichten ]` |

- Beim Öffnen Log `TTOS_VAULT_PROMPT_OPEN id=<id> pid=<n> app=<name> mode=<access|unlock|setup>`.
- Felder sind `LineEdit` mit `set_secret(true)`, Anzeige als `*`. Zeichen (auch UTF-8, §5.14), `Backspace`, `Entf`, Pfeile wie `LineEdit`. `Tab` wechselt das Feld (SETUP). **`Enter`** = rechter Knopf, **`Esc`** = linker Knopf. Mausklicks auf Felder und Knöpfe.
- **ACCESS/UNLOCK, Enter:** leeres Feld → nichts. Sonst `Vfs::vault_unlock(pw)` (in pid 0, E18): 0 → Ergebnis 1. `PERM` → Feld leeren, Zeile `Falsches Passwort (noch <k> Versuche)` in `DANGER`. Nach **3** Fehlversuchen → Ergebnis 2. `IO` (beschädigt) → Ergebnis 2 mit Toast `Tresor beschaedigt`.
- **SETUP, Enter:** Länge `TTFS_VAULT_PW_MIN`…`TTFS_VAULT_PW_MAX` und beide Felder gleich, sonst Fehlerzeile `Mind. 4 Zeichen` bzw. `Passwoerter stimmen nicht ueberein`. Dann `Vfs::vault_setup(pw)` → 0 → Ergebnis 1, sonst Ergebnis 2.
- Zeitlimit **60 s** (`TTOS_VAULT_PROMPT_TIMEOUT_MS`) → Ergebnis 2. Stirbt der Prozess → Ergebnis 2.
- Abschluss-Log `TTOS_VAULT_PROMPT pid=<n> app=<name> mode=<m> result=<allow|deny|timeout> tries=<k>` (`k` = Anzahl der Prüfversuche mit Enter). Das Passwort erscheint nie im Log.
- Passwortpuffer werden nach jeder Prüfung und beim Schließen genullt.
- `prompt_state(id)` liefert 0 (offen), 1 (erfolgreich) oder 2 (abgelehnt, Zeitlimit, Fehlversuche, Prozess tot).

---

## 7. Apps, Programme & Runtimes

### 7.1 Registry & Dock-Reihenfolge

Wie Rev 7 §7.1. Reihenfolge und ids bleiben (`term code files sec ai monitor settings`). Neu: Feld `AppInfo.program` (§7.21, §10.11).

### 7.2 Built-in-Apps (Ring 0)

Ring 0 bleiben **TT-Term, TT-Code, TT-AI, TT-Settings, TT-Sec** mit dem Umfang aus Rev 8 §7.2. **TT-Monitor und TT-Files** laufen ab M7b als Programme (§7.22, §7.23). Ihre Ring-0-Quellen (`kernel/apps/monitor/**`, `kernel/apps/files/**`) und die Fabriken `create_monitor_app`, `create_files_app` werden **entfernt**.

Änderungen in Ring-0-Apps (shell_ui):

| App | Änderung |
|---|---|
| **TT-Sec** | Capture und Scanner über `ttnet_cap_acquire/release` und `ttnet_scan_acquire/release` mit Besitzer `TTNET_OWNER_SEC` (§8.14). Ist ein Ring-3-Prozess Besitzer, zeigt der jeweilige Bereich `Belegt von <app> (PID <n>)` und deaktiviert Start. Tab `Sandbox` kennt die Keywords `net_raw` und `sys_admin`. |
| **TT-Term** | Eingabe mit `KeyEvent.cp` (UTF-8), Weitergabe an Konsolen-Prozesse als UTF-8. Befehle, die Monitor oder Files öffnen (`open`, `files`, …), laufen über `Wm::launch`/`open_path` (Prozess). |
| **TT-Settings** | `System`: `Build: TTOS 1.0 (dev\|release), Spec Rev 9`. `Sicherheit` → dauerhafte Rechte zeigen `net_raw`. |
| **Spotlight** | unverändert. App-Treffer `monitor`/`files` starten Prozesse über `Wm::launch`. |
| alle | Texteingaben ohne `LineEdit` übernehmen `cp` (§5.14). |

### 7.3 TT-Shell (in TT-Term)

unverändert (Rev 8 §7.3), außer UTF-8-Eingabe (§5.14).

### 7.4 Ring-3-Programme in `/bin`

| Programm | Owner | Manifest-Caps | Verhalten |
|---|---|---|---|
| **`tt_monitor`** | shell_ui | `name=tt_monitor`, `caps=gui,sysinfo,ai,sys_admin`, `system=1`, `description=TT-Monitor` | §7.22 |
| **`tt_files`** | shell_ui | `name=tt_files`, `caps=gui,fs_read,fs_write,vault,clipboard,proc,sysinfo,ai`, `system=1`, `description=TT-Files` | §7.23 |
| `selftest` | shell_ui | console gui fs_read fs_write proc sysinfo clipboard ai **vault** (weiter ohne `net`, ohne `net_raw`, ohne `sys_admin`) | §11.4, **Prüfungen 1–48** |
| `nettest` | shell_ui | wie Rev 8 **+ `net_raw`** | neue Unterbefehle `poll`, `raw deny`, `raw allow` (§11.4) |
| übrige | wie Rev 8 | wie Rev 8 | unverändert |

**`userspace/share/` (shell_ui):** `js/net_async.js` (§11.4), `js/examples/async_echo.js` (Beispiel: `connect_async` + `recv_async` gegen `<host> <port>`), `README.txt` bekommt die Abschnitte `TT-Monitor und TT-Files als eigene Programme`, `Tresor-Passwort im Popup`, `Tastatur: Umlaute, ss, Euro (AltGr+E)`, `Popups per Tastatur (Esc, Alt+E, Alt+I)`, `Neue Rechte net_raw und sys_admin`, `JS: socket.connect_async / recv_async`.

### 7.5 Run-Integration

unverändert (Rev 8 §7.5).

### 7.6 TT-UI (Ring 3, `tt_ui.h` FROZEN, Owner wm)

Wie Rev 7 §7.6. **Erweitert in Rev 9 nach §7.24.** Text ist UTF-8, Tastaturereignisse tragen Codepoints (§5.14).

### 7.7 MicroPython-Runtime `/bin/python.elf` (Owner sched_abi)

Wie Rev 8 §7.7. Geändert: `tt_ui`-Tastaturereignisse liefern `ch` als Codepoint-String (§5.14). `ttos.cap_request` kennt die Keywords `net_raw` und `sys_admin`. Keine weiteren neuen Funktionen.

### 7.8 Bekannte Einschränkungen nach M7b (bewusst)

- Wie Rev 8 §7.8.
- TT-Code, TT-AI, TT-Settings, TT-Sec und TT-Term laufen weiter in Ring 0 (M7c).
- TT-Files in Ring 3 sieht `/system` nicht (hart verweigert, `FS_SYSTEM`). Dateien über 48 KiB lassen sich nicht kopieren (außer Boot-Modul-Dateien lesen).
- Keine toten Tasten, keine Eingabe außerhalb der Tabelle §5.14.
- Promise-Sockets nur in JS. DNS-Auflösung in `connect_async` blockiert (bis 5 s).
- `NET_POLL` meldet Bereitschaft nur für Sockets, Fenster und KI-Streams (keine Dateien, keine Konsole).
- Ring-3-Fenster haben höchstens 1024 × 680 Pixel Inhalt.

### 7.9 QuickJS-Runtime `/bin/qjs.elf` (Owner sched_abi)

Wie Rev 8 §7.9. Geändert: `qjs_port.h` und die Schleife nach §7.25, Modul `socket` um die Promise-Methoden erweitert (§7.25). `tt_ui`-Tastaturereignisse liefern Codepoint-Strings (wm, `mod_tt_ui.c`).

### 7.10–7.20

unverändert (Rev 8 §7.10–§7.20). §7.17 (Tresor in TT-Files) gilt ab M7b für die Ring-3-Version nach §7.23.

### 7.21 Ring-3-Apps: Plattformvertrag (neu, normativ)

1. **Registry** (`registry.hpp`, shell_ui): `AppInfo.program` = absoluter Pfad des Programms für Ring-3-Apps, sonst `nullptr`. Für Ring-3-Apps ist `create = nullptr`. M7b: `monitor` → `/bin/tt_monitor.elf`, `files` → `/bin/tt_files.elf`. Titel, Glyphe, Farbe, Standardgröße und Endungen bleiben.
2. **Start:** ausschließlich über `Wm::launch`/`open_path` (§6.13). Ohne Konsole, `parent_pid` 0, keine Argumente. Ein Startpfad kommt über `DESKTOP TAKE_PATH`.
3. **Pflichtverhalten jeder Ring-3-App:**
   - Fenster mit `ttui_window_create_ex(…, TTUI_WIN_RESIZABLE)`, Titel = Registry-Titel (ggf. mit Zusatz, z. B. `TT-Files - /home`), Größe = `default_w × default_h` (auf `TTOS_WIN_MAX_*` beschnitten).
   - Nach dem ersten `WIN_PRESENT` eine Zeile auf `stdout`: `[tt_<app>] ready` (Files: `[tt_files] ready path=<pfad>`). Ohne Konsole landet sie im Serial-Log.
   - Beim Start und bei jedem `TTOS_EV_OPEN_PATH`: `ttos_desk_take_path` und den Pfad anzeigen.
   - `TTOS_EV_CLOSE` bzw. TT-UI `on_close` → Programmende mit Exit 0.
   - Hinweise und Fehlermeldungen als Toast über `ttos_desk_notify`.
   - Keine Prompt- oder Dateiinhalte im Serial-Log.
4. **Rechte:** `system=1` im Manifest (§9.11). Gefährliche Caps (`vault`, `sys_admin`) fragen beim ersten Gebrauch.
5. **Theme:** TT-UI liest Hell/Dunkel bei `REDRAW`/`FOCUS_IN` (Rev 7 §7.6).

### 7.22 TT-Monitor in Ring 3 `/bin/tt_monitor.elf` (neu, normativ, Owner shell_ui)

Funktionsumfang wie die Ring-0-Version (Rev 8 §7.2), aufgeteilt in **Tabs** (`ttui_add_tabs`):

| Tab | Inhalt |
|---|---|
| `Uebersicht` | CPU-Last (Canvas-Sparkline der letzten 60 s aus `sysinfo.cpu_load_permille`), `RAM: <used>/<total> MiB`, `Heap: …`, `Netz (<nic>): <ip> rx <rate>/s tx <rate>/s, Verbindungen <n>` aus `NET_INFO`, `Desktop: <fps> FPS, Frame <avg>/<max> us` aus `DESKTOP PERF`, `KI: <lokal\|Host> · Engine <zustand> <modell> · <x.y> tok/s` aus `ttos_ai_info` |
| `Prozesse` | Liste `PID`, `Name`, `Zustand`, `CPU-Ticks`, `Speicher`, `Caps` (Keywords aus einer eigenen Tabelle aller 13 Caps), sortierbar. Knopf `[ Beenden ]` und Kontextmenü `Beenden` → `ttos_kill(pid)` (fremde Prozesse → `sys_admin`-Popup). `PERM` → Toast `Beenden abgelehnt`. pid 0 nicht beendbar (Knopf deaktiviert). |
| `Fenster` | Liste `Titel`, `App`, `Besitzer`, `Status` (`Fokus`/`Minimiert`) aus `DESKTOP LIST_WINDOWS`. `[ Schliessen ]` → `DESKTOP CLOSE_WINDOW` (`sys_admin`). |

- Aktualisierung jede Sekunde (`ttui_add_timer`, 1000 ms), Auswahl bleibt über den pid bzw. die Fenster-id erhalten.
- Fenster veränderbar, Listen mit Ankern `LEFT|TOP|RIGHT|BOTTOM`, Mausrad in Listen.

### 7.23 TT-Files in Ring 3 `/bin/tt_files.elf` (neu, normativ, Owner shell_ui)

Funktionsumfang wie die Ring-0-Version (Rev 7 §7.2, §7.17) mit diesen Regeln:

- **Seitenleiste** (Liste): `Home /home`, `Projects /home/projects`, `Documents /home/documents`, `Vault /home/vault`, `Programme /bin`, `Share /share`, `Modelle /models`, `Temp /tmp`. `System /system` erscheint mit dem Hinweis `geschuetzt` und zeigt beim Öffnen `Systembereich: nur ueber TT-Settings` (kein Zugriff aus Ring 3).
- **Hauptliste** (Tabelle `Name`, `Groesse`, `Typ`), Verzeichnisse zuerst, sortierbar, Mausrad, Tastatur (`Enter` öffnen, `Backspace` eine Ebene hoch, `Entf` löschen, `F2` umbenennen, `Ctrl+C`/`Ctrl+V` Datei kopieren/einfügen), Doppelklick öffnet. Pfadzeile oben (Eingabefeld, `Enter` wechselt). Statuszeile `Eintraege: <n>` und `Zwischenablage: <name>`.
- **Werkzeugleiste** und **Kontextmenü** (Rechtsklick): `Oeffnen`, `Neuer Ordner…`, `Neue Datei…`, `Umbenennen…`, `Kopieren`, `Einfuegen`, `Loeschen`, `Pfad kopieren`. Namen über `ttui_input_dialog`, Löschen über `ttui_confirm` (`Wirklich loeschen: <name>?`). Verzeichnisse werden rekursiv in Ring 3 gelöscht (Tiefe ≤ 16).
- **Öffnen:** Verzeichnis → in TT-Files wechseln. Datei → `ttos_desk_open_path(path)` (Desktop wählt den Handler, z. B. TT-Code). `.elf` startet ein Programm (`proc`).
- **Kopieren:** Lesen und Schreiben in Ring 3 (≤ 48 KiB, `TOOBIG` → Toast `Datei zu gross`). Tresor-Dateien werden beim Schreiben vom Kernel versiegelt (Rev 7 §5.11).
- **TTFS gesperrt** (`sysinfo.ttfs_unlocked == 0`): Hinweis `TTFS Volume ist gesperrt.` und `[ Entsperren ]` → `DESKTOP UNLOCK_DIALOG`. Nach dem Entsperren (bei `FOCUS_IN` oder Timer 1 s) neu laden.
- **Tresor** (`FS_CTL VAULT_STATE`): `NONE` → `[ Tresor einrichten… ]` → `FS_CTL VAULT_SETUP` (Popup). `LOCKED` → `Tresor gesperrt` + `[ Entsperren ]` → `FS_CTL VAULT_UNLOCK` (Popup). `UNLOCKED` → Zeile `Tresor offen - sperrt nach 10 min ohne Zugriff` + `[ Sperren ]` → `FS_CTL VAULT_LOCK`. TT-Files fragt **nie** selbst nach einem Passwort.
- Schreibgeschützte Bereiche (`/bin`, `/share`, `/models`) deaktivieren Schreibaktionen (`stat.read_only`).
- Startpfad: `TAKE_PATH`, sonst `/home`. Fenstertitel `TT-Files - <pfad>`.

### 7.24 TT-UI-Erweiterungen (neu, normativ, Owner wm; Header §10.11)

1. **Fenster:** `ttui_window_create_ex(title, w, h, flags)` mit `TTUI_WIN_RESIZABLE` (→ `TTOS_WIN_F_RESIZABLE`). `ttui_window_create` = `…_ex(…, 0)`. Bei `TTOS_EV_RESIZE`: neue Größe übernehmen, **Anker** aller Widgets anwenden, `on_resize`-Callback, ganzes Fenster neu zeichnen und präsentieren.
2. **Anker** (`ttui_set_anchor`): `LEFT|TOP` (Standard) = feste Position. `RIGHT` zusätzlich zu `LEFT` → Breite wächst mit, nur `RIGHT` → x wandert mit. Ebenso `TOP`/`BOTTOM` für y/Höhe. Bezug ist die Größe beim Anlegen des Widgets bzw. beim letzten `ttui_set_rect`.
3. **Eltern und Seiten** (`ttui_set_parent(win, id, parent, page)`): `parent` 0 = Fenster. Eltern dürfen `TTUI_TABS` (dann `page` = Tab-Index, sichtbar nur bei aktivem Tab) oder `TTUI_SCROLL` (`page` 0, Koordinaten relativ zum Inhalt, verschoben um den Scroll-Wert, auf den Bereich beschnitten) sein. Verschachtelung höchstens `TTUI_MAX_DEPTH` (4). Koordinaten von Kindern sind relativ zum Inhaltsbereich des Elternteils.
4. **Liste/Tabelle** (`TTUI_LIST`): bis 8 Spalten, bis 1024 Zeilen, Zelltext ≤ 127 Byte (UTF-8, gekürzt mit `...`), Zeilenhöhe 22 px, Kopfzeile 24 px (ohne Spalten: keine Kopfzeile, eine Spalte). Jede Zeile trägt einen `int64`-Wert (`data`). Einzelauswahl. Tasten (bei Fokus): Pfeile, `PageUp/Down`, `Home/End`, `Enter` → `on_activate`. Doppelklick → `on_activate`. Rechtsklick → Auswahl + `on_context`. Klick auf die Kopfzeile sortiert nach der Spalte (zweiter Klick: absteigend): Sind beide Zellen Dezimalzahlen (optional mit Einheit nach einem Leerzeichen), numerisch, sonst ohne Groß-/Kleinschreibung. `ttui_list_sort` sortiert programmatisch. Zeilenindizes sind Anzeige-Positionen, `data` bleibt an der Zeile. Mausrad: 3 Zeilen pro Schritt. Eigener Scrollbalken.
5. **Tabs** (`TTUI_TABS`): bis 8 Reiter, Reiterleiste 28 px, Inhalt darunter. `ttui_get_value`/`ttui_set_value` = aktiver Reiter. `on_change` bei Wechsel per Maus oder `Ctrl+Tab`.
6. **Scrollbereich** (`TTUI_SCROLL`): Inhaltshöhe über `ttui_scroll_set_content`, Scrollbalken rechts (12 px), Mausrad (40 px pro Schritt), `ttui_scroll_to`, `ttui_get_value` = aktueller Versatz.
7. **Menüs:** `ttui_popup_menu(win, x, y, items, n, on_pick, user)` öffnet ein modales Menü im Fenster (bis 16 Einträge, `"-"` = Trenner, führendes `!` = deaktiviert). Auswahl mit Maus oder Pfeilen + `Enter`, `Esc`/Klick daneben → `on_pick(…, -1, …)`. `ttui_add_menu_button` = Knopf mit Pfeil, der dieses Menü unter sich öffnet. Einträge werden kopiert.
8. **Dialoge** (modal für `win`, eigenes TT-UI-Fenster desselben Prozesses, das Elternfenster ignoriert solange Maus und Tastatur):
   - `ttui_file_dialog(win, mode, title, start_dir, extensions, on_done, user)`: Modi `TTUI_FD_OPEN`, `TTUI_FD_SAVE`, `TTUI_FD_DIR`. Pfadzeile, Liste (Verzeichnisse zuerst), Dateiname (SAVE), Filter nach Endungen (`"txt py"`, NULL = alle), `[ Abbrechen ]`, `[ Oeffnen ]`/`[ Speichern ]`/`[ Waehlen ]`. SAVE auf eine vorhandene Datei fragt `Ersetzen?`. Ergebnis: absoluter normalisierter Pfad oder NULL.
   - `ttui_confirm(win, title, text, buttons, n, on_done, user)`: 1–3 Knöpfe, Ergebnis = Index oder −1 (`Esc`/Schließen). `Enter` = letzter Knopf.
   - `ttui_input_dialog(win, title, label, initial, on_done, user)`: einzeiliges Feld, `Enter`/`[ OK ]` → Text, `Esc` → NULL.
   - Ein Dialog gleichzeitig pro Elternfenster (`LIMIT`).
9. **Textauswahl** in `TTUI_INPUT` und `TTUI_TEXTBOX`: Shift + Pfeile/`Home`/`End` (Input), Maus ziehen, Doppelklick = Wort, `Ctrl+A` = alles. Auswahl hervorgehoben (`ACCENT` mit 30 % Deckung). `ttui_copy` kopiert die Auswahl, wenn vorhanden, sonst den ganzen Text (bisheriges Verhalten). `ttui_cut` und Tippen/`Backspace`/`Entf`/`ttui_paste` ersetzen bzw. löschen die Auswahl (Input). `Ctrl+C`/`Ctrl+X`/`Ctrl+V` in fokussierten Widgets wie Rev 7. `ttui_get_selection`/`ttui_set_selection` in Byte-Offsets (an Codepoint-Grenzen gerundet).
10. **Mausrad:** Liste, Textbox und Scrollbereich verbrauchen es. Canvas bekommt `TTOS_EV_WHEEL` über `on_mouse`. Sonst geht es an den Scrollbereich-Vorfahren des Widgets unter dem Zeiger.
11. **UTF-8-Eingabe:** `TTUI_INPUT` fügt jeden Codepoint ≥ 0x20 (ohne Ctrl/Alt) als UTF-8 ein. `ttui_on_key` bekommt Ereignisse mit Codepoint in `ch`.
12. **Schleifen-Integration** (für QuickJS, §7.25): `ttui_poll_items(out, max)` füllt je offenes Fenster einen `ttos_poll_item_t` (`kind = WINDOW`, `events = IN`) und liefert die Anzahl. `ttui_next_timer_ms()` = Millisekunden bis zum nächsten TT-UI-Timer (0 = fällig, −1 = keiner). `ttui_pump` wartet intern über `NET_POLL` auf alle Fenster (statt reihum `WIN_POLL`).
13. **Grenzen:** `TTUI_MAX_WIDGETS` bleibt 64 pro Fenster. Listen-Speicher per `malloc` (wird bei `ttui_window_destroy` freigegeben).

### 7.25 Promise-basierte JS-Sockets und Event-Quellen (neu, normativ, Owner sched_abi)

**`qjs_port.h`** (§10.11): `qjs_add_event_source(kind, handle, events, deadline_ms, cb, opaque)` → Quellen-id ≥ 1 oder −1 (mehr als `QJS_MAX_EVENT_SOURCES` = 24). `qjs_remove_event_source(id)`. Quellen sind **einmalig**: Vor dem Aufruf von `cb` wird die Quelle entfernt. `cb(ctx, id, revents, opaque)` bekommt `revents` aus `NET_POLL` oder `QJS_EV_TIMEOUT` (Frist erreicht) bzw. `QJS_EV_CANCEL` (über `qjs_cancel_event_sources_for(handle)` beim Schließen).

**Schleife** (`qjs_loop_run`, ersetzt Rev 5 §7.9.3 Schritt „warten“):
1. Jobs ausführen (`qjs_run_jobs`), fällige JS-Timer ausführen.
2. Ende, wenn keine Jobs, keine Timer, keine offenen TT-UI-Fenster und keine Event-Quellen mehr bestehen (Exit wie bisher).
3. Frist = Minimum aus nächstem JS-Timer, `ttui_next_timer_ms()` und der frühesten Quellen-Frist (−1 = unbegrenzt).
4. `items` = `ttui_poll_items` + alle Quellen. `NET_POLL(items, n, frist)`. Gibt es keine Einträge, `ttos_sleep_ms(frist)`.
5. Fensterbereitschaft oder fälliger TT-UI-Timer → `ttui_pump(0)`. Für jede bereite Quelle (oder abgelaufene Frist) `cb` aufrufen. Danach zurück zu 1.

**JS-API** (Modul `socket`, zusätzlich zu Rev 6 §7.13):

| Aufruf | Ergebnis |
|---|---|
| `socket.connect_async(host, port, timeout_ms = 10000)` | `Promise<TcpSocket>`. Dotted-IP sofort, Namen über `NET_RESOLVE` (blockierend, 5 s). `NET_SOCKET`, `NET_CONNECT(…, 0)`: 0 → erfüllt. `AGAIN` → Quelle `SOCKET, OUT`, bei Bereitschaft erneut `NET_CONNECT(…, 0)`. Fehler → `reject(ttos.OSError)`, Frist → `OSError(-20)`. Der Socket wird bei Fehlern geschlossen. |
| `TcpSocket.recv_async(max = 4096, timeout_ms = -1)` | `Promise<Uint8Array \| null>`: ≥ 1 Byte oder `null` bei EOF. `max` 1…8192 (sonst `TypeError`/`OSError(-9)` wie `recv`). Erst `NET_RECV(…, 0)`; `AGAIN` → Quelle `IN`. |
| `TcpSocket.recv_text_async(max, timeout_ms)` | wie oben, Ergebnis String (ungültiges UTF-8 → U+FFFD) oder `null`. |
| `TcpSocket.send_async(data, timeout_ms = -1)` | `Promise<number>`: sendet alles (String als UTF-8 oder `Uint8Array`/`ArrayBuffer`), wartet bei `AGAIN` auf `OUT`. Ergebnis = Byteanzahl. |
| `TcpServer.accept_async(timeout_ms = -1)` | `Promise<TcpSocket>` über Quelle `IN` und `NET_ACCEPT(…, 0)`. |
| `UdpSocket.recv_from_async(max = 1472, timeout_ms = -1)` | `Promise<{data: Uint8Array, host: string, port: number}>`. |

- Höchstens ein ausstehender Empfang (`recv*_async`/`accept_async`/`recv_from_async`) und ein ausstehendes `send_async` pro Socket. Ein zweiter → Promise wird mit `ttos.OSError(-18)` (`LIMIT`) abgelehnt.
- `close()` lehnt ausstehende Promises mit `ttos.OSError(-14)` (`BADF`) ab (über `QJS_EV_CANCEL`), danach wie bisher.
- Die blockierenden Methoden bleiben unverändert. Mischen ist erlaubt, solange nicht gleichzeitig dieselbe Richtung ansteht (`LIMIT`).
- Unbehandelte Ablehnungen beenden das Programm wie bisher mit Exit 1 (Rev 5 §7.9.3).

---

## 8. Grenze C++ ↔ Rust (`abi/kernel_rust.h` FROZEN, **erweitert in M7b**)

### 8.1 Regeln

Wie Rev 8 §8.1. Neu:
- **R20:** `ttnet_sock_poll` ruft nur `kernel/syscall/sys_netraw.cpp`. `ttnet_cap_acquire/release` und `ttnet_scan_acquire/release` rufen nur `sys_netraw.cpp` (Ring 3) und TT-Sec (shell_ui, Besitzer `TTNET_OWNER_SEC`). `ttsb_proc_system_grant` ruft nur `proc::spawn`.
- **R21:** Capture-Inhalte, Scan-Ziele und Passwörter werden in Rust nie geloggt.

### 8.2 Funktionstabelle

Wie Rev 8 §8.2, zusätzlich:

| Funktion(en) | Implementiert in | Aufgerufen von | Kontext |
|---|---|---|---|
| `ttnet_sock_poll` | `rust_modules/net_sec` | `sys_netraw.cpp` | Syscall |
| `ttnet_cap_acquire/release/owner`, `ttnet_scan_acquire/release/owner` | `net_sec` | `sys_netraw.cpp`, TT-Sec | Syscall oder pid 0 |
| `ttsb_proc_system_grant` | `rust_modules/sandbox` | `proc::spawn` | pid 0 oder Syscall |

### 8.3–8.13

unverändert (Rev 8 §8.3–§8.13). Ergänzungen:
- §8.3: `abi.rs` spiegelt `TTOS_CAP_NET_RAW`, `TTOS_CAP_SYS_ADMIN`, `TTOS_CAP_ALL_DEFINED = 0x1FFF`, `TTSB_PERSISTABLE` (neu mit `NET_RAW`), `TTSB_SYSTEM_GRANT`, `TTNET_POLL_*`.
- §8.9: `ttsb_db_set` und das Laden akzeptieren `allow ⊆ TTSB_PERSISTABLE` (jetzt mit `NET_RAW`). Bestehende Dateien bleiben gültig.
- §8.11: `ttos_rust_wipe` setzt zusätzlich die Besitzer von Capture und Scanner zurück.

### 8.14 Erweiterung von `abi/kernel_rust.h` in Rev 9 (FROZEN, ändert rust_drivers wörtlich; Semantik normativ)

**Semantik:**

| Funktion | Verhalten |
|---|---|
| `ttnet_sock_poll(pid, h)` | Handle gehört nicht `pid` oder ist geschlossen → `BADF`. Sonst Maske nach §4.10 Nr. 5 (`TTNET_POLL_*`, Werte identisch zu `TTOS_POLL_*`). Nie blockierend, keine Nebenwirkung. |
| `ttnet_cap_acquire(owner, f)` | `owner` 0 → `INVAL`. Besitzer frei oder `owner` → Besitzer = `owner`, Ring leeren (nullen), Filter setzen, Aufzeichnung an, 0. Sonst `LIMIT`. |
| `ttnet_cap_release(owner, clear)` | Besitzer ≠ `owner` → `NOENT`. Aufzeichnung aus. `clear` → Ring nullen und Besitzer = 0. 0. |
| `ttnet_cap_owner()` | aktueller Besitzer, 0 = frei |
| `ttnet_scan_acquire(owner, req)` | `owner` 0 → `INVAL`. Fremder Besitzer → `LIMIT`. Sonst wie `ttnet_scan_start` (Prüfungen, `INVAL`, `NETDOWN`), bei Erfolg Besitzer = `owner`, alte Ergebnisse genullt. |
| `ttnet_scan_release(owner, clear)` | Besitzer ≠ `owner` → `NOENT`. Laufenden Scan stoppen. `clear` → Ergebnisse nullen, Besitzer = 0. 0. |
| `ttnet_scan_owner()` | aktueller Besitzer |
| bestehende `ttnet_cap_start(f)` | = `ttnet_cap_acquire(TTNET_OWNER_SEC, f)`, Ergebnis verworfen |
| bestehende `ttnet_cap_stop()` | = `ttnet_cap_release(TTNET_OWNER_SEC, false)` |
| bestehende `ttnet_cap_clear()` | nur wenn Besitzer 0 oder `TTNET_OWNER_SEC`: Ring nullen (Besitzer bleibt) |
| bestehende `ttnet_cap_list/data` | unverändert (liefern den Ring unabhängig vom Besitzer; nur sched_abi und TT-Sec rufen sie, die Besitzerprüfung macht der Aufrufer) |
| bestehende `ttnet_scan_start(req)` | = `ttnet_scan_acquire(TTNET_OWNER_SEC, req)` (jetzt auch `LIMIT`) |
| bestehende `ttnet_scan_stop()` | = `ttnet_scan_release(TTNET_OWNER_SEC, false)` |
| bestehende `ttnet_scan_status/results` | unverändert |
| `ttnet_proc_exited(pid)` | zusätzlich `ttnet_cap_release(pid, true)` und `ttnet_scan_release(pid, true)`, wenn `pid` Besitzer ist |
| `ttsb_proc_system_grant(pid)` | Hatte das Manifest von `pid` beim Register die Zeile `system=1` (Parser: Schlüssel `system`, Wert `1`, sonst ignoriert): `g = declared & TTSB_SYSTEM_GRANT & ~denied_permanent`, alle Bits in `g` erteilen, Rückgabe `g`. Sonst 0 (keine Wirkung). |
| Sandbox allgemein | Keywords `net_raw` (Bit 11), `sys_admin` (Bit 12). `ttsb_cap_describe`: `Netzwerkverkehr mitschneiden und Netze scannen` bzw. `System verwalten (Firewall, Rechte, Prozesse, Ausschalten)`. `ttsb_can_persist(SYS_ADMIN)` = false, `NET_RAW` speicherbar. `ttsb_check` Regeln unverändert (beide ASK). |

**Wörtliche Änderungen an `kernel_rust.h`:**

1. Im Kopfkommentar nach dem Block `R8` einfügen:
   ```c
    *   R9  Rev 9 adds A.3c (system apps) and A.5c (socket readiness, owners of the
    *       capture ring and the scanner; spec rev 9 §4.10, §4.11, §8.14).
   ```
2. Die Definition von `TTSB_PERSISTABLE` ersetzen durch:
   ```c
   #define TTSB_PERSISTABLE (TTOS_CAP_FS_READ | TTOS_CAP_FS_WRITE | TTOS_CAP_PROC | \
                             TTOS_CAP_NET | TTOS_CAP_CLIPBOARD | TTOS_CAP_NET_RAW)
   /* caps granted at start to boot-module programs with "system=1" (spec rev 9 §9.11) */
   #define TTSB_SYSTEM_GRANT (TTOS_CAP_CONSOLE | TTOS_CAP_GUI | TTOS_CAP_FS_READ | \
                              TTOS_CAP_FS_WRITE | TTOS_CAP_PROC | TTOS_CAP_SYSINFO | \
                              TTOS_CAP_CLIPBOARD | TTOS_CAP_AI)
   /* ttnet_sock_poll() result bits, identical to TTOS_POLL_* (abi/net.h) */
   #define TTNET_POLL_IN   0x01
   #define TTNET_POLL_OUT  0x02
   #define TTNET_POLL_ERR  0x04
   #define TTNET_POLL_HUP  0x08
   ```
3. Direkt nach dem Block A.3b einfügen:
   ```c
   /* --- A.3c System apps (rust_modules/sandbox, spec rev 9 §9.11) --- */
   uint64_t ttsb_proc_system_grant(uint32_t pid);
            /* manifest had "system=1": grants declared & TTSB_SYSTEM_GRANT (minus permanently
             * denied caps) and returns the granted bits; otherwise 0. Called only by
             * proc::spawn for executables from a read-only boot module. */
   ```
4. Direkt nach dem Block A.5b einfügen:
   ```c
   /* --- A.5c Ring-3 network tools (rust_modules/net_sec, spec rev 9 §4.10, §4.11, §8.14) --- */
   int32_t  ttnet_sock_poll(uint32_t pid, int32_t h);   /* TTNET_POLL_* mask or TTOS_ERR_BADF */
   int32_t  ttnet_cap_acquire(uint32_t owner, const ttnet_cap_filter_t* filter);
            /* 0 (ring cleared, capture running) or LIMIT (other owner), INVAL (owner 0) */
   int32_t  ttnet_cap_release(uint32_t owner, bool clear);  /* 0 or NOENT (not the owner) */
   uint32_t ttnet_cap_owner(void);                           /* 0 = free, pid or TTNET_OWNER_SEC */
   int32_t  ttnet_scan_acquire(uint32_t owner, const ttnet_scan_req_t* req);
            /* 0, LIMIT (other owner), INVAL, NETDOWN */
   int32_t  ttnet_scan_release(uint32_t owner, bool clear);  /* 0 or NOENT */
   uint32_t ttnet_scan_owner(void);
   ```
5. Hinter die bestehende Deklaration `void     ttnet_proc_exited(uint32_t pid);` den Zeilenkommentar `/* also releases capture/scanner owned by pid (rev 9) */` setzen.

---

## 9. Sandbox & Security

### 9.1 Policy von `ttsb_check(pid, cap)`

Wie Rev 8 §9.1. **Neu:** `TTOS_CAP_NET_RAW` (Bit 11, ASK, speicherbar), `TTOS_CAP_SYS_ADMIN` (Bit 12, ASK, nie speicherbar). `TTOS_CAP_ALL_DEFINED` = `0x1FFF`. `TTOS_CAP_AUTO_GRANT` unverändert.

### 9.2 Manifest-Grammatik

Wie Rev 8 §9.2. Neue Keywords `net_raw`, `sys_admin`. Liste: `console gui fs_read fs_write fs_system proc sysinfo net vault clipboard ai net_raw sys_admin`. **Neuer Schlüssel `system=1`** (§9.11), andere Werte und unbekannte Schlüssel werden ignoriert.

### 9.3 Pfad → Capability

unverändert (Rev 8 §9.3). Für `/home/vault` gilt zusätzlich der Tresor-Fluss §4.14.

### 9.4 Ablauf bei Syscalls mit Prompt

Wie Rev 8 §9.4 (→ Rev 7). **Geändert:** Die Vorab-Freigabe im Selftest-Baum nimmt `FS_SYSTEM`, **`VAULT`, `NET_RAW` und `SYS_ADMIN`** aus. Bei `persist=2` gibt es weiterhin keine Vorab-Freigabe. Pfade unter `/home/vault`: §4.14.

### 9.5 Invarianten (alle Worker)

Wie Rev 8 §9.5. Neu:
- **Passwörter** (TTFS, Tresor) werden nur in Kernel-Dialogen (pid 0) eingegeben. Ring 3 bekommt nie ein Passwort und kann keines setzen.
- **`sys_admin`** ist nie dauerhaft und nie vorab erteilt. Jede Nutzung braucht ein Popup pro Prozess.
- **`net_raw`:** Capture- und Scan-Daten gehören dem Besitzer-Prozess und werden bei dessen Ende genullt.
- **Systemrechte** nur für Programme aus einem Boot-Modul (Initrd) mit `system=1` und nur innerhalb `TTSB_SYSTEM_GRANT`.
- **Popups** lassen sich nicht mit `Enter` erlauben.
- **Desktop-Aktionen** aus Ring 3 laufen über die Warteschlange (E17). Sie öffnen nur Registry-Apps oder Pfade, die der Aufrufer selbst lesen darf.

### 9.6 Bekannte Einschränkungen (bewusst)

Wie Rev 8 §9.6. Neu: Ein Programm mit `sys_admin` (nach Popup) kann Regeln und dauerhafte Rechte beliebig ändern und das System ausschalten. Eine Ring-3-App kann eine andere Registry-App mit einem lesbaren Pfad öffnen (der Nutzer sieht das Fenster). Der Tresor bleibt nach einem Popup offen, bis er gesperrt wird.

### 9.7–9.10

unverändert (Rev 8 §9.7–§9.10). §9.10 ergänzt: Capture-Ring und Scan-Ergebnisse werden beim Freigeben genullt, `ttos_rust_wipe` setzt die Besitzer zurück.

### 9.11 Systemrechte für mitgelieferte Apps (neu, normativ; Rust rust_drivers, Aufruf sched_abi)

1. `proc::spawn` ruft nach `ttsb_proc_register`, `ttsb_proc_identity` und vor der Selftest-Vorab-Freigabe **genau dann** `ttsb_proc_system_grant(pid)` auf, wenn die ELF-Datei aus einem Boot-Modul stammt (`Vfs::module_file(norm, …) == true`, also `/bin/…` der Initrd). Für TTFS-Programme nie.
2. Ergebnis `g ≠ 0` → Log `TTOS_PROC_SYSGRANT pid=<n> app=<name> caps=0x<hex>` (Hex klein, ohne führende Nullen).
3. `vault`, `net`, `net_raw`, `sys_admin`, `fs_system` sind nie Teil von `TTSB_SYSTEM_GRANT`.
4. Dauerhaft abgelehnte Caps (sandbox.db) bleiben abgelehnt.
5. Erwartete Werte: `tt_files` → `caps=0x66e`, `tt_monitor` → `caps=0x442`.

---

## 10. Userspace-ABI (libttos, `ttos.h` FROZEN; Implementierung kernel_core, libm rust_drivers)

### 10.1–10.10

unverändert (Rev 8 §10.1–§10.10).

### 10.11 Header-Änderungen in Rev 9 (wörtlich)

**`kernel/include/ttos/abi/syscall.h`** (sched_abi):
1. Kopfkommentar `spec rev 8 §4.4, §4.6-§4.9` → `spec rev 9 §4.4, §4.6-§4.14`. In der Liste der Aufrufe, die blockieren können, `NET_POLL`, `KILL` (prompt), `NET_CAP_START`, `NET_SCAN_START`, `NET_FW_ADD/REMOVE`, `SB_DB_*`, `POWER`, `DESKTOP`, `FS_CTL` ergänzen.
2. Die Zeile `#define TTOS_SYS_COUNT        48` ersetzen durch:

```c
#define TTOS_SYS_NET_POLL        48  /* (ttos_poll_item_t* items, size_t n, int64 timeout_ms)    ready count       */
#define TTOS_SYS_NET_CAP_START   49  /* (const ttos_capture_filter_t* filter_or_null)            0  (net_raw)      */
#define TTOS_SYS_NET_CAP_READ    50  /* (uint32 after_seq, void* buf, size_t len)                bytes (net_raw)   */
#define TTOS_SYS_NET_CAP_STOP    51  /* (uint32 flags)                                           0  (net_raw)      */
#define TTOS_SYS_NET_SCAN_START  52  /* (const ttos_scan_req_t* req)                             0  (net_raw)      */
#define TTOS_SYS_NET_SCAN_STATUS 53  /* (ttos_scan_status_t* out_or_null, uint32 flags)          0  (net_raw)      */
#define TTOS_SYS_NET_SCAN_RESULTS 54 /* (ttos_scan_result_t* out, size_t start, size_t max)      count (net_raw)   */
#define TTOS_SYS_NET_FW_LIST     55  /* (uint32 what, void* out, size_t max)                     count (sysinfo)   */
#define TTOS_SYS_NET_FW_ADD      56  /* (const ttos_fw_rule_t* rule)                             rule id (sys_admin) */
#define TTOS_SYS_NET_FW_REMOVE   57  /* (uint32 rule_id)                                         0  (sys_admin)    */
#define TTOS_SYS_SB_DB_LIST      58  /* (ttos_sb_entry_t* out, size_t max)                       count (sys_admin) */
#define TTOS_SYS_SB_DB_SET       59  /* (const ttos_sb_entry_t* entry)                           0  (sys_admin)    */
#define TTOS_SYS_SB_DB_REMOVE    60  /* (const char* path, size_t len)  len 0 = clear all        0  (sys_admin)    */
#define TTOS_SYS_POWER           61  /* (uint32 action)  TTOS_POWER_*                            0  (sys_admin)    */
#define TTOS_SYS_DESKTOP         62  /* (uint32 op, int64 arg, void* buf, size_t len)  abi/sys.h  per op           */
#define TTOS_SYS_FS_CTL          63  /* (uint32 op, void* buf, size_t len)             abi/sys.h  per op           */
#define TTOS_SYS_COUNT           64
```

3. Den Kommentar von `TTOS_SYS_KILL` ersetzen durch `/* (uint32 pid)  own child, or any pid with sys_admin   0                */`.

**`kernel/include/ttos/abi/caps.h`** (sched_abi):
1. Keyword-Zeile → `Capability keywords: console gui fs_read fs_write fs_system proc sysinfo net vault clipboard ai net_raw sys_admin`. Darunter neue Zeile ` * Manifest key system=1: boot-module programs get declared & TTSB_SYSTEM_GRANT at start (spec rev 9 §9.11).`
2. Nach der Zeile `  - TTOS_CAP_AI is auto-granted when declared (spec rev 8 §9.1)` einfügen: `  - TTOS_CAP_NET_RAW and TTOS_CAP_SYS_ADMIN -> ASK; SYS_ADMIN is never stored permanently (spec rev 9 §9.1)`.
3. Die Zeile `/*      bit 11 reserved: TTOS_CAP_NET_RAW (M7b) … */` ersetzen durch:

```c
#define TTOS_CAP_NET_RAW    (1ull << 11) /* packet capture & scanner (ASK, spec rev 9 §4.11)      */
#define TTOS_CAP_SYS_ADMIN  (1ull << 12) /* firewall, policy DB, power, foreign processes (ASK)   */
```

4. `#define TTOS_CAP_ALL_DEFINED (0x7FFull)` → `#define TTOS_CAP_ALL_DEFINED (0x1FFFull)`.

**`kernel/include/ttos/abi/net.h`** (sched_abi): Kopfkommentar `spec rev 6 §4.6` → `spec rev 6 §4.6, rev 9 §4.10, §4.11`. Am Dateiende einfügen:

```c
/* ---- NET_POLL (spec rev 9 §4.10) ------------------------------------------- */
#define TTOS_POLL_MAX           32u     /* max items per NET_POLL                  */
#define TTOS_POLL_SOCKET        1u      /* handle = socket handle of the caller     */
#define TTOS_POLL_WINDOW        2u      /* handle = window handle of the caller     */
#define TTOS_POLL_AI            3u      /* handle = the caller's open AI_STREAM id  */
#define TTOS_POLL_IN            0x01u   /* data / connection / event / AI bytes     */
#define TTOS_POLL_OUT           0x02u   /* socket writable or connect finished      */
#define TTOS_POLL_ERR           0x04u   /* always reported: reset / refused         */
#define TTOS_POLL_HUP           0x08u   /* always reported: peer closed             */
#define TTOS_POLL_NVAL          0x10u   /* always reported: invalid handle or kind  */

typedef struct ttos_poll_item {
    int64_t  handle;
    uint16_t kind;                      /* TTOS_POLL_SOCKET / _WINDOW / _AI         */
    uint16_t events;                    /* TTOS_POLL_IN | TTOS_POLL_OUT             */
    uint16_t revents;                   /* set by the kernel                        */
    uint16_t _pad;                      /* must be 0                                */
} ttos_poll_item_t;
TTOS_STATIC_ASSERT(sizeof(ttos_poll_item_t) == 16, "ttos_poll_item_t must be 16 bytes");

/* ---- ring-3 network tools, cap TTOS_CAP_NET_RAW (spec rev 9 §4.11) ----------
 * Layouts are identical to the ttnet_* types of the kernel (kernel_rust.h). */
#define TTOS_CAPTURE_SNAPLEN    1514u   /* bytes kept per captured frame            */
#define TTOS_CAPTURE_RELEASE    0x01u   /* NET_CAP_STOP: zero the ring, give it up  */
#define TTOS_SCAN_STOP          0x01u   /* NET_SCAN_STATUS: stop, keep results      */
#define TTOS_SCAN_RELEASE       0x02u   /* NET_SCAN_STATUS: stop, zero, give it up  */
#define TTOS_SCAN_TCP           1u
#define TTOS_SCAN_PING          2u
#define TTOS_PROBE_OPEN         1u
#define TTOS_PROBE_UP           4u
#define TTOS_NET_PROTO_ARP      4u      /* capture only                             */
#define TTOS_NET_PROTO_OTHER    5u      /* capture only                             */
#define TTOS_DIR_IN             1u
#define TTOS_DIR_OUT            2u
#define TTOS_FW_ALLOW           1u
#define TTOS_FW_BLOCK           2u
#define TTOS_FW_F_PERSIST       0x01u
#define TTOS_FW_LIST_RULES      1u
#define TTOS_FW_LIST_EVENTS     2u

typedef struct ttos_capture_filter {
    uint8_t  proto;      /* 0 any, TTOS_NET_TCP/UDP/ICMP, TTOS_NET_PROTO_ARP        */
    uint8_t  has_addr;   /* 1 = addr must be source or destination                */
    uint16_t port;       /* 0 any                                                 */
    uint8_t  addr[4];
} ttos_capture_filter_t;
TTOS_STATIC_ASSERT(sizeof(ttos_capture_filter_t) == 8, "ttos_capture_filter_t must be 8 bytes");

/* NET_CAP_READ record: ttos_capture_meta_t, then min(len, TTOS_CAPTURE_SNAPLEN) frame bytes,
 * then zero padding to the next multiple of 8. */
typedef struct ttos_capture_meta {
    uint32_t seq;        /* 1.., increasing                                        */
    uint32_t len;        /* original frame length                                  */
    uint64_t time_ms;
    uint8_t  dir;        /* TTOS_DIR_*                                             */
    uint8_t  proto;      /* TTOS_NET_TCP/UDP/ICMP, TTOS_NET_PROTO_ARP/OTHER        */
    uint8_t  verdict;    /* 0 passed, 1 dropped (firewall / kill switch)           */
    uint8_t  _pad;
    uint8_t  src_addr[4];
    uint8_t  dst_addr[4];
    uint16_t src_port;
    uint16_t dst_port;
} ttos_capture_meta_t;
TTOS_STATIC_ASSERT(sizeof(ttos_capture_meta_t) == 32, "ttos_capture_meta_t must be 32 bytes");

typedef struct ttos_scan_req {
    uint8_t  first_addr[4];
    uint16_t host_count;   /* 1..256 consecutive addresses                          */
    uint8_t  mode;         /* TTOS_SCAN_TCP / TTOS_SCAN_PING                        */
    uint8_t  parallel;     /* 1..8                                                  */
    uint16_t timeout_ms;   /* per probe, 50..5000                                   */
    uint8_t  range_count;  /* TCP: 1..8                                             */
    uint8_t  grab_banner;  /* 1 = read up to 64 bytes from open ports               */
    uint16_t port_lo[8];
    uint16_t port_hi[8];
} ttos_scan_req_t;
TTOS_STATIC_ASSERT(sizeof(ttos_scan_req_t) == 44, "ttos_scan_req_t must be 44 bytes");

typedef struct ttos_scan_status {
    uint8_t  running;
    uint8_t  _pad[3];
    uint32_t probes_total;
    uint32_t probes_done;
    uint32_t open_count;
} ttos_scan_status_t;
TTOS_STATIC_ASSERT(sizeof(ttos_scan_status_t) == 16, "ttos_scan_status_t must be 16 bytes");

typedef struct ttos_scan_result {
    uint8_t  addr[4];
    uint16_t port;         /* 0 for PING                                            */
    uint8_t  state;        /* TTOS_PROBE_OPEN or TTOS_PROBE_UP                      */
    uint8_t  banner_len;
    uint32_t rtt_ms;
    char     banner[64];   /* raw bytes, not NUL-terminated                         */
} ttos_scan_result_t;
TTOS_STATIC_ASSERT(sizeof(ttos_scan_result_t) == 76, "ttos_scan_result_t must be 76 bytes");

typedef struct ttos_fw_rule {
    uint32_t id;           /* assigned by NET_FW_ADD                                 */
    uint8_t  dir;          /* TTOS_DIR_*                                             */
    uint8_t  action;       /* TTOS_FW_ALLOW / TTOS_FW_BLOCK                          */
    uint8_t  proto;        /* TTOS_NET_TCP/UDP/ICMP, 0 = any                         */
    uint8_t  flags;        /* TTOS_FW_F_PERSIST                                      */
    uint16_t port;
    uint16_t _pad1;
    uint32_t pid;          /* 0 = every process named app                            */
    char     app[32];
    uint64_t hits;
} ttos_fw_rule_t;
TTOS_STATIC_ASSERT(sizeof(ttos_fw_rule_t) == 56, "ttos_fw_rule_t must be 56 bytes");

typedef struct ttos_fw_event {
    uint64_t time_ms;
    uint8_t  dir;
    uint8_t  proto;
    uint8_t  reason;       /* 1..5 as TTNET_REASON_* (spec rev 6 §9.7)               */
    uint8_t  _pad;
    uint8_t  remote_addr[4];
    uint16_t remote_port;
    uint16_t local_port;
    uint32_t pid;
    char     app[32];
} ttos_fw_event_t;
TTOS_STATIC_ASSERT(sizeof(ttos_fw_event_t) == 56, "ttos_fw_event_t must be 56 bytes");
```

**`kernel/include/ttos/abi/sys.h`** (neu, FROZEN, sched_abi legt die Datei wörtlich an):

```c
#pragma once

/*
 * TTOS 1.0 - Shared ABI: desktop integration, file system control, power,
 * policy DB (spec rev 9 §4.12-§4.14)
 *
 * FROZEN INTERFACE (owner: architect). Kernel side: sched_abi
 * (kernel/syscall/sys_admin.cpp), wm (desktop queue, popups).
 * User side: libttos (ttos_desk_*, ttos_fs_ctl, ttos_power, ttos_sb_db_*).
 */

#include "ttos/abi/types.h"

/* TTOS_SYS_DESKTOP operations */
#define TTOS_DESK_NOTIFY         1u  /* arg = level 0..3, buf = UTF-8 text 1..120 bytes  (gui)      */
#define TTOS_DESK_LAUNCH         2u  /* buf = ttos_desk_launch_t                          (gui)      */
#define TTOS_DESK_OPEN_PATH      3u  /* buf = path; handler chosen by the desktop  (read cap of path) */
#define TTOS_DESK_TAKE_PATH      4u  /* buf = out (>= 256 bytes) -> length, 0 = none                */
#define TTOS_DESK_LIST_WINDOWS   5u  /* buf = ttos_win_list_entry_t[]                     (sysinfo)  */
#define TTOS_DESK_CLOSE_WINDOW   6u  /* arg = window id                                   (sys_admin)*/
#define TTOS_DESK_PERF           7u  /* buf = ttos_wm_perf_t                              (sysinfo)  */
#define TTOS_DESK_UNLOCK_DIALOG  8u  /* shows the TTFS unlock dialog if locked            (gui)      */

#define TTOS_NOTIFY_INFO   0u
#define TTOS_NOTIFY_OK     1u
#define TTOS_NOTIFY_WARN   2u
#define TTOS_NOTIFY_ERROR  3u

typedef struct ttos_desk_launch {
    char app_id[16];     /* registry id, NUL-terminated ("files", "code", ...)     */
    char path[256];      /* "" or absolute path to open                            */
} ttos_desk_launch_t;
TTOS_STATIC_ASSERT(sizeof(ttos_desk_launch_t) == 272, "ttos_desk_launch_t must be 272 bytes");

typedef struct ttos_win_list_entry {
    uint32_t id;
    uint32_t owner_pid;  /* 0 = built-in app                                       */
    char     title[64];
    char     app_id[16]; /* registry id or "user"                                  */
    uint8_t  focused;
    uint8_t  minimized;
    uint8_t  _pad[6];
} ttos_win_list_entry_t;
TTOS_STATIC_ASSERT(sizeof(ttos_win_list_entry_t) == 96, "ttos_win_list_entry_t must be 96 bytes");

typedef struct ttos_wm_perf {
    uint64_t frames;
    uint32_t fps;
    uint32_t frame_us_avg;
    uint32_t frame_us_max;
    uint32_t idle_ticks;
} ttos_wm_perf_t;
TTOS_STATIC_ASSERT(sizeof(ttos_wm_perf_t) == 24, "ttos_wm_perf_t must be 24 bytes");

/* TTOS_SYS_FS_CTL operations */
#define TTOS_FSCTL_STATS         1u  /* buf = ttos_fs_stats_t                     (sysinfo)          */
#define TTOS_FSCTL_VAULT_STATE   2u  /* -> TTOS_VAULT_*                           (sysinfo)          */
#define TTOS_FSCTL_VAULT_UNLOCK  3u  /* kernel password popup                     (vault declared)   */
#define TTOS_FSCTL_VAULT_LOCK    4u  /*                                           (vault declared)   */
#define TTOS_FSCTL_VAULT_SETUP   5u  /* kernel popup with two password fields     (vault declared)   */

#define TTOS_VAULT_NONE          0
#define TTOS_VAULT_LOCKED        1
#define TTOS_VAULT_UNLOCKED      2
#define TTOS_VAULT_PROMPT_TIMEOUT_MS 60000u

typedef struct ttos_fs_stats {
    uint64_t total_blocks;
    uint64_t used_blocks;
    uint64_t free_blocks;
    uint64_t inode_count;
    uint64_t used_inodes;
    uint64_t verified_reads;
    uint64_t encrypted_writes;
    uint8_t  stealth_mode;
    uint8_t  unlocked;
    uint8_t  _pad[6];
} ttos_fs_stats_t;
TTOS_STATIC_ASSERT(sizeof(ttos_fs_stats_t) == 64, "ttos_fs_stats_t must be 64 bytes");

/* TTOS_SYS_POWER actions */
#define TTOS_POWER_OFF           1u
#define TTOS_POWER_REBOOT        2u

/* TTOS_SYS_SB_DB_* entry (layout identical to ttsb_db_entry_t) */
typedef struct ttos_sb_entry {
    char     app[32];
    char     path[256];
    uint8_t  elf_sha256[32];
    uint64_t allow;
    uint64_t deny;
    uint64_t updated;
} ttos_sb_entry_t;
TTOS_STATIC_ASSERT(sizeof(ttos_sb_entry_t) == 344, "ttos_sb_entry_t must be 344 bytes");
```

**`kernel/include/ttos/abi/win.h`** (wm):
1. Kopfkommentar um die Zeile ` * Rev 9: resizable windows, wheel and open-path events, Unicode code points (spec rev 9 §6.13).` ergänzen.
2. `ttos_win_desc_t.flags`: Kommentar `/* reserved, must be 0 */` → `/* TTOS_WIN_F_*, other bits must be 0 */`. Nach dem Struct einfügen:

```c
#define TTOS_WIN_F_RESIZABLE  0x01u  /* surface allocated at MAX size, stride TTOS_WIN_MAX_W */
```

3. Nach `#define TTOS_EV_REDRAW      8 …` einfügen:

```c
#define TTOS_EV_WHEEL       9   /* x/y = position, (int32_t)key = steps, +1 up / -1 down  */
#define TTOS_EV_RESIZE     10   /* x = new content width, y = new content height          */
#define TTOS_EV_OPEN_PATH  11   /* a path waits: TTOS_SYS_DESKTOP / TTOS_DESK_TAKE_PATH    */
```

4. Kommentare in `ttos_event_t`: `key` → `/* TTOS_KEY_* for KEY_DOWN, wheel steps for WHEEL, else 0 */`, `ch` → `/* KEY_DOWN: Unicode code point (0x20..0x7E, 0xA0..0xFFFF) or 0 */`.

**`kernel/drivers/keyboard.hpp`** (kernel_core): In `struct KeyEvent` nach `KeySpecial special;` einfügen:

```cpp
    uint32_t   cp;      // Unicode code point of the produced character, 0 if none
                        // (spec rev 9 §5.14). ch == cp for cp < 0x80, else ch == 0.
```

und den Semantik-Kommentar über `struct KeyEvent` um die Zeile `// DE layout: umlauts, sz, euro and Latin-1 symbols are reported in cp (spec rev 9 §5.14).` ergänzen.

**`kernel/power/power.hpp`** (kernel_core): Kommentar `pid 0 only, never from IRQ or syscall context.` → `pid 0 only, never from IRQ context. Exception: request() only latches and may also be called from syscall context (TTOS_SYS_POWER, spec rev 9 §4.12).`

**`kernel/gui/ui.hpp`** (wm): Kommentar von `LineEdit::handle_key`: `Handles printable 0x20..0x7E (without ctrl/alt)` → `Handles printable code points ev.cp (0x20..0x7E, >= 0xA0; without ctrl/alt, inserted as UTF-8, spec rev 9 §5.14)`. Kommentar von `TextBuffer::handle_key`: `printable (no ctrl/alt)` → `printable code points ev.cp as UTF-8 (no ctrl/alt)`. Sonst unverändert.

**`kernel/gui/wm.hpp`** (wm):
1. Kommentar von `launch`: ergänzen `// Ring-3 apps (AppInfo.program): single process per app id; a path is queued for the running process (TTOS_EV_OPEN_PATH), spec rev 9 §6.13.`
2. Kommentar von `prompt_state` ergänzen: `// Also used for vault prompts: 1 = password ok / vault set up, 2 = denied.`
3. Vor `static void proc_exited(uint32_t pid);` einfügen:

```cpp
    // ---- Ring-3 apps & desktop requests (spec rev 9 §4.13, §6.13) ------------
    // Like launch(), returns the pid for ring-3 apps, 0 for built-ins, TTOS_ERR_*.
    static int64_t launch_ex(const char* app_id, const char* abs_path);
    // Queued for pid 0 (tick_and_render). 0, TTOS_ERR_LIMIT (8 pending) or
    // TTOS_ERR_NOENT (queue_launch: no registry app with this id).
    static int64_t queue_launch(uint32_t from_pid, const char* app_id, const char* abs_path_or_null);
    static int64_t queue_open_path(uint32_t from_pid, const char* abs_path);
    static int64_t queue_close_window(uint32_t win_id);          // TTOS_ERR_NOENT if unknown
    // Copies the pending open path of pid (NUL-terminated), returns its length, 0 if none.
    static size_t  take_open_path(uint32_t pid, char* out, size_t cap);
    // 1 if the event queue of the window is not empty, 0 if empty, TTOS_ERR_BADF.
    static int64_t uwin_pending(uint32_t pid, int64_t handle);
    // Kernel-drawn vault popup (spec rev 9 §6.14). mode: 1 access, 2 unlock, 3 setup.
    // Returns prompt id > 0 (state via prompt_state) or TTOS_ERR_LIMIT.
    static int32_t vault_prompt_open(uint32_t pid, const char* app_name, uint32_t mode);
```

**`kernel/apps/registry.hpp`** (shell_ui): in `struct AppInfo` nach `create` einfügen:

```cpp
    const char* program;      // ring-3 app: absolute ELF path ("/bin/tt_files.elf"), create == nullptr;
                              // built-in: nullptr (spec rev 9 §7.21)
```

und den Kommentar von `create` → `// built-in: returns a new instance (operator new); nullptr for ring-3 apps`.

**`kernel/proc/proc.hpp`** (sched_abi): Kommentar von `spawn` ergänzen: `// Boot-module executables whose manifest has "system=1" get declared & TTSB_SYSTEM_GRANT (logs "TTOS_PROC_SYSGRANT ...", spec rev 9 §9.11).`

**`userspace/runtimes/quickjs/port/qjs_port.h`** (sched_abi): vor `/* ---- implemented by wm (mod_tt_ui.c) …` einfügen:

```c
/* ---- event sources of the main loop (spec rev 9 §7.25, sched_abi loop.c) ------- */
#define QJS_MAX_EVENT_SOURCES  24
#define QJS_EV_TIMEOUT   0x100u   /* revents: deadline reached                        */
#define QJS_EV_CANCEL    0x200u   /* revents: cancelled (socket closed)               */

/* One-shot: the source is removed before cb runs. revents = TTOS_POLL_* bits,
 * QJS_EV_TIMEOUT or QJS_EV_CANCEL. */
typedef void (*qjs_event_fn)(JSContext* ctx, int id, uint32_t revents, void* opaque);

/* kind = TTOS_POLL_SOCKET / _AI, events = TTOS_POLL_IN / _OUT,
 * deadline_ms = absolute uptime or -1. Returns id >= 1 or -1 (table full). */
int     qjs_add_event_source(uint32_t kind, int64_t handle, uint32_t events,
                             int64_t deadline_ms, qjs_event_fn cb, void* opaque);
void    qjs_remove_event_source(int id);
/* Calls cb with QJS_EV_CANCEL for every source of handle (before NET_CLOSE). */
void    qjs_cancel_event_sources_for(int64_t handle);
```

**`userspace/tt_ui/include/tt_ui.h`** (wm): Kopfkommentar `spec rev 7 §7.6` → `spec rev 7 §7.6, rev 9 §7.24`. Vor `TTOS_EXTERN_C_END` einfügen:

```c
/* ==== rev 9 additions (spec rev 9 §7.24) ===================================== */

#define TTUI_LIST          8
#define TTUI_TABS          9
#define TTUI_SCROLL       10
#define TTUI_MENU_BUTTON  11

#define TTUI_WIN_RESIZABLE   0x01u
#define TTUI_ANCHOR_LEFT     0x01u
#define TTUI_ANCHOR_TOP      0x02u
#define TTUI_ANCHOR_RIGHT    0x04u
#define TTUI_ANCHOR_BOTTOM   0x08u

#define TTUI_LIST_MAX_COLS     8
#define TTUI_LIST_MAX_ROWS  1024
#define TTUI_CELL_MAX        127   /* bytes per list cell                         */
#define TTUI_TABS_MAX          8
#define TTUI_MENU_MAX_ITEMS   16
#define TTUI_MAX_DEPTH         4   /* parent nesting                              */

#define TTUI_FD_OPEN  1
#define TTUI_FD_SAVE  2
#define TTUI_FD_DIR   3

typedef void (*ttui_list_fn)(ttui_window_t* win, ttui_id_t id, int32_t row, void* user);
typedef void (*ttui_menu_fn)(ttui_window_t* win, int32_t item, void* user);      /* -1 = cancelled */
typedef void (*ttui_text_fn)(ttui_window_t* win, const char* text_or_null, void* user);
typedef void (*ttui_choice_fn)(ttui_window_t* win, int32_t button, void* user);  /* -1 = Esc/close */
typedef void (*ttui_resize_fn)(ttui_window_t* win, int32_t width, int32_t height, void* user);

/* windows & layout */
ttui_window_t* ttui_window_create_ex(const char* title, int32_t width, int32_t height, uint32_t flags);
int64_t   ttui_on_resize(ttui_window_t* win, ttui_resize_fn fn, void* user);
int64_t   ttui_set_rect(ttui_window_t* win, ttui_id_t id, int32_t x, int32_t y, int32_t w, int32_t h);
int64_t   ttui_set_anchor(ttui_window_t* win, ttui_id_t id, uint32_t anchors);
/* parent 0 = window; TTUI_TABS (page = tab index) or TTUI_SCROLL (page 0) */
int64_t   ttui_set_parent(ttui_window_t* win, ttui_id_t id, ttui_id_t parent, int32_t page);

/* lists / tables */
ttui_id_t ttui_add_list(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height,
                        ttui_list_fn on_select, ttui_list_fn on_activate, void* user);
int64_t   ttui_list_set_columns(ttui_window_t* win, ttui_id_t id, const char* const* titles,
                                const int32_t* widths, int32_t count);
int64_t   ttui_list_add_row(ttui_window_t* win, ttui_id_t id, const char* const* cells, int64_t data); /* row */
int64_t   ttui_list_set_cell(ttui_window_t* win, ttui_id_t id, int32_t row, int32_t col, const char* text);
int64_t   ttui_list_get_cell(const ttui_window_t* win, ttui_id_t id, int32_t row, int32_t col,
                             char* buf, size_t cap);                                   /* full length */
int64_t   ttui_list_get_data(const ttui_window_t* win, ttui_id_t id, int32_t row, int64_t* out);
int64_t   ttui_list_remove_row(ttui_window_t* win, ttui_id_t id, int32_t row);
int64_t   ttui_list_clear(ttui_window_t* win, ttui_id_t id);
int64_t   ttui_list_count(const ttui_window_t* win, ttui_id_t id);
int64_t   ttui_list_selected(const ttui_window_t* win, ttui_id_t id);   /* row, TTOS_ERR_NOENT = none */
int64_t   ttui_list_select(ttui_window_t* win, ttui_id_t id, int32_t row);   /* -1 clears */
int64_t   ttui_list_sort(ttui_window_t* win, ttui_id_t id, int32_t col, bool ascending);
int64_t   ttui_list_on_context(ttui_window_t* win, ttui_id_t id, ttui_list_fn fn, void* user);

/* tabs (value = active tab), scroll areas (value = offset) */
ttui_id_t ttui_add_tabs(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height,
                        const char* const* labels, int32_t count, ttui_event_fn on_change, void* user);
ttui_id_t ttui_add_scroll(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height);
int64_t   ttui_scroll_set_content(ttui_window_t* win, ttui_id_t id, int32_t content_height);
int64_t   ttui_scroll_to(ttui_window_t* win, ttui_id_t id, int32_t offset);

/* menus: "-" = separator, leading '!' = disabled; items are copied */
int64_t   ttui_popup_menu(ttui_window_t* win, int32_t x, int32_t y, const char* const* items,
                          int32_t count, ttui_menu_fn on_pick, void* user);
ttui_id_t ttui_add_menu_button(ttui_window_t* win, const char* text, int32_t x, int32_t y, int32_t width,
                               const char* const* items, int32_t count, ttui_menu_fn on_pick, void* user);

/* modal dialogs (own TT-UI window, one per parent window) */
int64_t   ttui_file_dialog(ttui_window_t* win, int mode, const char* title, const char* start_dir,
                           const char* extensions_or_null, ttui_text_fn on_done, void* user);
int64_t   ttui_confirm(ttui_window_t* win, const char* title, const char* text,
                       const char* const* buttons, int32_t count, ttui_choice_fn on_done, void* user);
int64_t   ttui_input_dialog(ttui_window_t* win, const char* title, const char* label,
                            const char* initial, ttui_text_fn on_done, void* user);

/* text selection (input, textbox), byte offsets on code point boundaries */
int64_t   ttui_get_selection(const ttui_window_t* win, ttui_id_t id, size_t* start, size_t* end);
int64_t   ttui_set_selection(ttui_window_t* win, ttui_id_t id, size_t start, size_t end);

/* event loop integration (QuickJS main loop, spec rev 9 §7.25) */
size_t    ttui_poll_items(ttos_poll_item_t* out, size_t max);   /* one WINDOW item per open window */
int64_t   ttui_next_timer_ms(void);                             /* 0 = due, -1 = no timer */
```

**`userspace/libttos/include/ttos.h`** (kernel_core):
1. Kopfkommentar `spec rev 8 §10` → `spec rev 9 §10`. Bei den ABI-Includes `#include "ttos/abi/sys.h"` ergänzen.
2. Nach dem Block `boot-module files & AI requests` einfügen:

```c
/* ---- events, ring-3 network tools, administration (spec rev 9 §4.10-§4.14) -- */
int64_t ttos_net_poll(ttos_poll_item_t* items, size_t n, int64_t timeout_ms);   /* ready count */
int64_t ttos_net_cap_start(const ttos_capture_filter_t* filter_or_null);
int64_t ttos_net_cap_read(uint32_t after_seq, void* buf, size_t len);           /* bytes */
int64_t ttos_net_cap_stop(uint32_t flags);
int64_t ttos_net_scan_start(const ttos_scan_req_t* req);
int64_t ttos_net_scan_status(ttos_scan_status_t* out_or_null, uint32_t flags);
int64_t ttos_net_scan_results(ttos_scan_result_t* out, size_t start, size_t max);
int64_t ttos_net_fw_list(uint32_t what, void* out, size_t max);
int64_t ttos_net_fw_add(const ttos_fw_rule_t* rule);                            /* rule id */
int64_t ttos_net_fw_remove(uint32_t rule_id);
int64_t ttos_sb_db_list(ttos_sb_entry_t* out, size_t max);
int64_t ttos_sb_db_set(const ttos_sb_entry_t* entry);
int64_t ttos_sb_db_remove(const char* path_or_null);                            /* NULL = clear all */
int64_t ttos_power(uint32_t action);
int64_t ttos_desk_notify(uint32_t level, const char* text);
int64_t ttos_desk_launch(const char* app_id, const char* path_or_null);
int64_t ttos_desk_open_path(const char* path);
int64_t ttos_desk_take_path(char* buf, size_t cap);                             /* length, 0 = none */
int64_t ttos_desk_list_windows(ttos_win_list_entry_t* out, size_t max);         /* count */
int64_t ttos_desk_close_window(uint32_t win_id);
int64_t ttos_desk_perf(ttos_wm_perf_t* out);
int64_t ttos_desk_unlock_dialog(void);
int64_t ttos_fs_ctl(uint32_t op, void* buf, size_t len);
```

**Semantik der Wrapper** (kernel_core): Pfad- und Text-Wrapper übergeben `strlen`. `ttos_sb_db_remove(NULL)` → `len 0`. `ttos_desk_launch` füllt ein genulltes `ttos_desk_launch_t` (`app_id` ≥ 16 Byte oder Pfad ≥ 256 Byte → `NAMETOOLONG` ohne Syscall). `ttos_desk_list_windows` übergibt `len = max × 96`. `ttos_desk_take_path` mit `cap < 256` nutzt einen internen 256-Byte-Puffer und kürzt (NUL), Rückgabe volle Länge. Alle Wrapper liefern den rohen Rückgabewert.

---

## 11. Integration, Test & Abnahme

### 11.1 Ablauf nach der Welle

1. `python scripts/build_iso.py --test` (Referenzprüfung, Lauf A + Lauf B)
2. `python scripts/build_iso.py --test --stealth`
3. `python scripts/build_iso.py --release`

Fehlerzuordnung wie Rev 8 §11.1. Zusätzlich: `TTOS_APP_*`, Resize/Rad, Popup-Tasten, Tresor-Popup → wm. `[tt_monitor]`/`[tt_files]`, Selftest 41–48, `nettest poll/raw`, `net_async.js` → shell_ui. Syscalls 48–63, `TTOS_PROC_SYSGRANT`, `[jsasync]` (Schleife/Socket) → sched_abi. `ttnet_sock_poll`, Besitzer, Sandbox → rust_drivers. `[kbd]`, Tastatur-Skript, Harness → kernel_core.

### 11.2 QEMU & Host-Harness (Owner kernel_core in `build_iso.py`)

Wie Rev 8 §11.2, geändert:

- **Gesamt-Timeouts** bis `TTOS_USER_OK`/`_FAIL`: Lauf A (normal und stealth) **540 s**, Lauf B **260 s**. Danach wie bisher 45 s für das Ausschalten.
- **QEMU-Monitor in Lauf A (normal, stealth) und Lauf B:** zusätzlicher Parameter `-monitor tcp:127.0.0.1:<mon_port>,server,nowait` (`mon_port` über `free_local_port`). Alle anderen Parameter unverändert. Release-Smoke unverändert.
- **Tastatur-Skript** (§11.9): Die Harness verbindet sich nach dem QEMU-Start mit dem Monitor (Wiederholung bis 10 s), hält die Verbindung offen und führt pro Lauf eine Liste von **Auslösern** aus.

### 11.3 Erwartete Marker & Pflichtzeilen (Owner der Prüfung: kernel_core)

**Lauf A – Marker:** wie Rev 8 §11.3, aber `TTOS_BUILD kind=dev` bleibt Marker 1 (der Spec-Wert wird nicht geprüft). Reihenfolge unverändert.

**Lauf A – Pflichtzeilen** (beliebige Reihenfolge, vor `TTOS_USER_OK`), zusätzlich zu Rev 8 §11.3, **beide Modi**:
- `[selftest] 41 sys_m7b ok`, `[selftest] 42 tt_ui_ext ok`, `[selftest] 43 net_poll ok`, `[selftest] 44 net_raw ok`, `[selftest] 45 js_async ok`, `[selftest] 46 utf8_input ok`, `[selftest] 47 ring3_apps ok`, `[selftest] 48 vault_popup skip`
- `[nettest] poll ok`, `[nettest] raw deny ok`, `[nettest] raw capture ok`, `[nettest] raw scan ok`, `[nettest] raw allow ok`
- `cap=net_raw result=deny`, `cap=net_raw result=allow` (aus `TTOS_PROMPT pid=<n> cap=net_raw result=…`), `TTOS_PROMPT_OPEN id=`
- `JS_ASYNC_OK`
- `[kbd] cps=e4,f6,fc,df,c4,d6,dc,20ac,a7,b0,61,31`, `[kbd] utf8=ok`
- `TTOS_APP_OPEN id=monitor pid=`, `TTOS_APP_WINDOW id=monitor pid=`, `TTOS_APP_OPEN id=files pid=`, `TTOS_APP_WINDOW id=files pid=`, `[tt_monitor] ready`, `[tt_files] ready path=/share`, `app=tt_files caps=0x66e`, `app=tt_monitor caps=0x442`

**Lauf B – Marker:** wie Rev 8 §11.3 (unverändert).

**Lauf B – Pflichtzeilen** (vor `TTOS_USER_OK`), zusätzlich zu Rev 8: `[selftest] 41 sys_m7b skip` … `[selftest] 47 ring3_apps skip` (alle sieben), `[selftest] 48 vault_popup ok`, `TTOS_VAULT_PROMPT_OPEN id=`, `app=selftest mode=access result=allow tries=1`, `app=selftest mode=unlock result=deny tries=0`.

**Verboten in allen Läufen** (zusätzlich zu Rev 8 §11.3): `TTOS_APP_FAIL`, `JS_ASYNC_FAIL`, `[kbd] FAIL`, `[nettest] raw FAIL`, `[tt_files] FAIL`, `[tt_monitor] FAIL`, `result=timeout tries=` (Tresor-Popup-Zeitlimit).

**Lauf B, weiterhin verboten:** `TTOS_PROMPT ` (Tresor-Popups loggen `TTOS_VAULT_PROMPT…` und sind erlaubt), `TTOS_PROC_PREGRANT`, `TTOS_PROC_SYSGRANT` (in Lauf B startet keine Ring-3-App).

**Erlaubt:** `TTOS_PROC_EXIT pid=<n> code=-9` für `tt_monitor`/`tt_files` beim Herunterfahren, `TTOS_APP_EXIT id=`.

**Release-Smoke** (§11.7): unverändert. `TTOS_PROC_SPAWN` bleibt dort verboten (beim Booten startet keine App).

### 11.4 Prüfumfang von `selftest` (Owner shell_ui)

Format und Prüfungen 1–40 **unverändert** (Rev 8 §11.4). **Ausführungsreihenfolge (neu, normativ):**

- **Normalmodus** (ohne `persist=2`): `1–33`, **`41, 42, 43, 44, 45`**, `34, 35, 36(skip), 37(skip), 38, 39, 40`, **`46, 47`**, **`48 (skip)`**. Begründung: 34 schaltet den Kill-Switch ein, die neuen Netzprüfungen 43–45 laufen davor. 46 braucht den Fokus und läuft vor 47 (47 öffnet Fenster, die den Fokus übernehmen).
- **`persist=2`:** `1–35 skip`, `36, 37, 40`, **`48`**, dazu `38, 39, 41–47` als `skip` (Ausgabereihenfolge beliebig, die Zeilen müssen vorkommen).

| Nr | Name | Prüfung |
|---|---|---|
| 41 | `sys_m7b` | a) `ttos_syscall0(64)` = `NOSYS`. b) `ttos_net_poll(items, 0, 0)` = `INVAL`, `n = 33` → `INVAL`. c) Eigenes Fenster (200 × 120) anlegen. Einträge `{WINDOW, handle, IN}` und `{SOCKET, 999, IN}`: `ttos_net_poll(…, 2, 0)` ≥ 1, Eintrag 2 hat `revents == NVAL`. d) `ttos_net_cap_start(NULL)` = `PERM` (nicht deklariert, kein Popup), `ttos_net_scan_start(&r)` = `PERM`, `ttos_net_fw_list(RULES, buf, 32)` ≥ 0, `ttos_net_fw_add(&rule)` = `PERM`, `ttos_sb_db_list(buf, 32)` = `PERM`, `ttos_power(TTOS_POWER_OFF)` = `PERM`, `ttos_kill(31)` = `SRCH`. e) `ttos_desk_perf(&p)` = 0 und `p.frames > 0`. `ttos_desk_list_windows(w, 16)` ≥ 1 mit einem Eintrag `owner_pid == getpid()`. `ttos_desk_close_window(w[0].id)` = `PERM`. `ttos_desk_take_path(buf, 256)` = 0. `ttos_desk_notify(TTOS_NOTIFY_INFO, "selftest")` = 0. f) `ttos_fs_ctl(STATS, &s, 64)` = 0 und `s.unlocked == 1`. `ttos_fs_ctl(VAULT_STATE, NULL, 0)` = `TTOS_VAULT_NONE`. `ttos_fs_ctl(VAULT_LOCK, NULL, 0)` = `NOENT`. g) Fenster zerstören. |
| 42 | `tt_ui_ext` | Reine Logik ohne Eingabe: `ttui_window_create_ex(…, 480, 320, TTUI_WIN_RESIZABLE)`. `ttui_poll_items` liefert ≥ 1 mit `kind == WINDOW`. Liste mit 3 Spalten, 100 Zeilen (`data = i`, Zelle 1 = Dezimalzahl `99 − i`), `ttui_list_sort(col 1, aufsteigend)` → Zeile 0 hat `data == 99`. `ttui_list_select(5)`, `ttui_list_selected == 5`. Tabs mit 3 Reitern, Kind-Label auf Seite 2, `ttui_set_value(tabs, 2)`, `get_value == 2`. Scrollbereich, `ttui_scroll_set_content(1000)`, `ttui_scroll_to(300)`, `get_value == 300`. Input mit `"h\xc3\xa4llo"`, `ttui_set_selection(1, 3)`, `ttui_get_selection` = (1, 3). `ttui_add_menu_button` ≥ 1. `ttui_set_anchor` = 0. Fenster schließen. |
| 43 | `net_poll` | `nettest poll <echo_port>` (30 s), Status 0. |
| 44 | `net_raw` | `nettest raw deny` (60 s) Status 0, dann `nettest raw allow <echo_port>` (90 s) Status 0. Die Popups bedient die Harness (§11.9). |
| 45 | `js_async` | `qjs /share/js/net_async.js <echo_port>` (60 s), Status 0. |
| 46 | `utf8_input` | Fenster 320 × 120 anlegen, auf `FOCUS_IN` warten (≤ 5 s, sonst FAIL). Ausgabe `[kbd] ready`. Dann `KEY_DOWN`-Ereignisse sammeln (≤ 30 s), Ereignisse mit `ch == 0` und `key == NONE` ignorieren, bis `key == ENTER`. Codepoints als Hex klein, Komma: `[kbd] cps=<liste>`. Erwartet `e4,f6,fc,df,c4,d6,dc,20ac,a7,b0,61,31`. UTF-8-Kodierung der Liste gegen `"\xc3\xa4\xc3\xb6\xc3\xbc\xc3\x9f\xc3\x84\xc3\x96\xc3\x9c\xe2\x82\xac\xc2\xa7\xc2\xb0a1"` → `[kbd] utf8=ok`. Fenster zerstören. Fehler → `[kbd] FAIL <grund>`. |
| 47 | `ring3_apps` | `ttos_desk_launch("monitor", NULL)` = 0, `ttos_desk_launch("files", "/share")` = 0. Bis 20 s `ttos_desk_list_windows` abfragen, bis Fenster mit `app_id "monitor"` und `"files"` existieren. `ttos_proc_list` enthält `tt_monitor` und `tt_files`. Nochmals `ttos_desk_launch("monitor", NULL)` = 0, nach 1 s gibt es weiterhin genau **einen** Prozess `tt_monitor`. Ausgabe `[selftest] 47 ring3_apps ok monitor=<pid> files=<pid>`. Die Apps laufen bis zum Herunterfahren. |
| 48 | `vault_popup` | Nur `persist=2`. a) `ttos_fs_ctl(VAULT_STATE)` = `LOCKED`. b) `ttos_open("/home/vault/m7.txt", READ)` → Tresor-Popup `access` (Harness tippt das Passwort) → fd ≥ 3, Inhalt `TTOS-VAULT-M7\n`. c) `VAULT_STATE` = `UNLOCKED`. d) `VAULT_LOCK` = 0, `VAULT_STATE` = `LOCKED`. e) `ttos_open` erneut → Tresor-Popup `unlock` (Harness `Esc`) → `PERM`. `VAULT_STATE` = `LOCKED`. |

**`nettest`-Unterbefehle** (shell_ui), Ausgaben auf `stdout`:
- `nettest poll <port>`: UDP-Socket, `sendto 10.0.2.2:<port>` `"poll-udp"`, `ttos_net_poll({SOCKET, h, IN}, 1, 3000)` = 1 mit `IN`, `recvfrom` = `"poll-udp"`. TCP: `connect(…, 0)` = `AGAIN` oder 0, `ttos_net_poll({…, OUT}, 1, 5000)` = 1 mit `OUT`, `connect(…, 0)` = 0. Dann `{IN}` bis 3000 ms, `recv` = `TTOS-ECHO 1\n`. Erfolg `[nettest] poll ok`, Exit 0, sonst `[nettest] poll FAIL <schritt>`, Exit 1.
- `nettest raw deny`: `ttos_net_cap_start(NULL)` → Popup (Harness `Esc`) → `PERM`. `ttos_net_scan_start(&r)` → `PERM` **ohne** neues Popup (Ablehnung gilt für den Prozess). `[nettest] raw deny ok`.
- `nettest raw allow <port>`: `ttos_net_cap_start(&{proto 0})` → Popup (Harness `Alt+E`) → 0. `ttos_net_ping(10.0.2.2, 3000)` > 0. `ttos_net_cap_read(0, buf, 65536)` > 0, mindestens ein Datensatz mit `proto == TTOS_NET_ICMP` → `[nettest] raw capture ok records=<n>`. `ttos_net_cap_stop(TTOS_CAPTURE_RELEASE)` = 0. Scan `{10.0.2.2, 1 Host, PING, parallel 1, 1000 ms}` = 0, Status abfragen bis `running == 0` (≤ 10 s), Ergebnisse ≥ 1 mit `state == UP`. Scan `{10.0.2.2, 1 Host, TCP, parallel 1, 1000 ms, Bereich <port>..<port>}` → ein Ergebnis `OPEN`. `ttos_net_scan_status(NULL, RELEASE)` = 0 → `[nettest] raw scan ok up=1 open=1`. Zum Schluss `[nettest] raw allow ok`. Fehler → `[nettest] raw FAIL <schritt>`, Exit 1.
- Die Popups des `raw`-Tests erscheinen, weil `net_raw` nie vorab erteilt wird (§9.4).

**`/share/js/net_async.js`** (shell_ui), Argument `<echo_port>`, Ausgabe `[jsasync] <n> <name> ok` bzw. `FAIL`, am Ende `JS_ASYNC_OK` oder `JS_ASYNC_FAIL <n>`:
1. `connect`: `await socket.connect_async("10.0.2.2", port, 5000)`, Banner über `recv_text_async` bis `\n` = `TTOS-ECHO 1\n`.
2. `echo`: `await s.send_async("js-async\n")` = 9, Echo über `recv_async` = `js-async\n`.
3. `parallel`: zwei Verbindungen mit `Promise.all`, beide Banner korrekt.
4. `udp`: `socket.udp()`, `send_to`, `await u.recv_from_async(64, 3000)` → Daten gleich, `host === "10.0.2.2"`.
5. `timeout`: `s.recv_async(64, 300)` auf einer stillen Verbindung → Ablehnung mit `code === -20`.
6. `limit`: zwei gleichzeitige `recv_async` → die zweite lehnt mit `code === -18` ab (die erste danach per `close` mit `-14`).
7. `accept`: `socket.listen(7790)`, `accept_async(200)` → Ablehnung `-20`. Dann `accept_async()` + `server.close()` → Ablehnung `-14`.
8. `loop`: ein `setTimeout(…, 50)` und ein ausstehendes `recv_async` laufen gemeinsam, der Timer feuert zuerst.

### 11.5 `fpustress`

unverändert.

### 11.6 Manuelle Checkliste (nach bestandenem `--test`)

Offene Punkte aus Rev 8 §11.6 bleiben. **Neu in M7b** (mit `--run`):
- [ ] Dock: TT-Monitor und TT-Files öffnen als Prozesse (TT-Monitor zeigt sie in `Prozesse`). Zweiter Klick fokussiert, kein zweiter Prozess.
- [ ] TT-Files: Navigation, Kontextmenü, Neuer Ordner, Umbenennen, Kopieren/Einfügen, Löschen mit Rückfrage, Doppelklick auf `.txt` öffnet TT-Code, `/bin/hello.elf` startet.
- [ ] TT-Files: Tresor einrichten, sperren, entsperren nur über das Kernel-Popup.
- [ ] Fenster von TT-Files/TT-Monitor vergrößern (Griff, Maximieren), Listen wachsen mit, Mausrad scrollt.
- [ ] TT-Monitor: fremden Prozess beenden → `sys_admin`-Popup, `Alt+E` erlaubt.
- [ ] TT-Term: `äöüß€` tippen, `python` → `input()` liefert die Zeichen. TT-Code: Umlaute im Editor.
- [ ] `qjs /share/js/examples/async_echo.js 10.0.2.2 <port>` gegen einen Host-Echo-Server.
- [ ] TT-Sec Capture läuft, `nettest raw allow` → `Belegt`-Anzeige in TT-Sec bzw. `LIMIT` in Ring 3.

### 11.7 Release-Smoke (Owner kernel_core)

unverändert (Rev 8 §11.7). `TTOS_BUILD kind=release` (Spec-Wert wird nicht geprüft).

### 11.8 Referenzwerte des LLM-Tests

unverändert (Rev 8 §11.8).

### 11.9 Tastatur-Skript der Harness (neu, normativ, Owner kernel_core)

**Mechanik:** `on_log` prüft neue Serial-Zeilen gegen die Auslöser des Laufs. Jeder Auslöser feuert **genau einmal**, in der Reihenfolge seines Auftretens im Log. Ein Auslöser = (Teilstring, Vorkommen Nr. k, Tastenliste). Die Tasten werden über den Monitor als `sendkey <taste>\n` geschickt, nach jeder Taste wird die Antwort bis `(qemu)` gelesen und 150 ms gewartet. Vor dem ersten Kommando liest die Harness den Begrüßungstext bis `(qemu)`. Am Ende `shutdown(SHUT_WR)`, dann schließen. Fehlt die Monitor-Verbindung → `[TTOS][FAIL] monitor: <grund>`.

QEMU-Tastennamen beziehen sich auf die **physische US-Position**. Der Gast nutzt das DE-Layout.

**Lauf A (normal und stealth):**

| Auslöser | Tasten |
|---|---|
| 1. Vorkommen von `TTOS_PROMPT_OPEN` mit `cap=net_raw` | `esc` |
| 2. Vorkommen von `TTOS_PROMPT_OPEN` mit `cap=net_raw` | `alt-e` |
| `[kbd] ready` | `apostrophe`, `semicolon`, `bracket_left`, `minus`, `shift-apostrophe`, `shift-semicolon`, `shift-bracket_left`, `alt_r-e`, `shift-3`, `shift-grave_accent`, `a`, `1`, `ret` |

(Ergibt `ä ö ü ß Ä Ö Ü € § ° a 1` und Enter.)

**Lauf B:**

| Auslöser | Tasten |
|---|---|
| 1. Vorkommen von `TTOS_VAULT_PROMPT_OPEN` | `t r e s o r slash t e s t ret` (DE: `slash` = `-`, ergibt `tresor-test`) |
| 2. Vorkommen von `TTOS_VAULT_PROMPT_OPEN` | `esc` |

**Ergebnis:** Nach dem Lauf meldet die Harness `[TTOS][PASS] keys: <n> triggers fired` bzw. `[TTOS][FAIL] keys: trigger <k> not fired` (ein nicht gefeuerter Auslöser ist ein Fehler). Unerwartete Popups bedient die Harness nicht (sie laufen nach 30 s bzw. 60 s ab).

---

## 12. Ownership

### 12.1 FROZEN (nur der Architekt ändert)

| Datei | Umfang | M7b |
|---|---|---|
| `kernel/include/ttos/abi/syscall.h` | komplett | **ändert sched_abi wörtlich** (§10.11: 48–63, COUNT 64, KILL) |
| `kernel/include/ttos/abi/caps.h` | komplett | **ändert sched_abi wörtlich** (§10.11) |
| `kernel/include/ttos/abi/net.h` | komplett | **ändert sched_abi wörtlich** (§10.11) |
| **`kernel/include/ttos/abi/sys.h`** | komplett | **neu, legt sched_abi wörtlich an** (§10.11) |
| `kernel/include/ttos/abi/win.h` | komplett | **ändert wm wörtlich** (§10.11) |
| `kernel/include/ttos/abi/{types,fs,proc,ai}.h` | komplett | unverändert |
| `kernel/include/ttos/abi/kernel_rust.h` | komplett | **ändert rust_drivers wörtlich** (§8.14) |
| `kernel/drivers/keyboard.hpp` | FROZEN-Teile | **ändert kernel_core wörtlich** (§10.11: `cp`) |
| `kernel/power/power.hpp` | komplett | **ändert kernel_core wörtlich** (nur Kommentar) |
| `kernel/gui/wm.hpp` | komplett | **ändert wm wörtlich** (§10.11) |
| `kernel/gui/ui.hpp` | komplett | **ändert wm wörtlich** (nur Kommentare) |
| `kernel/apps/registry.hpp` | komplett | **ändert shell_ui wörtlich** (§10.11: `program`) |
| `kernel/proc/proc.hpp` | komplett | **ändert sched_abi wörtlich** (nur Kommentar) |
| `userspace/tt_ui/include/tt_ui.h` | komplett | **ändert wm wörtlich** (§10.11) |
| `userspace/runtimes/quickjs/port/qjs_port.h` | komplett | **ändert sched_abi wörtlich** (§10.11) |
| `userspace/libttos/include/ttos.h` | komplett | **ändert kernel_core wörtlich** (§10.11) |
| `kernel/fs/{sbdb,vfs,initrd}.hpp`, `kernel/mm/address_space.hpp`, `kernel/drivers/rtc.hpp`, `kernel/arch/x86_64/idt.hpp`, `…/ts_strip.h` | komplett bzw. FROZEN-Teile | unverändert |
| `scripts/build_micropython.py`, `build_quickjs.py`, `build_llm.py` (`build_objects`), `vendor_crates.py` (`verify_offline`) | Signaturen | unverändert |
| `rust_modules/Cargo.toml`, `.cargo/config.toml`, `Cargo.lock`, `vendor/` | Inhalt | unverändert |
| `userspace/runtimes/*/upstream/**`, `userspace/models/**` | Inhalt | unverändert |
| `docs/**`, `PLAN.md`, diese Datei, Archive Rev 5–8 | komplett | – |

### 12.2 Schreibrechte pro Worker (exklusiv)

**kernel_core**
- wie Rev 8 §12.2 (u. a. `boot/**`, `Makefile`, `scripts/**` außer `fetch_runtimes.py`, `build_micropython.py`, `build_quickjs.py`, `vendor_crates.py`, `build_llm.py`; `kernel/main.cpp`; `kernel/mm/**`; `kernel/drivers/**` außer `framebuffer.*`; `kernel/power/**`; `userspace/libttos/**` außer `include/math.h`, `src/math/**`; `scripts/llm_ref.py`)
- neu: `kernel/drivers/keyboard.hpp` (nur §10.11), neue libttos-Quellen (z. B. `src/netraw.c`, `src/desk.c`)

**sched_abi**
- wie Rev 8 §12.2 (`kernel/arch/x86_64/{idt.*,interrupts.asm}`, `kernel/proc/**`, `kernel/syscall/**`, `kernel/fs/initrd.*`, `kernel/include/ttos/abi/{syscall,caps,net,ai}.h` nur nach Spec, `userspace/runtimes/**` außer `quickjs/port/mod_tt_ui.c` und `quickjs/port/ts_strip.{h,c}`, `runtimes.lock` außer `crate:`-Zeilen, `scripts/fetch_runtimes.py`, `build_micropython.py`, `build_quickjs.py`, `build_llm.py`)
- neu: **`kernel/include/ttos/abi/sys.h`** (nur wörtlich), **`kernel/syscall/sys_netraw.cpp`**, **`kernel/syscall/sys_admin.cpp`**, `qjs_port.h` (nur §10.11)

**rust_drivers**
- wie Rev 8 §12.2 (`rust_modules/**` außer `Cargo.toml`, `Cargo.lock`, `.cargo/`, `vendor/`; `kernel/fs/{vfs.cpp,sbdb.cpp,fs_selftest.cpp}`; `vfs.hpp`/`sbdb.hpp`/`kernel_rust.h` nur nach Spec; `scripts/vendor_crates.py`; libm; `mathtest`; `ts_strip.{h,c}`; `share/js/tests/**`)

**wm**
- wie Rev 8 §12.2 (`kernel/gui/**`, `kernel/drivers/framebuffer.*`, `userspace/tt_ui/**`, `userspace/apps/uidemo/**`, `quickjs/port/mod_tt_ui.c`)
- neu: `kernel/include/ttos/abi/win.h` (nur §10.11)

**shell_ui**
- wie Rev 8 §12.2 (`kernel/apps/**`, `userspace/apps/**` außer `mathtest/`, `uidemo/`, `userspace/share/**` außer `share/js/tests/**`, `kernel/apps/registry.hpp` nur nach Spec)
- neu: **`userspace/apps/tt_monitor/**`**, **`userspace/apps/tt_files/**`**, `userspace/share/js/net_async.js`, `userspace/share/js/examples/async_echo.js`. **Löscht** `kernel/apps/monitor/**` und `kernel/apps/files/**`.

Niemand schreibt in M7b in `userspace/tt_ai/`, `docs/`, `.agents/prompts/`, `agent_pipeline.py`. Ausnahmen mit Vertrag: `Wm::*` (wm, genutzt von sched_abi und shell_ui), `Vfs::vault_*`/`module_file` (rust_drivers, genutzt von sched_abi und wm), `power::request` (kernel_core, genutzt von sched_abi).

### 12.3 Abhängigkeiten zur Link-Zeit

| Konsument | benötigt von |
|---|---|
| kernel_core (libttos) | sched_abi (`syscall.h`, `net.h`, `sys.h`), wm (`win.h`) |
| kernel_core (Harness) | shell_ui (Marker der Selftests, `nettest`, `net_async.js`, Apps) |
| sched_abi (Kernel) | rust_drivers (A.3c, A.5c, `Vfs::vault_state/vault_lock/stats/module_file`), wm (`queue_*`, `take_open_path`, `uwin_pending`, `vault_prompt_open`, `prompt_state`, `list_windows`, `perf`, `notify`, `show_unlock_dialog`), kernel_core (`power::request`) |
| sched_abi (`qjs.elf`) | wm (`ttui_poll_items`, `ttui_next_timer_ms`, `ttui_pump`), kernel_core (`ttos_net_poll`) |
| sched_abi (`python.elf`) | wm (TT-UI), kernel_core (libttos) |
| rust_drivers | sched_abi (Header `caps.h`), – |
| wm (Kernel) | shell_ui (`AppInfo.program`), sched_abi (`proc::spawn`), rust_drivers (`Vfs::vault_unlock/vault_setup`), kernel_core (`KeyEvent.cp`) |
| wm (TT-UI) | kernel_core (`ttos_net_poll`, libc), sched_abi (`net.h`) |
| shell_ui (Kernel) | wm (`Wm::*`), rust_drivers (`ttnet_cap_*`/`ttnet_scan_*` A.5c), kernel_core (`KeyEvent.cp`) |
| shell_ui (Ring 3) | kernel_core (alle neuen `ttos_*`), wm (TT-UI-Erweiterungen) |

---

## 13. Arbeitspakete M7b

### 13.0 Definition of Done (für alle Pakete)

1. Alle Symbole der Checkliste sind implementiert und signaturgleich mit den FROZEN-Headern.
2. Selbstprüfung (§2.5) für **jede** geänderte oder neue Datei grün, ohne Warnungen aus `-Wall -Wextra` in eigenem Code.
3. Keine Datei außerhalb der eigenen Ownership verändert, außer den wörtlichen FROZEN-Änderungen aus §12.1. Keine weak-Symbole, keine Platzhalter.
4. Die eigenen Marker und Pflichtzeilen werden exakt so geloggt (§4.11–§4.14, §6.13, §6.14, §9.11, §11.3, §11.4).
5. Kein Regress gegenüber M6b (§0.4.8). Regeln §0.4.11 eingehalten.
6. Abschlussbericht nach §0.4.7.

M5a–M6b sind abgeschlossen. Die dort genannten Symbole bestehen und behalten ihre Signaturen (außer den in §10.11 genannten Erweiterungen).

### 13.1 `kernel_core`: Tastatur, libttos, Harness

1. **Zuerst:** `keyboard.hpp` (`cp`), `ttos.h`, `power.hpp` (Kommentar) nach §10.11.
2. **Tastatur** (`keyboard.cpp`): `cp` für alle Ereignisse nach §5.14 (DE-Tabelle, Caps Lock, AltGr, `ch`-Regel). US unverändert. Alle Stellen, die `KeyEvent` erzeugen, setzen `cp`.
3. **libttos:** alle Wrapper aus §10.11 (Semantik dort).
4. **`main.cpp`:** `TTOS_BUILD … spec=9`.
5. **`build_iso.py`:** Monitor-Parameter für Lauf A/B, Tastatur-Skript (§11.9) mit Auslösern und Ergebniszeile, Timeouts 540/260 s, Pflichtzeilen/Verbote §11.3, Release: `RELEASE.txt spec=9`, Kontrolle `tt_files`/`tt_monitor` in der Release-Initrd, `share/js/net_async.js` in der Ausschlussliste.
6. **Eigene Prüfung:** C++-Syntaxprüfung `keyboard.cpp`, `main.cpp` (dev und `-DTTOS_RELEASE=1`), libttos nach `<TEMP>` übersetzen und mit einem Testprogramm linken (alle neuen Wrapper, `llvm-nm`), `python -m py_compile scripts/build_iso.py`, Host-Selbsttest in `<TEMP>`: Auslöser-Logik gegen ein synthetisches Log (Reihenfolge, Vorkommen, einmalig), QEMU-Kommandozeilen mit `-monitor`, Marker-/Pflicht-/Verbotslisten, Release-Ausschluss. Eine Tabelle aller DE-Scancodes aus §5.14 als Python-Gegenprobe zur C-Tabelle (Werte vergleichen per Textsuche ist nicht nötig, nur Konsistenz der Harness-Tasten mit §5.14).

**Symbole:** `KeyEvent.cp` (alle Pfade), alle `ttos_*`-Wrapper aus §10.11, Python: Tastatur-Skript (z. B. `KeyTrigger`, `MonitorKeys`), `run_a_mandatory`/`RUN_B_MANDATORY` erweitert.

### 13.2 `sched_abi`: ABI-Header, Syscalls 48–63, KILL, Tresor-Fluss, Systemrechte, QuickJS

1. **Zuerst:** `syscall.h`, `caps.h`, `net.h`, `sys.h` (neu), `proc.hpp` (Kommentar), `qjs_port.h` wörtlich nach §10.11.
2. **`sys_netraw.cpp`:** `NET_POLL` (§4.10, E19), `NET_CAP_*`, `NET_SCAN_*` (§4.11), `static_assert` für Layoutgleichheit `ttos_*` ↔ `ttnet_*`.
3. **`sys_admin.cpp`:** `NET_FW_*`, `SB_DB_*`, `POWER` (§4.12), `DESKTOP` (§4.13), `FS_CTL` (§4.14). Dispatcher 48–63, `static_assert(TTOS_SYS_COUNT == 64)`.
4. **`KILL`** nach §4.12. **Tresor-Fluss** in allen Pfad-Syscalls nach §4.14 (Neustart-Kontext mit Popup-id und Modus).
5. **Proc:** `ttsb_proc_system_grant` in `spawn` nach §9.11 (Log), Vorab-Freigabe ohne `VAULT`, `NET_RAW`, `SYS_ADMIN` (§9.4).
6. **QuickJS:** Event-Quellen und Schleife nach §7.25 (`loop.c`), Promise-Methoden in `mod_socket.c`, `cap_request`-Keywords in `mod_ttos.c`. **MicroPython:** `tt_ui`-Tastatur-Codepoints, `cap_request`-Keywords.
7. **Eigene Prüfung:** Header einzeln (C11 und C++), Kernel-C++-Syntaxprüfung (`sys_netraw.cpp`, `sys_admin.cpp`, `syscall.cpp`, `sys_fs.cpp`, Proc-Dateien), Stack-Frames < 2 KiB (`-Wframe-larger-than=2048`), `qjs.elf` und `python.elf` in `<TEMP>` testlinken (braucht kernel_core und wm, §0.4.9).

**Symbole:** Dispatcher 48–63, geändertes `sys_kill`, `qjs_add_event_source`, `qjs_remove_event_source`, `qjs_cancel_event_sources_for`, JS `connect_async`, `recv_async`, `recv_text_async`, `send_async`, `accept_async`, `recv_from_async`.

### 13.3 `rust_drivers`: kernel_rust.h, net_sec, Sandbox, Tresor

1. **Zuerst:** `kernel_rust.h` nach §8.14.
2. **`abi.rs`:** neue Caps, Masken, `TTNET_POLL_*`.
3. **`net_sec`:** `ttnet_sock_poll`, Besitzer für Capture und Scanner (acquire/release/owner, alte Funktionen nach §8.14), `ttnet_proc_exited` gibt frei, Wipe setzt Besitzer zurück. Feldweise Zustände (§0.4.11).
4. **Sandbox:** Keywords `net_raw`, `sys_admin`, Beschreibungen, `TTSB_PERSISTABLE` neu, `ttsb_can_persist(SYS_ADMIN) = false`, Manifest-Schlüssel `system`, `ttsb_proc_system_grant`, DB-Prüfung mit neuer Maske.
5. **TTFS:** `ttfs_rust_vault_unlock` bei offenem Tresor prüft nur (§5.11-Ergänzung).
6. **Eigene Prüfung:** `cargo check` (§2.5), Stack-Prüfung (§0.4.11), Host-Tests in `%LOCALAPPDATA%\TTOS_1-0\hosttest\rust_drivers` (wenn der Virenschutz sie zulässt): Besitzerlogik (fremd → `LIMIT`, Prozessende räumt auf, SEC-Kompatibilität), `system=1`-Parser (Kommentar, Leerzeichen, `system=0`, fehlend), Grant-Maske, DB mit `NET_RAW` laden/speichern, `SYS_ADMIN` in `allow` → `INVAL`.

**Symbole:** `ttnet_sock_poll`, `ttnet_cap_acquire`, `ttnet_cap_release`, `ttnet_cap_owner`, `ttnet_scan_acquire`, `ttnet_scan_release`, `ttnet_scan_owner`, `ttsb_proc_system_grant`, geänderte `ttnet_cap_start/stop/clear`, `ttnet_scan_start/stop`, `ttnet_proc_exited`, `ttsb_cap_describe/keyword`, `ttfs_rust_vault_unlock`.

### 13.4 `wm`: Window-Server, Popups, TT-UI

1. **Zuerst:** `win.h`, `wm.hpp`, `ui.hpp` (Kommentare), `tt_ui.h` nach §10.11.
2. **Programm-Apps & Desktop-Warteschlange** (§6.13 Nr. 1–5, E17), Logs `TTOS_APP_OPEN … pid=`, `TTOS_APP_WINDOW`, `TTOS_APP_EXIT`, `TTOS_APP_FAIL`.
3. **User-Fenster:** Resize mit Maximal-Surface, Rad, `OPEN_PATH`, `uwin_pending`, `ch` = Codepoint (§6.13 Nr. 6–9).
4. **Popups:** `TTOS_PROMPT_OPEN`, `Alt+E`/`Alt+I`, `sys_admin`-Darstellung, **Tresor-Popup** mit allen Modi und Logs (§6.14, E18).
5. **UTF-8-Eingabe:** `LineEdit`, `TextBuffer`, Spotlight, Unlock-Dialog nach §5.14.
6. **TT-UI** (`userspace/tt_ui/src/**`): alles aus §7.24, `ttui_pump` über `NET_POLL`. **JS `tt_ui`** (`mod_tt_ui.c`): Tastatur-Codepoints als String.
7. **Eigene Prüfung:** C++-Syntaxprüfung `kernel/gui/**` (braucht `registry.hpp` von shell_ui), TT-UI nach `<TEMP>` warnungsfrei, Testlink eines kleinen Programms gegen TT-UI + libttos (alle neuen `ttui_*` referenziert).

**Symbole:** `Wm::launch_ex`, `Wm::queue_launch`, `Wm::queue_open_path`, `Wm::queue_close_window`, `Wm::take_open_path`, `Wm::uwin_pending`, `Wm::vault_prompt_open`, alle neuen `ttui_*` aus §10.11, geändertes Verhalten von `Wm::launch`, `uwin_create`, `Compositor::handle_key_event`, `LineEdit::handle_key`, `TextBuffer::handle_key`.

### 13.5 `shell_ui`: Registry, Ring-3-Apps, Ring-0-Anpassungen, Tests

1. **Zuerst:** `registry.hpp` wörtlich nach §10.11.
2. **Registry:** `program` für `monitor` und `files`, `create = nullptr`. Ring-0-Quellen `kernel/apps/monitor/**`, `kernel/apps/files/**` und ihre Fabriken entfernen. Alle Verweise (TT-Term, Launcher, TT-AI-Code-Übergabe usw.) laufen über `Wm::launch`/`open_path`.
3. **`/bin/tt_monitor.elf`** nach §7.21/§7.22, **`/bin/tt_files.elf`** nach §7.21/§7.23, jeweils mit `app.manifest` (§7.4).
4. **Ring-0-Apps:** TT-Sec Besitzer-Anzeige über A.5c, TT-Term UTF-8 (`cp`), TT-Settings `Spec Rev 9`, Keywords `net_raw`/`sys_admin` (§7.2).
5. **Selftest:** Prüfungen 41–48 und Ausführungsreihenfolge nach §11.4, Manifest + `vault`. **nettest:** `poll`, `raw deny`, `raw allow`, Manifest + `net_raw`. **Share:** `js/net_async.js`, `js/examples/async_echo.js`, `README.txt` (§7.4).
6. **Eigene Prüfung:** C++-Syntaxprüfung der verbleibenden Apps, `tt_monitor`, `tt_files`, `selftest`, `nettest` nach `<TEMP>` übersetzen und gegen libttos + TT-UI linken (braucht kernel_core und wm, §0.4.9), JS-Dateien ASCII ohne Konstrukte aus Rev 5 §7.10.5.

**Symbole:** `main` in `tt_monitor`, `tt_files`, `selftest`, `nettest`, geänderte `AppInfo`-Tabelle, geänderte `App`-Methoden von TT-Sec, TT-Term, TT-Settings.

### 13.6 Integrationsreihenfolge

Alle Pakete laufen parallel. Innerhalb der Welle gilt: sched_abi **zuerst** `syscall.h`, `caps.h`, `net.h`, `sys.h`, `proc.hpp`, `qjs_port.h`. rust_drivers **zuerst** `kernel_rust.h` (braucht `caps.h`, notfalls am Ende erneut prüfen). wm **zuerst** `win.h`, `wm.hpp`, `ui.hpp`, `tt_ui.h`. shell_ui **zuerst** `registry.hpp`. kernel_core **zuerst** `keyboard.hpp`, `ttos.h`, `power.hpp`. Nach der Welle gilt §11.1. Bei Fehlern startet eine **Reparaturwelle** nur mit den betroffenen Ownern und dem Build- bzw. Serial-Log.

### 13.7 Folge-Meilensteine (Vorschau, **nicht** eingefroren, in M7b nicht implementieren)

| Meilenstein | Inhalt | Geplante Schnittstellen |
|---|---|---|
| **M7c Ring-3-Apps** | Umzug in dieser Reihenfolge: **TT-Code** (Editor, Syntax-Highlighting, Run-Knopf, Datei-Dialog), **TT-AI** (Chat, Streaming über `AI_STREAM` Nr. 46 + `NET_POLL` `kind AI`, Route über `SYS_CONFIG`), **TT-Settings**, **TT-Sec** (Firewall/Events über 55–57, Capture/Scanner über 49–54, Sandbox über 58–60), zuletzt **TT-Term** (Konsolen-Host in Ring 3). Danach enthält `kernel/apps/` nur noch Registry und Launcher. TT-UI-Erweiterungen in Python und JS. | Syscalls ab 64: `SYS_CONFIG(op, …)` (Theme, Tastaturlayout, IPv4-Konfiguration, KI-Route, TTFS-Passwort über Kernel-Popup, Tresor-Passwort ändern über Kernel-Popup) mit `sys_admin`; `NET_ADMIN(op, …)` (Kill-Switch aus, Verbindung abbrechen, Recht widerrufen, Caps fremder Prozesse lesen) mit `sys_admin`; `CONSOLE_*` (Konsole anlegen, `spawn` mit Konsole, Vordergrund-pid, Ctrl+C) für TT-Term; `CRYPTO_HASH` (SHA-256/BLAKE3) für TT-Sec-Werkzeuge; `NET_POLL` `kind CONSOLE`. TT-UI: Widget `TTUI_EDITOR` (mehrzeilig, Auswahl, Highlighting-Callback, 48 KiB). Python-/JS-Module `tt_ui` mit Listen, Tabs, Menüs, Dialogen. |
| **M6c TT-AI Ausbau** (optional) | wie Rev 8 §13.7 | `AI_STREAM` in Python/JS über die Event-Quellen aus §7.25 (`kind AI`) |

---

## 14. Änderungen & Klarstellungen gegenüber Headern und Docs

| ID | Betrifft | Festlegung |
|---|---|---|
| A1–A103 | wie Rev 3–8 | gelten weiter (Archive Rev 5 §14 bis Rev 8 §14) |
| A104 | `cr_kernel_core.md` M6b Nr. 1–9, `cr_sched_abi.md` M6b Nr. 1–11 | gelten als normative Klarstellungen von Rev 8 |
| A105 | Rev 8 §13.7 (M7b als eine Welle) | geteilt in M7b (diese Revision) und M7c (§13.7) |
| A106 | `syscall.h` (`TTOS_SYS_COUNT` 48, „≥ 48 ab M7b“) | 48–63 belegt, COUNT 64, M7c ab 64 |
| A107 | `caps.h` Bit 11 „reserviert NET_RAW“ | `NET_RAW` = Bit 11, `SYS_ADMIN` = Bit 12, `ALL_DEFINED` 0x1FFF |
| A108 | Rev 6 §4.4 `KILL` (nur eigene Kinder) | fremde Prozesse mit `sys_admin` (§4.12) |
| A109 | Rev 6 §9.5 „Capture-Daten verlassen den Kernel nur in TT-Sec (pid 0)“ | auch an Ring-3-Besitzer mit `net_raw` (§4.11) |
| A110 | `kernel_rust.h` A.5 (Capture/Scanner ohne Besitzer) | Besitzermodell A.5c, alte Funktionen = Besitzer `TTNET_OWNER_SEC` (§8.14) |
| A111 | Rev 7 §9.4 / Rev 6 §9.4 Vorab-Freigabe (alles außer `FS_SYSTEM`) | zusätzlich ohne `VAULT`, `NET_RAW`, `SYS_ADMIN` |
| A112 | Rev 5 §5.6, `keyboard.hpp` (`ch` ASCII) | neues Feld `cp`, DE-Latin-1-Ebene (§5.14) |
| A113 | `win.h` (`ch` = ASCII, `flags` reserviert, Ereignisse 0–8) | `ch` = Codepoint, `TTOS_WIN_F_RESIZABLE`, Ereignisse 9–11 |
| A114 | Rev 5 §6.6/Rev 7 §6.6 (Popup: nur `Esc`) | `Alt+E`/`Alt+I`, Log `TTOS_PROMPT_OPEN` (§6.14) |
| A115 | Rev 7 §5.11/§7.17, A68 („Passwort im Popup folgt in M7b“) | umgesetzt: Tresor-Popup (§4.14, §6.14) |
| A116 | `registry.hpp` (`create` immer gesetzt) | `program` für Ring-3-Apps, `create = nullptr` |
| A117 | Rev 7 §7.2 (TT-Monitor, TT-Files in Ring 0) | Ring 3 (§7.22, §7.23), Ring-0-Quellen entfernt |
| A118 | `qjs_port.h` (Rev 5 §7.9.2 FROZEN, „unverändert“ bis Rev 8) | Event-Quellen (§7.25) |
| A119 | `tt_ui.h` Rev 7 (7 Widget-Arten, keine Dialoge) | Erweiterungen §7.24 |
| A120 | Rev 6 §9.2 Manifest-Grammatik | Schlüssel `system=1` (§9.11) |
| A121 | `kernel_rust.h` `TTSB_PERSISTABLE` | mit `NET_RAW` |
| A122 | `power.hpp` („nie aus Syscall-Kontext“) | `request()` darf aus dem Syscall-Kontext gerufen werden |
| A123 | Rev 8 §11.4 (Ausführung 1–40 numerisch) | Reihenfolge §11.4 (neue Netzprüfungen vor 34) |
| A124 | Rev 8 §11.2 (Timeouts 420 s / 200 s, kein Monitor in A/B) | 540 s / 260 s, QEMU-Monitor mit Tastatur-Skript |
| A125 | Rev 7 §5.11 `vault_unlock` bei offenem Tresor (nicht festgelegt) | prüft nur das Passwort, Zustand bleibt |
| A126 | `PLAN.md`/`docs/GUI_AND_APPS.md` (alle 7 Apps sandboxed) | M7b: 2 Apps, M7c: übrige 5 |
| A127 | `docs/SECURITY.md` §1.1 (`CAP_FS_VAULT` „Fragt Benutzer + Passwort“) | erfüllt für Ring 3 (§4.14) |