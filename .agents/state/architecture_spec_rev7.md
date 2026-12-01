# TTOS 1.0 – Architektur-Spezifikation (Interface-Vertrag)

**Revision 7 · Stand 2026-11-29 · Owner: System-Architekt · Gültig für Meilenstein M7a „Release“ (Roadmap Phase 7, erste Welle)**

> Verbindlich für Orchestrator und alle Worker. Rangfolge bei Widersprüchen:
> (1) diese Spec → (2) FROZEN-Header (§12.1) → (3) Archiv Rev 6 (`.agents/state/architecture_spec_rev6.md`) → (4) Archiv Rev 5 (`.agents/state/architecture_spec_rev5.md`) → (5) `docs/*.md` → (6) `PLAN.md`.
> Rev 7 ersetzt Rev 6. **Alle Verträge aus Rev 6 (M6) gelten weiter**, soweit Rev 7 sie nicht ausdrücklich ändert (Liste: §14, A54 ff.). Der M6-Code (Commit `eecf10c`) ist der Ist-Stand und darf nicht regressieren.
> Steht bei einem Abschnitt nur „unverändert (Rev 6 §x)“, gilt er **wörtlich** wie im Archiv Rev 6. Verweist Rev 6 dort ihrerseits auf „Rev 5 §x“, gilt das Archiv Rev 5.
> Die Abschnittsnummern §4.3, §4.4, §4.6, §5.4, §5.6, §6, §6.4, §7, §7.6, §8.4 und §10 werden von FROZEN-Headern zitiert und bleiben stabil. Neue Abschnitte: §2.9, §3.6, §4.7, §5.10–§5.12, §6.9–§6.11, §7.16, §7.17, §8.8–§8.11, §9.9, §9.10, §10.9, §11.7.
> M7 ist aufgeteilt (§0.2). **Diese Welle setzt M7a um.** M7b ist in §13.7 beschrieben und wird in dieser Welle **nicht** implementiert.
> Die `tasks.json` aus der M6-Welle ist **veraltet**. Der Orchestrator ersetzt sie nach §0.3.

---

## 0. Lagebild & Auftrag

### 0.1 Ist-Stand (am 29.11.2026 im Repository geprüft)

| Bereich | Stand |
|---|---|
| M6 komplett (Rev 6): E1000, smoltcp 0.12.0, Firewall, Kill-Switch, Syscalls 29–44, TT-Sec-Suite, TT-AI-Bridge über COM2 | implementiert, **abgenommen** (`python scripts/build_iso.py --test` normal mit 13 Markern und `--stealth` mit 12 Markern, Selftests 34/34, Host-Prüfungen tcp/udp/ai/probe) und **committet** (`eecf10c`) |
| Fixes nach der M6-Welle (`.agents/state/cr_*.md`) | Cargo-Target-Verzeichnis unter Windows `%LOCALAPPDATA%\TTOS_1-0\rust-target` (`rust_target_dir()`, Override `TTOS_RUST_TARGET_DIR`). `ttnet_init` konstruierte `NetCore` als Stack-Temporary (205-KiB-Frame auf dem 64-KiB-Boot-Stack, Triple Fault), jetzt `const { NetCore::new() }`. `JS_NewTypedArray` mit 3 argv. `net_selftest.py` nutzt nur `ticks_ms`/`ticks_diff`. |
| ATA | `Ata::init(false)` lädt das Disk-Image beim Boot in die RAM-Kopie (CR-1 aus M5 ist erledigt). Persistenz über Neustarts funktioniert technisch, wurde aber nie automatisch getestet. |
| TTFS | Superblock v2. Block 6 („Journal“) wird beim Formatieren verschlüsselt mit Nullen geschrieben und sonst nicht benutzt. `TTOS_PERM_VAULT_ENC` ist **nur ein Flag**: Es gibt kein eigenes Tresor-Passwort. Im `--test`-Normallauf bleibt TTFS gesperrt (`unlocked=0`), Datei-Prüfungen melden dort `skip`. `/system`, `/apps`, `/home`, `/models`, `/tmp` werden beim Formatieren angelegt. |
| Sandbox | Entscheidungen gelten nur für die Lebensdauer des Prozesses. Caps Bit 0–8 (`TTOS_CAP_ALL_DEFINED = 0x1FF`). Popups haben zwei Knöpfe. |
| Syscalls | 0–27, 29–44. Nr. 28 ist reserviert (`CLIPBOARD`) und liefert `NOSYS`. `TTOS_SYS_COUNT` = 45. |
| Netz | `c_net_*` sind in `e1000.cpp` definiert. `ttos_net_info_t.nic` wird in Rust fest auf `"e1000"` gesetzt. Nur DHCP. |
| CPU-Schutz | NX, SMEP (falls vorhanden). **Kein SMAP.** QEMU läuft mit dem Standardmodell `qemu64` (ohne SMEP/SMAP). Der Test hat SMEP also bisher nie aktiv gesehen. |
| Power | Kein ACPI, kein Herunterfahren. Die Harness beendet QEMU nach `TTOS_USER_OK` von außen. Limine-Requests ohne RSDP. |
| GUI | Font 8×16 nur ASCII 0x20–0x7E. TT-UI und TT-AI schreiben Umlaute um (ä→ae). Keine Zwischenablage. `LineEdit`/`TextBuffer` kennen kein Ctrl+C/V. Der Compositor rendert höchstens 60 FPS, misst aber nichts. |
| Built-in-Apps | rund 10 000 Zeilen C++ in Ring 0 (TT-Sec 2600, TT-Term 2270, Compositor 2700) |
| Build | `build_iso.py` kennt `--run`, `--test`, `--stealth`, `--build-dir`. Es gibt keinen Release-Modus. `boot/limine.conf` hat zwei Einträge. |
| Umgebung | Windows nativ, LLVM unter `C:\Program Files\LLVM\bin`, QEMU unter `C:\Program Files\qemu`, Rust nightly (`x86_64-pc-windows-gnu`), Target `x86_64-unknown-none`. **Kein WSL**, kein `make`, kein `nasm`, kein `xorriso`. Trend-Micro-Ordnerschutz auf `Documents`. |

### 0.2 Ziel von M7a und Aufteilung von M7

M7 aus der Vorschau Rev 6 §13.7 ist für eine Welle zu groß (allein der Umzug der Built-in-Apps nach Ring 3 betrifft rund 10 000 Zeilen und braucht neue Syscalls für Firewall, Capture und Scanner). M7 wird deshalb aufgeteilt:

- **M7a (diese Welle) „Release-Fundament“:** alles, was ein auslieferbares, sicheres TTOS 1.0 braucht und sich automatisch testen lässt.
- **M7b (Folgewelle) „Ring-3-Plattform“:** Built-in-Apps nach Ring 3, `TTOS_CAP_NET_RAW` für Ring 3, Promise-basierte JS-Sockets (Erweiterung von `qjs_port.h` um Event-Quellen), UTF-8-Tastatureingabe. Details in §13.7.
- Die lokale Mini-LLM-Engine (M6b) ist **nicht** Teil von M7.

Nach M7a gilt:

- **Release-ISO:** `python scripts/build_iso.py --release` baut eine Release-ISO mit einem Kernel, der mit `-DTTOS_RELEASE=1` übersetzt ist. Er ignoriert alle Test-Tokens (startet also nie den Selftest), die Initrd enthält keine Testprogramme, der Limine-Editor ist abgeschaltet. Ein automatischer Smoke-Boot prüft, dass die ISO ohne Selftest bis zum Desktop bootet und sich über den ACPI-Power-Button sauber ausschalten lässt (§2.9, §11.7).
- **ACPI-Shutdown mit Zero-Trace:** Herunterfahren und Neustart über ACPI (FADT, `_S5_`, Reset-Register) aus dem Systemmenü, TT-Settings, TT-Term und per Power-Button (SCI). Vor dem Ausschalten werden Schlüssel, Puffer, RAM-Disk, Heap, freie Seiten und der Bildschirm genullt (§5.12, §9.10).
- **Dauerhafte Berechtigungen und Firewall-Regeln** in `/system/sandbox.db`: Popups bekommen „Immer erlauben“. Die Datei bindet Entscheidungen an Pfad **und** SHA-256 des Programms. Firewall-Regeln mit dem Flag „dauerhaft“ und die statische IP-Konfiguration liegen in derselben Datei. Die Datei liegt verschlüsselt in TTFS und wird nach dem Entsperren geladen (§8.9, §8.10).
- **Tresor-Passwort:** `/home/vault` bekommt ein eigenes Passwort. Dateien darin werden zusätzlich mit einem Tresor-Schlüssel versiegelt (§5.11).
- **SMAP:** Der Kernel greift nur in markierten Fenstern auf User-Speicher zu (§4.3 E15, §4.5).
- **Zwischenablage:** Syscall 28 `CLIPBOARD`, Kernel-Ablage im Window-Server, Ctrl+C/X/V in Kernel-Widgets und TT-UI, API in libttos, Python und JS (§4.7, §6.9).
- **UTF-8-Font:** Latin-1 und ausgewählte Symbole werden echt dargestellt (Anzeige, nicht Eingabe) (§6.10).
- **VirtIO-Net** (Legacy-Schnittstelle) als zweiter NIC-Treiber und **statische IPv4-Konfiguration** (Cmdline `ip=`, TT-Settings, dauerhaft speicherbar) (§5.10, §8.5).
- **60-FPS-Feinschliff:** Frame-Pacing, Schadensrechtecke, Leistungszähler, Marker `TTOS_DESKTOP_READY` (§6.11).
- **Automatischer Test:** zwei QEMU-Läufe im Normalmodus auf demselben Disk-Image (Lauf A mit E1000 und dem vollen Selftest, Lauf B mit VirtIO-Net, statischer IP und Prüfung der Persistenz), ein Stealth-Lauf mit Prüfung, dass das Disk-Image unberührt bleibt. Jeder Lauf endet damit, dass sich der Gast per ACPI selbst ausschaltet (§11).

Abnahme (§11): `python scripts/build_iso.py --test` und `--test --stealth` bestehen, und `python scripts/build_iso.py --release` baut eine Release-ISO und besteht den Smoke-Boot.

**Entscheidungen:**

| Punkt | Entscheidung | Begründung |
|---|---|---|
| Aufteilung | M7a/M7b wie oben | Ring-3-Apps, NET_RAW und Promise-Sockets hängen zusammen (TT-Sec in Ring 3 braucht NET_RAW und Ereignis-Multiplexing). Alles andere ist unabhängig und testbar. |
| Ort von `sandbox.db` | `/system/sandbox.db` in TTFS (verschlüsselt, AEAD-geschützt), Laden nach dem Entsperren | Offline-Manipulation („Rechte vergeben“) scheitert an der AEAD-Prüfung. Vor dem Entsperren gelten nur Sitzungsrechte. Ring 3 hat keinen Zugriff (`/system` = `FS_SYSTEM`, hart verweigert). |
| Bindung dauerhafter Rechte | normalisierter Programmpfad **und** SHA-256 der ganzen ELF-Datei | Ein Prozess mit `fs_write` kann sonst ein fremdes Programm unter `/home` ersetzen und dessen Rechte erben. Ein Update der ISO verlangt neue Zustimmung. |
| Nicht dauerhaft speicherbar | `vault`, `fs_system` (hart verweigert), Auto-Caps | Tresor-Zugriff soll jedes Mal bewusst erfolgen. |
| Parser für `sandbox.db` | Rust (`sandbox`) | Regel §1: Bytes aus Dateien werden im Kernel in Rust geparst. |
| Tresor | eigener 256-Bit-Schlüssel, mit Tresor-Passwort gewrappt im (VMK-verschlüsselten) Block 6. Dateiinhalt unter `/home/vault` zusätzlich mit ChaCha20-Poly1305 versiegelt | kompatibel mit bestehenden v2-Volumes (Block 6 = Nullen = „kein Tresor“), kein neues Superblock-Format |
| Zwischenablage, Zugriffsregel | erlaubt ohne Rückfrage, wenn der Aufrufer das fokussierte Fenster besitzt (bzw. der Vordergrundprozess des fokussierten TT-Term ist). Sonst neue Cap `clipboard` (ASK, dauerhaft speicherbar) | Schutz vor Hintergrund-Mitlesen (Passwörter) und Clipboard-Hijacking, ohne TT-UI-Apps mit Popups zu stören |
| VirtIO-Net | Legacy-Schnittstelle (I/O-BAR, PCI `1AF4:1000`) | ohne MSI-X und ohne Modern-Capabilities, passt zum PIC-Modell (E1) |
| SMAP-Umsetzung | AC-Flag über `pushfq/popfq` statt `stac/clac`, AC-Löschen im ISR-Stub | läuft auch auf CPUs ohne SMAP (keine `#UD`), Ring 3 kann AC nicht in den Kernel schmuggeln |
| ACPI | C++ (kernel_core), nur statische Tabellen (FADT, DSDT-Suche nach `_S5_`), kein AML-Interpreter | Firmware-Tabellen gehören zur vertrauenswürdigen Plattform. Strikte Grenzprüfungen genügen. |
| Release-Garantie „nie Selftest“ | zur Übersetzungszeit (`TTOS_RELEASE=1`): Test-Tokens werden ignoriert, Testprogramme fehlen in der Initrd, Limine-Editor aus | wirkt auch, wenn jemand die `limine.conf` auf dem Medium ändert |
| Test der Persistenz | Lauf B bootet dasselbe Image **ohne** Vorab-Freigabe. Ein Popup würde den Test blockieren und ist verboten. | prüft dauerhafte Rechte, dauerhafte Firewall-Regel und Tresor über einen echten Neustart |
| Test-Entsperrung | Token `testunlock=1` (nur Dev-Kernel mit `selftest=1`) versucht das Standardpasswort `ttos` | Das ist nicht mehr, als jeder im Unlock-Dialog eintippen kann. Ein geändertes Passwort lässt den Versuch scheitern. |
| Neue Crates | **keine** | Kein Internet für Worker nötig. `Cargo.toml` bleibt unverändert. |

**Nicht Teil von M7a** (siehe §13.7): Built-in-Apps in Ring 3, `TTOS_CAP_NET_RAW`, Promise-Sockets und `qjs_port.h`-Änderungen, UTF-8-Tastatureingabe, Textauswahl in Editoren, Tresor-Passwort im Popup, AHCI/VirtIO-Block, IPv6, TLS, lokales LLM (M6b).

### 0.3 Regeln für den Orchestrator

1. Gib genau die 5 Schlüssel `kernel_core`, `sched_abi`, `rust_drivers`, `wm`, `shell_ui` aus. Jeder Schlüssel bekommt genau das Paket §13.1 bis §13.5.
2. Jeder Aufgabentext beginnt mit: *„Lies `.agents/state/architecture_spec.md` (Revision 7) vollständig, insbesondere §0.4, §12 und §13.0. Für Abschnitte mit dem Vermerk ‚unverändert (Rev 6 §x)‘ gilt `.agents/state/architecture_spec_rev6.md`, für dortige Verweise ‚Rev 5 §x‘ gilt `.agents/state/architecture_spec_rev5.md`. Setze Paket §13.n vollständig um. Keine Rückfragen.“* Danach folgen die Kernpunkte des Pakets, die Ownership-Liste aus §12.2 und die Symbol-Checkliste.
3. Erfinde keine neuen Schnittstellen und verschiebe keine Dateien zwischen Workern.

### 0.4 Regeln für alle Worker (verbindlich)

1. Schreibe nur Dateien aus deiner eigenen Ownership (§12.2). FROZEN-Dateien (§12.1) bleiben unverändert. **Ausnahme:** Die in §12.1 mit „ändert <Worker>“ markierten FROZEN-Header passt genau dieser Worker **als Erstes** in der Welle **wörtlich** nach dieser Spec an (nur die angegebenen Änderungen, sonst nichts). Brauchst du eine Änderung an fremden oder FROZEN-Dateien, notiere sie in `.agents/state/cr_<worker>.md` (anhängen, Bestehendes nicht löschen).
2. Implementiere **jedes** Symbol, das dein Paket nennt (Checkliste §13.n). Verboten: `__attribute__((weak))`, Stubs für Symbole anderer Worker, leere Funktionsrümpfe, „TODO“-Platzhalter.
3. Keine vollständigen Builds nach `build/` während der Welle. Prüfe deinen Code mit der Selbstprüfung aus §2.5, Ausgaben gehen ins Temp-Verzeichnis. Link- und QEMU-Test laufen nach der Welle (§11).
4. C++ im Kernel: keine globalen Objekte mit Konstruktor, keine funktionslokalen `static` mit nichttrivialem Konstruktor, **kein x87/MMX/SSE** (E12), keine Exceptions, kein RTTI.
5. Texte, die Kernel, TT-UI oder Runtimes ausgeben, und alle Quelltext-Literale sind reines **ASCII** (Umlaute als ae/oe/ue/ss, Nicht-ASCII-Bytes in Tests nur als Escape `\xc3\xa4`). Ausnahme: Glyphentabellen des Fonts (§6.10). Code-Kommentare auf Englisch.
6. Rückfragen gibt es nicht. Bei Unklarheit wählst du die konservativste Lösung, die zur Spec passt, und notierst sie in `cr_<worker>.md`.
7. Am Ende berichtest du: geänderte Dateien, Ausgabe der Selbstprüfung, offene CRs.
8. **Kein Regress:** Alle M5a–M6-Funktionen, Marker und Prüfungen (`[selftest] 1–34`, `[py] 1–16`, `[js] 1–18`, `[ts] 1–10`, `[pynet]`, `[jsnet]`, `[nettest]`, `mathtest`, `fpustress`, Host-Prüfungen) funktionieren unverändert. Selftest-Prüfung 9 (`deny_cap_net`) bleibt gültig.
9. **Fremde Dateien für die Selbstprüfung:** Fehlt eine Datei eines anderen Workers, wiederhole die Prüfung am Ende deiner Arbeit. Fehlt sie dann noch, notiere das im Bericht. Lege fremde Dateien nie selbst an.
10. **Netzwerkzugriff:** Kein Worker braucht Internet. Neue Crates und Änderungen an `rust_modules/vendor/`, `Cargo.toml`, `Cargo.lock` sind verboten.
11. **Lehren aus M6 (normativ):**
    - Cargo-Target-Verzeichnis nur über `rust_target_dir()` (Windows: `%LOCALAPPDATA%\TTOS_1-0\rust-target`). Nie unter `Documents` bauen. Das gilt auch für die Selbstprüfung: `--target-dir` liegt im Temp-Verzeichnis.
    - Große Rust-Structs (`NetCore`, Capture-Ring, Firewall, Scanner, Socket-Puffer, `sandbox.db`-Tabellen, Tresor-Puffer) werden **nie** zur Laufzeit per Wert konstruiert oder zugewiesen. Erlaubt sind `const { … }`-Initialisierung und Rücksetzen Feld für Feld bzw. Schleifen. Prüfung: `llvm-objdump -d` auf die Staticlib, kein Stack-Frame > 4 KiB (`subq $0x…,%rsp` bzw. Probe über `%r11`).
    - `JS_NewTypedArray` immer mit 3 argv (`{ab, JS_UNDEFINED, JS_UNDEFINED}`).
    - Das MicroPython-Modul `time` kennt nur `time`, `ticks_ms`, `ticks_diff`, `sleep`, `sleep_ms`, `localtime` (kein `ticks_add`).

### 0.5 Hinweise zur Pipeline (für den Nutzer, nicht für Worker)

| ID | Befund | Empfehlung |
|---|---|---|
| P1 | `agent_pipeline.py` überschreibt diese Datei mit der End-Ausgabe des Architekten. Die vollständige Rev 6 liegt als Archiv in `.agents/state/architecture_spec_rev6.md` (vom Architekten vor dieser Ausgabe angelegt), Rev 5 in `…_rev5.md`. | Beide Archive nicht löschen, beide committen. |
| P4 | Die veraltete `tasks.json` wird nur ersetzt, wenn der Orchestrator durchläuft. | Bricht er ab, die Datei vor `--resume` löschen. |
| P5 | Die Pipeline baut und testet nicht zuverlässig (P11). | Nach der Welle §11.1 manuell ausführen. |
| P6 | `build/`, `*.iso` und `__pycache__` sind teilweise eingecheckt. `build/limine/` ist neu und nicht verfolgt. | In `.gitignore` aufnehmen (Entscheidung des Nutzers). |
| P11 | Der Build-Schritt der Pipeline ruft `wsl make` auf. Er scheitert immer. | Ergebnis ignorieren, §11.1 ausführen. |
| P12 | Der Test öffnet Ports auf `127.0.0.1` (Echo, KI-Attrappe, zwei Inbound-Weiterleitungen, im Release-Smoke den QEMU-Monitor). | Windows-Firewall-Abfragen dürfen abgelehnt werden (nur Loopback). |
| P13 | `--test` (normal) dauert länger als in M6: zwei QEMU-Läufe plus Ausschalten (erwartet 5–7 min unter TCG). | – |
| P14 | Trend Micro blockiert frisch gebaute Host-Programme, die in `Documents` schreiben (betrifft Cargo-Build-Skripte). | Regel §0.4.11 einhalten. |

---

## 1. Systemüberblick & Schnittstellen-Matrix

```text
Ring 3   /bin/python.elf           /bin/qjs.elf                 /bin/<prog>.elf (C11), selftest, nettest
         (socket, ttos.clipboard_*, tt_ui copy/paste)
            │                         │                                 │
         userspace/tt_ui (§7.6: UTF-8-Font, Copy/Paste) ────────────────┤
         userspace/libttos (libc, libm, Streams, ttos_net_*, ttos_clipboard_*, §10) ─┘
            │  int 0x80  (§4.4, §4.7; AC=0 beim Eintritt, §4.2)          Userspace-ABI (§10)
════════════╪═════════════════════════════════════════════════════════════════════════════════════
Ring 0      ▼
         kernel/syscall   Dispatcher, User-Copy (SMAP-Fenster), sys_net, sys_clip (28)      (sched_abi)
         kernel/proc      Scheduler, Prozesse, ELF-Identität (SHA-256), shutdown_all        (sched_abi)
         kernel/gui       Window-Server, Popups (3 Knöpfe), Zwischenablage, UTF-8-Font,
                          Power-Dialog, Frame-Pacing                                        (wm)
         kernel/apps      7 Dock-Apps (TT-Settings: Sicherheit/Tresor/Netz/System)          (shell_ui)
         kernel/power     Shutdown-Ablauf, Zero-Trace, ACPI S5/Reset                        (kernel_core)
         kernel/fs        Vfs (+Tresor) · Sbdb-Glue · Initrd                  (rust_drivers · sched_abi)
            │  extern "C"  (§8, abi/kernel_rust.h, Section A)
         rust_modules     TTFS v2 (+Tresor) · Sandbox (+dauerhafte Rechte, sandbox.db) · Crypto ·
                          net_sec (+statische IP, dauerhafte Regeln) · ai_bridge · Wipe   (rust_drivers)
            │  extern "C"  (Section B)
         kernel/mm, drivers   PMM/VMM (+SMAP, Wipe), Heap, ATA, PIT (+µs), KBD, RTC, COM1/COM2,
                              PCI, E1000, VirtIO-Net, NIC-Dispatch, ACPI                    (kernel_core)
         kernel/arch/x86_64   GDT/TSS, boot.asm (+User-Access-Fenster) (kernel_core) · IDT, ISR (sched_abi)
════════════════════════════════════════════════════════════════════════════════════════════════════
Boot     Limine v8 (+RSDP) → kmain (§3)                                                     (kernel_core)
Host     build_iso.py: Test-Läufe A/B/Stealth, Release-Build + Smoke (QEMU-Monitor)          (kernel_core)
```

| Grenze | Mechanismus | Vertrag | Dateien |
|---|---|---|---|
| Limine → Kernel | Limine-Requests (+RSDP), `limine.conf` | §3 | `main.cpp`, `boot/limine.conf` |
| ASM ↔ C++ | `extern "C"`, `InterruptFrame` | §4.1, §4.2 | `interrupts.asm`, `boot.asm`, `idt.*`, `gdt.*` |
| Kernel ↔ Ring 3 | `int 0x80`, C11-ABI-Header | §4.4–§4.7, §10 | `abi/{types,syscall,fs,proc,win,caps,net}.h`, `ttos.h` |
| C++ ↔ Rust | `extern "C"`, (ptr, len), `TTOS_ERR_*` | §8 | `abi/kernel_rust.h`, `rust_modules/abi.rs` |
| C++ ↔ C++ (zwischen Workern) | FROZEN-C++-Header | §4.3, §5–§7, §10.9 | `proc.hpp`, `vfs.hpp`, `wm.hpp`, `ui.hpp`, **`power.hpp`**, **`sbdb.hpp`**, `registry.hpp`, `rtc.hpp`, `keyboard.hpp`, `address_space.hpp`, `initrd.hpp` |
| Ring-3-Programm ↔ TT-UI / libc | C11-API | §7.6, §10 | `tt_ui.h`, `userspace/libttos/include/**` |
| Python-Skript ↔ System | Module `ttos`, `time`, `tt_ui`, `json`, `re`, `io`, `socket` | §7.7, §7.12 | `userspace/runtimes/micropython/port/` |
| JS/TS-Skript ↔ System | Module `ttos`, `tt_ui`, `socket`, Globals | §7.9, §7.11, §7.13 | `userspace/runtimes/quickjs/port/` |
| Gast ↔ Host-KI | Zeilenprotokoll über COM2 | Rev 6 §7.15 | unverändert |
| Gast ↔ Test-Harness | slirp, COM2-Attrappe, Serial-Marker, **QEMU-Exit-Code, QEMU-Monitor** | §11.2, §11.7 | `scripts/build_iso.py` |
| Kernel ↔ Firmware | ACPI-Tabellen (RSDP, RSDT/XSDT, FADT, DSDT), PM1-Register, SCI | §5.12 | `kernel/drivers/acpi.*`, `kernel/power/*` |

**Welche Sprache wofür (unverändert):** Assembly nur für Einsprünge, Stack-Tausch, `setjmp` und die User-Access-Fenster. C++ für Kernel-Kern, Treiber (inkl. VirtIO, ACPI), GUI, Built-in-Apps. Rust für alles im Kernel, was nicht vertrauenswürdige Bytes parst oder verschlüsselt (neu: `sandbox.db`, Tresor-Siegel). C11 für Ring 3. Python und JS/TS für Nutzer-Skripte.

---

## 2. Build- & Toolchain-Vertrag

### 2.1 Kanonischer Build

`python scripts/build_iso.py` ist der **einzige** kanonische Build (Windows nativ, kein WSL). Das `Makefile` delegiert nur (neues Ziel `release`).

| Aufruf | Wirkung |
|---|---|
| `python scripts/build_iso.py` | wie Rev 6 (Dev-Kernel mit `-DTTOS_RELEASE=0`, `ttos-1.0.iso`) |
| `… --run [--stealth] [--virtio]` | Build, dann QEMU interaktiv (§11.2). `--virtio` nutzt VirtIO-Net statt E1000. |
| `… --test` | Build, Test-ISOs A und B, Host-Harness, **Lauf A** (E1000, voller Selftest) und **Lauf B** (VirtIO, statische IP, Persistenz) auf demselben Image, Marker- und Host-Prüfung (§11). Exit 0 = bestanden. |
| `… --test --stealth` | Build, Test-ISO A, **Stealth-Lauf A**, zusätzlich Prüfung, dass das Disk-Image unberührt ist |
| **`… --release [--no-smoke]`** | **neu:** Release-Build nach §2.9 und Smoke-Boot nach §11.7 (mit `--no-smoke` nur Build). Exit 0 = bestanden. |
| `… --build-dir <pfad>` | alle Zwischen- und Ausgabedateien in `<pfad>` |

Zusätzliche Ausgaben: `build/ttos-test-b.iso`, `build/serial-test-b.log`, `build/release/` (§2.9).

### 2.2 Flags

- **Kernel C++:** unverändert (Rev 6 §2.2), zusätzlich **`-DTTOS_RELEASE=0`** (Dev) bzw. **`-DTTOS_RELEASE=1`** (Release). Jede Kernel-Datei darf `TTOS_RELEASE` auswerten. Nur `main.cpp` (Test-Tokens) und die Anzeige in TT-Settings sollen es tun.
- **Rust, Userspace C, MicroPython, QuickJS, Userspace-Link:** unverändert (Rev 6 §2.2).

### 2.3 NASM-Subset

unverändert (Rev 6 §2.3 → Rev 5 §2.3). Hinweis: `pushfq`, `popfq`, `btr rax, 18`, `bts rax, 18`, `push rax`, `pop rax` sind im Subset gültig (Größe aus dem Register). `stac`/`clac` werden **nicht** verwendet (§4.5).

### 2.4 Userspace-Konvention

Wie Rev 6 §2.4. Neu bzw. geändert:

| Quelle | Ziel in `initrd.tar` |
|---|---|
| `userspace/apps/selftest/app.manifest` | `bin/selftest.manifest` (Caps um `clipboard` erweitert, §7.4) |
| `userspace/runtimes/micropython/app.manifest` | `bin/python.manifest` (Caps um `clipboard` erweitert) |
| `userspace/runtimes/quickjs/app.manifest` | `bin/qjs.manifest` (Caps um `clipboard` erweitert) |
| `userspace/share/**` | `share/**` (neu: `python/examples/clip.py`, `js/examples/clip.js`) |

Erwartet nach M7a: etwa 60 Initrd-Einträge (Grenze 256). Release-Initrd: §2.9.

### 2.5 Selbstprüfung pro Worker (schreibt nichts nach `build/`)

Wie Rev 6 §2.5. Ergänzungen:

```text
Rust     : cd rust_modules && cargo check --frozen --release --target x86_64-unknown-none --target-dir <TEMP>/rs
Rust-Host: Logiktests (sandbox.db-Parser, Tresor-Siegel, IP-Validierung) als #[cfg(test)]-Module; Ausfuehrung
           auf einer Kopie in <TEMP> mit rustc --test (Host-Target), nie im Kernel-Build
Stack    : llvm-objdump -d <TEMP>/rs/x86_64-unknown-none/release/libttos_rust.a | Suche nach Frames > 4 KiB (§0.4.11)
C++      : clang++ <Kernel-Flags §2.2 inkl. -DTTOS_RELEASE=0> -fsyntax-only <datei.cpp>  (kernel_core zusaetzlich
           main.cpp mit -DTTOS_RELEASE=1)
```

### 2.6 MicroPython-Vendoring, 2.7 QuickJS-Vendoring, 2.8 Cargo-Workspace

unverändert (Rev 6 §2.6–§2.8). Normativ ergänzt: Das Cargo-Target-Verzeichnis bestimmt `rust_target_dir(build_dir)` (Windows `%LOCALAPPDATA%\TTOS_1-0\rust-target`, sonst `<build>/rust`, Override `TTOS_RUST_TARGET_DIR`). Die Staticlib wird nach `<build>/libttos_rust.a` kopiert.

### 2.9 Release-Build (neu, normativ, Owner kernel_core)

`python scripts/build_iso.py --release [--no-smoke] [--build-dir B]`:

1. `verify_offline`, Rust-Build, Userspace-Build (alle Programme, Runtimes) wie beim normalen Build nach `B`.
2. Kernel mit `-DTTOS_RELEASE=1` übersetzen. Objekte nach `B/release/obj/`, ELF nach `B/release/ttos.elf`. Der Dev-Kernel und `ttos-1.0.iso` werden dabei weder gebaut noch verändert.
3. **Release-Initrd** `B/release/initrd.tar`: wie die normale Initrd, aber **ohne** `bin/selftest.elf`, `bin/selftest.manifest`, `bin/nettest.elf`, `bin/nettest.manifest`, `share/python/selftest.py`, `share/python/net_selftest.py`, `share/js/selftest.js`, `share/js/selftest_ts.ts`, `share/js/net_selftest.js`, `share/js/tests/**`. Danach Kontrolle: Enthält das Archiv einen dieser Pfade → `RuntimeError` (Exit 1).
4. **Release-`limine.conf`** `B/release/limine.conf`: aus `boot/limine.conf`. Erste Zeile `editor_enabled: no`, `timeout: 3` bleibt. Kontrolle: Kommt in einer `cmdline` eines der Tokens `selftest=`, `nettest=`, `aitest=`, `testunlock=`, `persist=`, `poweroff=` vor → `RuntimeError`.
5. ISO `B/release/ttos-1.0-release.iso` mit dem vorhandenen Python-ISO-Builder (Release-Kernel, Release-Initrd, Release-Config).
6. `B/release/SHA256SUMS` (Zeilen `<hex>  <datei>` für ISO, `ttos.elf`, `initrd.tar`) und `B/release/RELEASE.txt` (ASCII: `TTOS 1.0.0`, `kind=release`, `spec=7`, Build-Zeit UTC ISO-8601, `git=<kurzer Hash>` über `git rev-parse --short HEAD` oder `unknown`, Größen der drei Dateien in Byte).
7. Ohne `--no-smoke`: Smoke-Boot nach §11.7. Ausgabe `[TTOS][PASS] release smoke` bzw. `[TTOS][FAIL] release smoke: <grund>`.
8. Abschluss `[TTOS] Release-ISO: <pfad> (<MiB> MiB)`.

---

## 3. Boot-Vertrag

### 3.1 Limine-Requests

Wie Rev 6 §3.1. **Neu:** RSDP-Request (`LIMINE_RSDP_REQUEST`, Revision 0). Bei Base Revision 2 ist `response->address` eine HHDM-Adresse, ab Revision 3 physisch. `Acpi::init` akzeptiert beides: Ist der Wert ≥ HHDM-Offset, gilt er als virtuell, sonst als physisch (+HHDM). Fehlt die Antwort: `TTOS_ACPI_NONE`.

### 3.2 `boot/limine.conf`

```text
timeout: 3

/TTOS 1.0 - Normal Mode (Persistent TTFS)
    protocol: limine
    path: boot():/boot/ttos.elf
    module_path: boot():/boot/initrd.tar
    cmdline: mode=normal
    resolution: 1280x800x32

/TTOS 1.0 - Stealth / RAM-Only Privacy Mode
    protocol: limine
    path: boot():/boot/ttos.elf
    module_path: boot():/boot/initrd.tar
    cmdline: mode=stealth
    resolution: 1280x800x32

/TTOS 1.0 - Stealth + Offline (Kill-Switch ab Boot)
    protocol: limine
    path: boot():/boot/ttos.elf
    module_path: boot():/boot/initrd.tar
    cmdline: mode=stealth net=off
    resolution: 1280x800x32
```

**Test-Configs** (`make_test_limine_conf`, kernel_core): `timeout: 0`, `default_entry` 1 (normal) bzw. 2 (stealth). Vorhandene Test-Tokens in einer Basis-`cmdline` werden entfernt, dann wird angehängt:
- Lauf A (normal und stealth): ` selftest=1 nettest=<echo_port> aitest=1 testunlock=1 persist=1 poweroff=1`
- Lauf B (nur Eintrag 1 genutzt): ` selftest=1 nettest=<echo_port> testunlock=1 persist=2 poweroff=1 ip=10.0.2.16/24,10.0.2.2,10.0.2.3`

**Release-Config:** §2.9 Schritt 4.

### 3.3 Kernel-Cmdline

| Token | Gültig | Bedeutung |
|---|---|---|
| `mode=normal` / `mode=stealth` | immer | Boot-Modus, Standard `normal` |
| `net=off` | immer | Kill-Switch ab Boot |
| **`ip=<a.b.c.d>/<p>[,<gw>[,<dns>]]`** | immer | **neu:** statische IPv4-Konfiguration ab Boot (Quelle `CMDLINE`, hat Vorrang vor `sandbox.db`). Ungültig → Warnung `TTOS_NET_STATIC invalid`, DHCP. |
| **`nic=e1000` / `nic=virtio`** | immer | **neu:** bevorzugter NIC-Treiber. Ohne Token: E1000 zuerst, dann VirtIO-Net. Fehlt der bevorzugte, wird der andere genommen. |
| `selftest=1` | **nur Dev** | startet `/bin/selftest.elf` |
| `nettest=<port>`, `aitest=1` | nur Dev, nur mit `selftest=1` | wie Rev 6 |
| **`testunlock=1`** | nur Dev, nur mit `selftest=1` | **neu:** Schritt 8d: ist TTFS gesperrt, `Vfs::unlock("ttos")` |
| **`persist=1` / `persist=2`** | nur Dev, nur mit `selftest=1` | **neu:** Persistenz-Testphase (§3.6). Wird als Argument an den Selftest weitergereicht. |
| **`poweroff=1`** | nur Dev, nur mit `selftest=1` | **neu:** nach dem Ende des Selftests ausschalten (§3.6) |

Unbekannte oder ungültige Tokens werden ignoriert. **Release-Kernel (`TTOS_RELEASE=1`):** Die mit „nur Dev“ markierten Tokens werden ignoriert. Für jedes vorhandene Token loggt der Kernel einmal `TTOS_TESTTOKEN ignored=<name>` (Warnung).

### 3.4 Boot-Reihenfolge in `kmain` (normativ)

| # | Schritt | Marker (Serial, Teilstring) |
|---|---|---|
| 1 | `Serial::init` (COM1), **`TTOS_BUILD kind=<dev\|release> version=1.0.0 spec=7`**, Limine-Revision, Cmdline parsen. Die Boot-Zeile nennt „TTOS 1.0“ (nicht mehr „M5a“). | `TTOS_BUILD kind=` |
| 2 | `Gdt::init`, `Idt::init` | – |
| 3 | `Pmm::init`, `Vmm::init` (NX, SMEP, **SMAP**), `Heap::init` + Prüfung, `arch_enable_sse()`, dann **`TTOS_CPU nx=<0\|1> smep=<0\|1> smap=<0\|1>`** | `TTOS_CPU ` |
| 4 | `Rtc::init` | – |
| 5 | `Initrd::init(module)` | `TTOS_INITRD_OK files=<n>` |
| 6 | `Ata::init(stealth)`, `Vfs::init(stealth)` | `TTOS_TTFS_OK mode=… disk=… unlocked=…` |
| 7 | `ttsb_init()` | `TTOS_SANDBOX_OK` |
| 7b | `ttcrypto_selftest()` | `TTOS_CRYPTO_OK sha256=ok blake3=ok chacha20=ok` |
| 8 | `Framebuffer::init`, `Timer::init` (inkl. TSC-Kalibrierung, §6.11), `Keyboard::init`, `Cursor::init` | – |
| **8a** | **`Acpi::init(rsdp)`** (§5.12) | **`TTOS_ACPI_OK …`** oder `TTOS_ACPI_NONE` (Warnung) |
| 8b | `Pci::init()`, **`Nic::init(pref)`** (§5.10), `ttnet_init(Nic::present(), mac, net_off)`. Mit `ip=`: `ttnet_set_ipcfg(&cfg)` mit `source = CMDLINE`. | `TTOS_NET_OK nic=<e1000\|virtio> mac=<mac> irq=<n\|none>` oder `TTOS_NET_NONE`; ggf. `TTOS_NET_STATIC …` |
| 8c | `Serial::init_com2()`, `ttai_init(present)` | `TTOS_COM2_OK` / `TTOS_COM2_NONE` |
| **8d** | **Dev + `selftest=1` + `testunlock=1` + TTFS gesperrt: `Vfs::unlock("ttos")`.** Danach immer **`Sbdb::boot_init()`** (lädt, falls TTFS entsperrt ist). | `TTOS_TTFS_UNLOCK ok source=test` bzw. `… fail source=test`; `TTOS_SBDB_LOAD …` |
| **8e** | **Dev + `selftest=1` + `persist=2`: `Sbdb::boot_selftest(2)`** | `TTOS_VAULT_TEST phase=2 ok` |
| 9 | `proc::init()` | `TTOS_FPU_OK mode=fxsave`, `TTOS_SCHED_OK` |
| 10 | `Compositor::init(stealth, heap_ok)` | `TTOS_WM_OK windows=16 apps=7` |
| 11 | `Idt::enable_interrupts()` | `TTOS_BOOT_OK` |
| 12 | Dev + `selftest=1`: `proc::boot_selftest(args)`. `args` = die vorhandenen Tokens `nettest=<port>`, `aitest=1`, `persist=<n>` in dieser Reihenfolge, durch Leerzeichen getrennt, oder `nullptr`. | `TTOS_PROC_SPAWN pid=1 name=selftest`, danach `TTOS_USER_OK` |
| 13 | Hauptschleife (§3.5) | `TTOS_DESKTOP_READY` (erster vollständiger Frame, §6.11) |

### 3.5 Hauptschleife von pid 0

1. `Cursor::poll_and_update()`
2. Alle `Keyboard::poll_event` an `Compositor::handle_key_event`
3. `ttnet_poll()`
4. `ttai_poll()`
5. `Compositor::tick_and_render()`
6. **`Sbdb::flush_if_dirty(now_ms)`** (neu)
7. **Selftest-Ende prüfen** (neu, §3.6)
8. **`power::poll()`** (neu, kehrt nicht zurück, wenn ein Shutdown ausgeführt wird)
9. `proc::idle()` (einziger Safe-Point, §4.3)

### 3.6 Ablauf am Ende des Selftests (neu, normativ, Owner kernel_core)

Nur im Dev-Kernel mit `selftest=1`. In jeder Runde der Hauptschleife:

1. `proc::selftest_finished(&code)` liefert genau einmal `true`, nachdem `TTOS_USER_OK` bzw. `TTOS_USER_FAIL` geloggt und der Prozess abgeräumt wurde.
2. Dann, unabhängig von `code`:
   - mit `persist=1`: `Sbdb::boot_selftest(1)` (Seed von `sandbox.db` und Tresor-Test Phase 1, §8.9)
   - mit `poweroff=1`: `power::request(Action::POWEROFF, Reason::SELFTEST)`

Lauf A seedet also **nach** dem Selftest. So beeinflussen die gespeicherten Rechte (insbesondere die dauerhafte Ablehnung von `fs_write` für `selftest`) Lauf A nicht.

---

## 4. CPU, Interrupts, Ausführungsmodell, Syscall-ABI

### 4.1 GDT/TSS

unverändert (Rev 6 §4.1).

### 4.2 IDT & ISR-Stub-Vertrag (Owner sched_abi)

Wie Rev 6 §4.2. **Neu (normativ):**
- `isr_common_stub` löscht direkt nach dem Sichern der Register und vor `cld` das AC-Flag: `pushfq` / `pop rax` / `btr rax, 18` / `push rax` / `popfq`. Das gesicherte RFLAGS im Frame bleibt unverändert, `iretq` stellt den Zustand von Ring 3 wieder her. Damit kann Ring 3 kein gesetztes AC (SMAP-Ausnahme) in den Kernel tragen.
- Zusätzliche IRQ-Nutzer: VirtIO-Net (Leitung aus PCI-Config `0x3C`) und ACPI-SCI (Leitung aus `FADT.SCI_INT`, bei QEMU `pc` IRQ 9, pegelgesteuert). Beide registrieren sich über `Idt::register_irq_handler` (demaskiert, Rev 6 §4.2).

### 4.3 Ausführungsmodell (normativ, zitiert von `proc.hpp` und `kernel_rust.h`)

E1–E13 wie Rev 6 §4.3. Geändert bzw. neu:

- **E10 IRQ-Kontext:** neue Handler VirtIO-Net (liest das ISR-Statusregister = Quittung, zählt) und ACPI-SCI (liest `PM1a_STS`, bei gesetztem `PWRBTN_STS` (Bit 8) schreibt er 1 auf dieses Bit zurück und setzt ein Flag `button_latched`). Weiterhin keine Aufrufe von `proc`, `Wm`, `Vfs`, Rust, `kmalloc`.
- **E14 Shutdown (neu):**
  1. Ein Shutdown oder Neustart läuft **ausschließlich** in pid 0 innerhalb von `power::poll()` (Hauptschleife §3.5 Schritt 8), nie in einem IRQ, Syscall oder App-Callback. Apps, Menüs und der SCI-Handler setzen nur eine Anforderung bzw. ein Flag.
  2. Ablauf nach §5.12. Ab dem Schritt `cli` gibt es keine Interrupts, keinen Scheduler und keine Aufrufe von `proc::idle()` mehr.
  3. Nach `proc::shutdown_all()` liefert `proc::spawn` `TTOS_ERR_PERM`. Nach `ttos_rust_wipe()` ruft niemand mehr eine Rust-Funktion auf.
- **E15 SMAP (neu):**
  1. Ist SMAP verfügbar (`CPUID.(EAX=7,ECX=0):EBX[20]`), setzt `Vmm::init` `CR4.SMAP` (Bit 21). `Vmm::smap_enabled()` meldet den Zustand.
  2. Der Kernel greift auf **virtuelle User-Adressen** nur innerhalb eines Fensters `arch_user_access_begin()` … `arch_user_access_end()` zu. Diese Fenster gibt es nur in `kernel/syscall/usercopy.cpp` (sched_abi). Sie laufen vollständig mit IF=0 und enthalten keine Aufrufe außer `memcpy`-artigen Kopierschleifen.
  3. Zugriffe über HHDM-Aliase physischer Frames (ELF-Laden, Argument-Stack, Surfaces, FPU-Seiten) sind keine User-Zugriffe und brauchen kein Fenster.
  4. Ein SMAP-Verstoß ist ein #PF aus Ring 0 und endet als `TTOS_PANIC` (gewollt: Er zeigt einen Kernel-Fehler an).

### 4.4 Syscall-ABI (Grenze Kernel ↔ Ring 3, `abi/syscall.h` FROZEN, **erweitert in M7a**)

Konvention, Legende, Nr. 0–27 und 29–44, FD-Regeln: unverändert (Rev 6 §4.4). **Neu belegt:**

| Nr | Syscall | Cap | Blockiert | Ergebnis / Fehler (Kurzform) |
|---|---|---|---|---|
| 28 | `CLIPBOARD(op, buf, len)` | Fokus-Regel, sonst CLIPBOARD (§4.7) | Prompt | `GET` → Gesamtgröße, `SET`/`CLEAR` → 0. `INVAL`, `TOOBIG`, `PERM` |

`TTOS_SYS_COUNT` bleibt 45. Nr. ≥ 45 → `NOSYS` (Belegung ab M7b, §13.7).

### 4.5 Grenze Kernel ↔ User: Speicherzugriffe

Wie Rev 6 §4.5 (→ Rev 5 §4.5). Zusätzlich normativ:
- Jeder Zugriff über eine User-VA geschieht in `usercopy.cpp` zwischen `arch_user_access_begin()` und `arch_user_access_end()` (E15). Die beiden Funktionen liegen in `boot.asm` (kernel_core) und sind in `kernel/arch/x86_64/io.hpp` als `extern "C" void arch_user_access_begin(void); extern "C" void arch_user_access_end(void);` deklariert. Umsetzung: `pushfq; pop rax; bts rax, 18; push rax; popfq; ret` bzw. mit `btr`. Das funktioniert auch auf CPUs ohne SMAP (AC hat in Ring 0 keine Alignment-Wirkung).
- Clipboard-Daten (bis 16 KiB) kopiert die Syscall-Schicht über einen `kmalloc`-Puffer (Stack-Budget 2 KiB), der danach genullt wird.

### 4.6 Netz-Syscalls: Semantik

unverändert (Rev 6 §4.6).

### 4.7 `CLIPBOARD`: Semantik (neu, normativ, Owner sched_abi; Ablage wm)

`int64 CLIPBOARD(uint32 op, void* buf, size_t len)`:

1. `op` ∉ {`TTOS_CLIP_GET`, `TTOS_CLIP_SET`, `TTOS_CLIP_CLEAR`} → `INVAL`.
2. **Zugriffsregel:** Ist `pid == Wm::focused_pid()` → erlaubt ohne weitere Prüfung. Sonst Capability `TTOS_CAP_CLIPBOARD` über den Prompt-Fluss §9.4 (ASK, dauerhaft speicherbar).
3. **`GET`:** `buf`/`len` nach §4.5 prüfen (`len = 0` → jeder Zeiger erlaubt). Kopiert `min(len, size)` Byte (kein NUL) und liefert `size` (die volle Länge, 0 = leer).
4. **`SET`:** `len > TTOS_CLIP_MAX` (16384) → `TOOBIG`. Daten kopieren, dann `Wm::clipboard_set(data, len, pid)`. Ungültiges UTF-8 oder ein NUL-Byte → `INVAL` (Inhalt bleibt unverändert). `len = 0` leert die Ablage. Rückgabe 0.
5. **`CLEAR`:** `Wm::clipboard_clear()` (nullt), Rückgabe 0.
6. Inhalte werden nie geloggt.

`Wm::focused_pid()` (§6.9): Besitzer des fokussierten User-Fensters. Ist ein Built-in-Fenster fokussiert, dessen `App::foreground_pid()` (TT-Term: der laufende Vordergrund-Konsolenprozess, sonst 0). Ohne Fokus 0. Ein Prozess, dessen Konsole im fokussierten Terminal läuft, darf also ohne Popup kopieren und einfügen.

---

## 5. Speicher, Initrd, VFS, TTFS, Treiber

### 5.1 Speicher & Adressräume (`address_space.hpp` FROZEN, Owner kernel_core)

Wie Rev 6 §5.1. Neu (kernel_core, interne Header, Verträge hier):
- `Vmm::smap_enabled()`, `Vmm::smep_enabled()`, `Vmm::nx_enabled()` für die Zeile `TTOS_CPU`.
- **Wipe-Funktionen** für den Shutdown (§5.12):
  - `Pmm::wipe_free() → uint64_t`: nullt jeden im Bitmap freien Frame über HHDM (`rep stosq`) und liefert die Anzahl. Frames, die nicht vom Typ `USABLE` sind (insbesondere `BOOTLOADER_RECLAIMABLE` mit Boot-Stack und Limine-Page-Tables, Kernel, Module, ACPI), sind nie frei und werden nicht berührt.
  - `Heap::wipe_free() → size_t`: nullt die Nutzdaten aller freien Heap-Blöcke und liefert die Bytes.
  - `Ata::wipe()`: nullt die RAM-Kopie des Block-Geräts (im Normalmodus bleibt die Disk unverändert).
  - `Serial::wipe_com2()`: nullt die COM2-Ringe.

### 5.2 Initrd, 5.3 Pfade, 5.6 Tastatur, 5.7 RTC/Timer/ATA

unverändert (Rev 6 → Rev 5 §5.2, §5.3, §5.6, §5.7). Timer zusätzlich `Timer::uptime_us()` (§6.11).

### 5.4 VFS-Pfad-API (`vfs.hpp` FROZEN, Owner rust_drivers)

Wie Rev 6 §5.4. Neu:
- **17. `unlock(pw)`:** bei Erfolg zusätzlich `Sbdb::on_unlock()` (lädt `sandbox.db` einmal pro Boot, sobald `Sbdb::boot_init()` gelaufen ist).
- **18. `lock()`:** sperrt auch den Tresor (der Tresor-Schlüssel wird genullt).
- **19. Tresor-Methoden** `vault_state`, `vault_setup`, `vault_unlock`, `vault_lock`, `vault_change_password` reichen an `ttfs_rust_vault_*` durch (§5.11, §10.9).
- **20. Pfade unter `/home/vault`:** Ist der Tresor `LOCKED`, liefern `read_all`, `write_all`, `append`, `copy` (als Quelle oder Ziel) für Dateien darin `LOCKED`. `stat`, `list`, `mkdir`, `remove`, `rename` innerhalb des Tresors funktionieren weiter.
- `strerror`: unverändert (keine neuen Codes).

### 5.5 TTFS v2

unverändert (Rev 6 → Rev 5 §5.5), außer: **Block 6** heißt jetzt „Tresor-Kopf“ (§5.11) statt „Journal (reserviert)“. Er bleibt wie jeder Block mit dem VMK verschlüsselt.

### 5.8 PCI & E1000 (Owner kernel_core)

Wie Rev 6 §5.8, mit dieser Änderung: Die Section-B-Funktionen `c_net_*` stehen nicht mehr in `e1000.cpp`, sondern in `kernel/drivers/nic.cpp` (§5.10). `E1000` stellt dafür interne Methoden bereit (`rx`, `tx`, `link_up`, `mac`, `shutdown`). Das Verhalten der Funktionen bleibt Byte für Byte gleich. Der Marker bleibt `TTOS_NET_OK nic=e1000 mac=… irq=…`. `E1000::shutdown()`: `RCTL = 0`, `TCTL = 0`, `IMC = 0xFFFFFFFF`, Ringe und Puffer nullen.

### 5.9 COM2-UART

unverändert (Rev 6 §5.9), zusätzlich `Serial::wipe_com2()` (§5.1).

### 5.10 VirtIO-Net & NIC-Dispatch (neu, normativ, Owner kernel_core)

**Dateien:** `kernel/drivers/virtio_net.{hpp,cpp}`, `kernel/drivers/nic.{hpp,cpp}` (intern, nicht FROZEN).

**NIC-Dispatch (`nic.cpp`):**
- `Nic::init(pref)`: `pref` aus `nic=` (auto, e1000, virtio). Auto: `E1000::init()`, bei Misserfolg `VirtioNet::init()`. Mit Präferenz zuerst diese, dann die andere. Es ist höchstens ein Treiber aktiv. Kein Gerät → `TTOS_NET_NONE`.
- Definiert **alle** Section-B-Funktionen `c_net_present`, `c_net_link_up`, `c_net_rx`, `c_net_tx` (Semantik Rev 6 §5.8) und neu `c_net_driver` (§8.8) und leitet sie an den aktiven Treiber weiter.
- `Nic::present()`, `Nic::mac(uint8_t out[6])`, `Nic::shutdown()`.

**VirtIO-Net (Legacy-Schnittstelle, virtio 0.9.5):**
1. PCI-Treffer: Vendor `0x1AF4`, Device `0x1000`, Subsystem-ID 1 (Netzwerk). Erster Treffer gewinnt.
2. PCI-Command: I/O Space (Bit 0) und Bus Master (Bit 2) setzen, INTx-Disable (Bit 10) löschen. BAR0 muss ein I/O-BAR sein (sonst Gerät überspringen).
3. Register (I/O, relativ zu BAR0): `0x00` Device Features (32), `0x04` Guest Features (32), `0x08` Queue PFN (32), `0x0C` Queue Size (16), `0x0E` Queue Select (16), `0x10` Queue Notify (16), `0x12` Device Status (8), `0x13` ISR Status (8, Lesen quittiert), ab `0x14` Gerätekonfiguration (MAC 6 Byte, Status 16 Bit).
4. Init: Status 0 (Reset), dann `ACKNOWLEDGE` (1), `DRIVER` (2). Features lesen. Guest Features = `MAC` (Bit 5) und, falls angeboten, `STATUS` (Bit 16). Ohne `MAC` → Gerät ablehnen (`FAILED` = 128, `TTOS_NET_NONE`). Kein `MRG_RXBUF`, keine Offloads.
5. Queues 0 (RX) und 1 (TX): auswählen, Größe `N` lesen (`N` = 0 oder > 1024 → ablehnen). Ring-Speicher nach dem Legacy-Layout (Deskriptoren `16·N`, Avail `6 + 2·N`, auf 4096 aufrunden, Used `6 + 8·N`) physisch zusammenhängend und genullt aus dem PMM (`Pmm::alloc_pages`), PFN schreiben.
6. RX: 64 Puffer zu je 2048 Byte (`min(64, N)`), Deskriptor-Flag `WRITE`, alle in den Avail-Ring, Notify Queue 0. TX: 32 Puffer zu je 2048 Byte (`min(32, N)`).
7. Jeder Frame hat den 10-Byte-Legacy-Header `virtio_net_hdr` (beim Senden genullt, beim Empfang ignoriert).
8. `DRIVER_OK` (4) setzen. IRQ aus Config `0x3C`. Liegt er in 1–15: `Idt::register_irq_handler`. Sonst reines Polling (`irq=none`).
9. Log: `TTOS_NET_OK nic=virtio mac=52:54:00:12:34:57 irq=11` (MAC aus der Gerätekonfiguration, Kleinbuchstaben).
- **RX (`rx`):** Used-Index ≠ letzter gesehener Index → Eintrag holen, Länge minus 10 = Frame. Länge < 24 oder > 10 + 1514 → verwerfen. Frame größer als `cap` → verwerfen, `TOOBIG`. Sonst kopieren. Den Puffer sofort wieder in den Avail-Ring stellen, Notify Queue 0 höchstens einmal pro `rx`-Aufruf mit neuen Puffern.
- **TX (`tx`):** `len` außerhalb 14–1514 → `INVAL`. Erledigte TX-Puffer über den Used-Ring zurückholen. Kein freier Puffer → `AGAIN`. Header + Frame kopieren, Deskriptor in den Avail-Ring, Notify Queue 1.
- **Speicherordnung:** x86 TSO, Compiler-Barrieren (`asm volatile("" ::: "memory")`) vor dem Index-Update und vor Notify.
- **`link_up`:** mit `STATUS`-Feature Bit 0 des Statusfelds, sonst `true`.
- **`shutdown`:** Device Status 0 (Reset), Ringe und Puffer nullen.
- DMA-Puffer stammen aus dem PMM, Zugriff über HHDM, kein Puffer wird an Ring 3 gemappt (Rev 6 §9.5).

### 5.11 TTFS-Tresor `/home/vault` (neu, normativ, Owner rust_drivers)

**Tresor-Kopf (Block 6, Klartext nach dem Entschlüsseln mit dem VMK):**

| Offset | Größe | Feld |
|---|---|---|
| 0 | 8 | Magic `TTVAULT1` |
| 8 | 4 | Version = 1 (u32 LE) |
| 12 | 4 | `kdf_iterations` = 20000 (u32 LE) |
| 16 | 16 | `salt` (zufällig) |
| 32 | 12 | `wrap_nonce` (zufällig, neu bei jedem Wrap) |
| 44 | 32 | `wrapped_key` (ChaCha20-Poly1305-Chiffrat des 32-Byte-Tresor-Schlüssels) |
| 76 | 16 | `wrap_tag` |
| 92 | … | Nullen |

- Block 6 ganz aus Nullen → **kein Tresor eingerichtet** (`TTFS_VAULT_NONE`). Das gilt für alle bestehenden v2-Volumes.
- `KEK_v = PBKDF2-HMAC-SHA256(passwort, salt, kdf_iterations)`, AAD des Wraps = die 8 Byte `TTVAULT1`.
- Andere Magic oder Version, oder `kdf_iterations` außerhalb 1000–1 000 000 → Tresor gilt als beschädigt: `vault_state` = `LOCKED`, `vault_unlock` → `TTOS_ERR_IO`.

**Versiegelte Dateien:** Jede Datei mit `TTOS_PERM_VAULT_ENC` wird bei eingerichtetem Tresor versiegelt gespeichert:

| Offset | Größe | Feld |
|---|---|---|
| 0 | 4 | Magic `TTVS` |
| 4 | 1 | Version = 1 |
| 5 | 3 | Nullen |
| 8 | 12 | Nonce (zufällig pro Schreibvorgang) |
| 20 | n | ChaCha20-Poly1305-Chiffrat |
| 20+n | 16 | Tag |

AAD = `inode_id` (u64 LE). Kopf und Tag zusammen kosten 36 Byte, Klartext also höchstens `TTOS_FILE_MAX − 36` = 49116 Byte (sonst `TOOBIG`). Ein Umbenennen behält die Inode, Kopieren versiegelt neu.

**Zustände und Funktionen** (`ttfs_rust_vault_*`, §8.8):

| Funktion | Verhalten |
|---|---|
| `vault_state` | Volume gesperrt → `TTOS_ERR_LOCKED`. Sonst `NONE`, `LOCKED` oder `UNLOCKED`. Prüft vorher das Auto-Lock (unten). |
| `vault_setup(pw)` | Nur bei `NONE` (sonst `EXIST`), Volume entsperrt (sonst `LOCKED`), Passwortlänge 4–128 (sonst `INVAL`). Erzeugt Schlüssel und Salt (`ttcrypto_random` intern), schreibt Block 6, **versiegelt alle bestehenden `VAULT_ENC`-Dateien**, Zustand `UNLOCKED`. Log `TTOS_VAULT setup`. |
| `vault_unlock(pw)` | `NONE` → `NOENT`. Bereits `UNLOCKED` → 0. Falsches Passwort (AEAD-Fehler) → `PERM`. Log `TTOS_VAULT unlock=ok` bzw. `unlock=fail`. |
| `vault_lock` | Schlüssel volatil nullen + `SeqCst`-Fence, Zustand `LOCKED` (bei `NONE` ohne Wirkung). Log `TTOS_VAULT lock`. |
| `vault_change_password(alt, neu)` | Tresor eingerichtet, Volume entsperrt. Altes Passwort prüfen (`PERM`), neues 4–128 Byte (`INVAL`). Neuer Salt und neue Nonce, Block 6 neu schreiben. Der Tresor-Schlüssel und die Dateien bleiben. |

- **Lesen und Schreiben** von `VAULT_ENC`-Dateien: `NONE` → unversiegelt wie bisher. `LOCKED` → `TTOS_ERR_LOCKED`. `UNLOCKED` → Lesen entsiegelt (Inhalt ohne `TTVS`-Magic gilt als Altbestand und wird unverändert geliefert, beim nächsten Schreiben versiegelt). AEAD-Fehler → `IO`. Schreiben versiegelt immer.
- **`stat`/`list`:** Bei `UNLOCKED` meldet `stat` die Klartextgröße, sonst die gespeicherte Größe.
- **`unlink`:** auch bei `LOCKED` erlaubt (Blöcke werden wie immer genullt).
- **Auto-Lock:** Liegt der letzte Tresor-Zugriff (lesen, schreiben, entsperren) mehr als 600 000 ms zurück, sperrt die nächste Tresor-Funktion bzw. der nächste Zugriff zuerst (`TTOS_VAULT autolock`).
- `ttfs_rust_lock` sperrt immer auch den Tresor. `ttfs_rust_change_password` (Volume) lässt den Tresor unberührt.
- Stealth-Modus: gleiches Verhalten im RAM-Volume (Passwort gilt nur für die Sitzung).
- **Ring 3:** Zugriff unter `/home/vault` braucht weiterhin die Cap `vault` (ASK, nie dauerhaft) **und** einen entsperrten Tresor, sonst `LOCKED` (errno `EACCES`). Entsperrt wird nur über TT-Files oder TT-Settings (§7.16, §7.17).

### 5.12 ACPI & Power (neu, normativ, Owner kernel_core)

**Dateien:** `kernel/drivers/acpi.{hpp,cpp}` (intern), `kernel/power/power.hpp` (**FROZEN**, Inhalt §10.9), `kernel/power/power.cpp`.

**`Acpi::init(rsdp)` (Boot-Schritt 8a):**
1. RSDP prüfen (Signatur `RSD PTR `, Prüfsumme der ersten 20 Byte, ab Revision 2 die erweiterte Prüfsumme). Revision ≥ 2 und `XsdtAddress ≠ 0` → XSDT (64-Bit-Einträge), sonst RSDT (32-Bit).
2. Tabellen über HHDM lesen. Ist eine Seite nicht im HHDM gemappt, über `Vmm::map_mmio`. Jede Tabelle: `length ≥ 36`, `length ≤ 1 MiB`, Prüfsumme 0. Ungültige Tabellen werden übersprungen.
3. **FADT** (`FACP`) suchen. Benutzte Felder (Offsets ab Tabellenanfang): `DSDT` 40 (u32), `SCI_INT` 46 (u16), `SMI_CMD` 48 (u32), `ACPI_ENABLE` 52 (u8), `PM1a_EVT_BLK` 56, `PM1b_EVT_BLK` 60, `PM1a_CNT_BLK` 64, `PM1b_CNT_BLK` 68 (je u32, I/O-Ports), `PM1_EVT_LEN` 88 (u8), `Flags` 112 (u32), `RESET_REG` 116 (GAS, 12 Byte), `RESET_VALUE` 128 (u8), `X_DSDT` 140 (u64). Felder jenseits von `length` gelten als 0. `X_DSDT ≠ 0` hat Vorrang vor `DSDT`.
4. **`_S5_`** im DSDT-Körper (ab Byte 36) suchen: Byte-Folge `_S5_` mit `0x08` (NameOp) direkt davor (optional `0x5C` dazwischen), danach `0x12` (PackageOp), PkgLength (1–4 Byte nach ACPI-Kodierung), NumElements, dann zwei Elemente: `0x0A <byte>` (BytePrefix) oder `0x00` (Zero) oder `0x01` (One) → `SLP_TYPa`, `SLP_TYPb`. Alles mit Grenzprüfung. Nicht gefunden → `SLP_TYPa = SLP_TYPb = 0` (QEMU-Standard), im Log `s5=0(default)`.
5. **ACPI-Modus:** Ist `SCI_EN` (Bit 0 von `PM1a_CNT`) gelöscht und sind `SMI_CMD` und `ACPI_ENABLE` ≠ 0: `outb(SMI_CMD, ACPI_ENABLE)`, dann bis 300 ms (`io_wait`-Schleife, IF = 0) auf `SCI_EN` warten.
6. **Power-Button:** `PM1a_STS` (16 Bit an `PM1a_EVT_BLK`) komplett mit 1 beschreiben (löschen), dann in `PM1a_EN` (an `PM1a_EVT_BLK + PM1_EVT_LEN/2`) nur `PWRBTN_EN` (Bit 8) setzen. SCI-Handler über `Idt::register_irq_handler(SCI_INT, …)` (E10).
7. Log: `TTOS_ACPI_OK rev=<rsdp-rev> sci=<n> pm1a_cnt=0x<hex> s5=<typ> reset=<0|1>` (`reset=1`, wenn `Flags` Bit 10 gesetzt und `RESET_REG` im I/O- oder Speicherraum liegt). Ohne RSDP, FADT oder `PM1a_CNT_BLK` → `TTOS_ACPI_NONE` (Warnung). Power-Off nutzt dann nur die Fallbacks.

**`power::poll()`** (pid 0, §3.5 Schritt 8): Ist `button_latched` gesetzt → `request(POWEROFF, BUTTON)`. Ist eine Anforderung offen → Ablauf ausführen (kehrt nicht zurück).

**Shutdown-Ablauf (normativ, Reihenfolge verbindlich, E14):**

| # | Schritt | Owner der Funktion |
|---|---|---|
| 1 | Log `TTOS_SHUTDOWN action=<poweroff\|reboot> reason=<user\|button\|selftest> mode=<normal\|stealth>` | kernel_core |
| 2 | `Wm::shutdown_begin(reboot)`: Shutdown-Bildschirm, alle Built-in-Apps ohne Rückfrage abbauen, Zwischenablage nullen, Log `TTOS_WM_PERF …` | wm |
| 3 | `proc::shutdown_all()` | sched_abi |
| 4 | `ttnet_set_killswitch(true, 0)`, `Nic::shutdown()` | rust_drivers / kernel_core |
| 5 | `Sbdb::flush()` (nur wenn TTFS entsperrt und Daten geändert), dann `Vfs::lock()` | rust_drivers |
| 6 | `cli` | kernel_core |
| 7 | `ttos_rust_wipe()` (§8.11) | rust_drivers |
| 8 | `Ata::wipe()`, `Heap::wipe_free()`, `Pmm::wipe_free()`, `Serial::wipe_com2()` | kernel_core |
| 9 | `Wm::shutdown_final()`: Back-Buffer und Framebuffer nullen (schwarz) | wm |
| 10 | Log `TTOS_ZERO_TRACE ok free_frames=<n> heap_free=<bytes> ramdisk=<0\|1>` (`ramdisk=1` im Stealth-Modus) | kernel_core |
| 11 | Power-Off bzw. Reset (unten) | kernel_core |

**Power-Off:** Log `TTOS_POWEROFF method=acpi slp_typ=<a>`, dann `outw(PM1a_CNT, (SLP_TYPa << 10) | (1 << 13))` (und für PM1b mit `SLP_TYPb`, falls vorhanden). 200 ms warten (`io_wait`). Läuft der Rechner noch: Log `TTOS_POWEROFF method=fallback`, `outw(0x604, 0x2000)`, `outw(0xB004, 0x2000)`, 200 ms warten. Dann Log `TTOS_POWEROFF_FAIL` und Endlosschleife `hlt` (IF = 0). Ohne ACPI direkt die Fallbacks.

**Reset:** in dieser Reihenfolge, jeweils mit Log vorher und 100 ms Wartezeit: `TTOS_REBOOT method=acpi` (`RESET_REG` mit `RESET_VALUE`, wenn `reset=1`), `TTOS_REBOOT method=cf9` (`outb(0xCF9, 0x06)`), `TTOS_REBOOT method=kbc` (`outb(0x64, 0xFE)`), `TTOS_REBOOT method=triple` (Null-IDT laden, `int3`).

**`power::request(action, reason)`:** speichert die erste Anforderung, spätere Anforderungen werden ignoriert. Aufrufer: Power-Dialog (wm), TT-Settings und TT-Term (shell_ui), `power::poll` (Button), `kmain` (§3.6). Ring 3 kann den Rechner in M7a nicht ausschalten (kein Syscall).

---

## 6. Window-Server & TT-UI (Owner wm)

### 6.1 Komponenten, 6.2 Fenstermodell, 6.5 User-Fenster

unverändert (Rev 6 → Rev 5 §6.1, §6.2, §6.5).

### 6.3 Rendering

Wie Rev 5 §6.3, präzisiert durch §6.11.

### 6.4 Globale Shortcuts & Eingabe-Routing (normativ)

Tabelle und Priorität wie Rev 6 §6.4. **Neu (keine globalen Shortcuts, sondern Widget-Verhalten):**
- In `LineEdit` und `TextBuffer` (alle Built-in-Apps) gelten Ctrl+C, Ctrl+X, Ctrl+V nach §6.9.
- TT-Term fängt Ctrl+C (Abbruch) vorher ab. Dort gelten **Ctrl+Shift+C** (aktuelle Eingabezeile kopieren) und **Ctrl+Shift+V** (erste Zeile der Ablage einfügen).
- Im Power-Dialog: `Esc` = Abbrechen, `Enter` = Bestätigen. Der Power-Dialog hat dieselbe Priorität wie das Systemmenü.

### 6.6 Berechtigungs-Popups

Wie Rev 5 §6.6, geändert:

```text
<name> (PID <n>) moechte:
<ttsb_cap_describe(cap)>
[nur bei Cap vault und Tresor nicht UNLOCKED: "Tresor ist gesperrt - zuerst in TT-Files entsperren"]
Berechtigung: <ttsb_cap_keyword(cap)>      Automatisch abgelehnt in <s> s
[ Ablehnen ]  [ Einmal erlauben ]  [ Immer erlauben ]
```

- `[ Immer erlauben ]` erscheint nur, wenn `ttsb_can_persist(pid, cap)` gilt. Sonst zwei Knöpfe `[ Ablehnen ] [ Einmal erlauben ]`.
- Erlauben geht weiterhin nur per Maus, `Esc` lehnt ab, `Enter` wird ignoriert. Zeitlimit 30 s.
- `prompt_state`: 0 offen, 1 einmal erlaubt, 2 abgelehnt (auch bei Timeout oder Prozessende), **3 immer erlaubt**.
- Log: `TTOS_PROMPT pid=<n> cap=<kw> result=<allow|allow_always|deny|timeout>`.

### 6.7 Top-Bar, Dock, Overlays

Wie Rev 6 §6.7. Das `[TT]`-Systemmenü bekommt am Ende (durch einen Trenner abgesetzt) die Einträge:
- `Tresor sperren` (nur sichtbar bei `Vfs::vault_state() == VAULT_UNLOCKED`) → `Vfs::vault_lock()`, Toast `Tresor gesperrt`
- `Neustart...` → `Wm::show_power_dialog(true)`
- `Herunterfahren...` → `Wm::show_power_dialog(false)`

**Power-Dialog** (modal, mittig, wm): Titel `TTOS herunterfahren?` bzw. `TTOS neu starten?`, Text `Nicht gespeicherte Aenderungen gehen verloren.`, im Stealth-Modus zusätzlich `Stealth: Alle Daten im Arbeitsspeicher werden geloescht.`, Knöpfe `[ Abbrechen ]` und `[ Herunterfahren ]` (`DANGER`) bzw. `[ Neu starten ]`. Bestätigen → `power::request(POWEROFF|REBOOT, USER)`.

**Shutdown-Bildschirm** (`Wm::shutdown_begin`): Desktop abgedunkelt, mittiges Panel `TTOS wird heruntergefahren...` bzw. `TTOS startet neu...`, darunter `Speicher wird geloescht (Zero-Trace)`. Der Frame wird sofort gezeichnet (ohne Frame-Pacing).

### 6.8 Netz-Widget & Kill-Switch-Menü

unverändert (Rev 6 §6.8). Zeile 1 des Netz-Menüs nennt den Treiber aus `ttos_net_info_t.nic` (`(e1000)` bzw. `(virtio)`) und bei statischer Konfiguration `Netz: <ip>/<p> (virtio, statisch)`.

### 6.9 Zwischenablage (neu, normativ, Owner wm)

**Ablage (`kernel/gui/clipboard.cpp`):** statischer Puffer `TTOS_CLIP_MAX` (16384) Byte in `.bss`, Länge, Besitzer-pid, Sequenzzähler. Es gibt keine Allokation.
- `Wm::clipboard_set(data, len, owner)`: `len > 16384` → `TOOBIG`. UTF-8-Prüfung (keine Überlangkodierungen, keine Surrogates, keine Codepoints > U+10FFFF) und kein NUL-Byte, sonst `INVAL`. Alter Inhalt wird vor dem Überschreiben genullt. `len = 0` = leeren.
- `Wm::clipboard_get(out, cap)`: kopiert `min(size, cap)`, liefert `size`.
- `Wm::clipboard_clear()`: nullt den ganzen Puffer.
- `Wm::focused_pid()`: Regel §4.7.
- Stealth wie Normal. `shutdown_begin` nullt die Ablage.

**Kernel-Widgets (`ui.cpp`):**
- `LineEdit`: Ctrl+C kopiert den ganzen Text, Ctrl+X kopiert und leert, Ctrl+V fügt die erste Zeile der Ablage an der Cursorposition ein (Bytes < 0x20 und 0x7F entfallen, auf `CAPACITY` gekürzt, nur an Codepoint-Grenzen). Bei `secret() == true` haben Ctrl+C und Ctrl+X keine Wirkung. Alle Passwortfelder (Unlock-Dialog, TTFS- und Tresor-Passwörter in wm und shell_ui) **müssen** `set_secret(true)` setzen.
- `TextBuffer`: Ctrl+C kopiert die aktuelle Zeile einschließlich `\n`, Ctrl+X schneidet sie aus, Ctrl+V fügt die Ablage an der Cursorposition ein (`\r` entfällt). Die Größengrenze gilt (`CAPACITY`).
- Alle drei setzen den Besitzer `0`.

### 6.10 UTF-8-Font (neu, normativ, Owner wm)

- **Glyphen** 8×16 für: U+0020–U+007E (**bitgleich** zum bisherigen Font), U+00A0–U+00FF (Latin-1 Supplement), U+20AC €, U+2013 –, U+2014 —, U+2018 ‘, U+2019 ’, U+201A ‚, U+201C “, U+201D ”, U+201E „, U+2022 •, U+2026 …, U+2190 ←, U+2191 ↑, U+2192 →, U+2193 ↓, U+25B2 ▲, U+25BC ▼, U+2713 ✓, U+2717 ✗, U+FFFD � (Kästchen mit `?`).
- Tabelle sortiert nach Codepoint, Suche binär. Die Daten liegen identisch in `kernel/gui/font.cpp` und `userspace/tt_ui/src/ttui_font.c`.
- **Dekodierung** in `Canvas::text*`, `text_width` und in TT-UI: UTF-8. Jede ungültige Folge zählt als **ein** U+FFFD pro fehlerhaftem Startbyte. Ein Codepoint ohne Glyphe → U+FFFD. Steuerzeichen < 0x20 werden wie bisher behandelt (nicht gezeichnet). Breite = Anzahl Codepoints × 8.
- `text_n(s, n)`: `n` zählt Bytes. Ein am Ende abgeschnittener Codepoint wird nicht gezeichnet.
- `LineEdit` und `TextBuffer` bewegen Cursor, Backspace und Entf über ganze Codepoints. `cursor()`, `line_start`, `line_length` zählen Bytes (immer an Codepoint-Grenzen), `cursor_col()` und `set_cursor_line_col()` zählen Codepoints.
- Fett-Darstellung wie bisher (Doppelanschlag).
- Die **Eingabe** bleibt ASCII (`KeyEvent.ch`). UTF-8-Eingabe folgt in M7b.

### 6.11 60-FPS-Feinschliff & Leistungszähler (neu, normativ, Owner wm)

- **R-FPS1 Frame-Pacing:** `tick_and_render` zeichnet nur, wenn Schaden vorliegt **und** seit dem letzten Frame ≥ 16 ms vergangen sind (Deadline `last + 16`, kein Aufholen). Ohne Schaden wird nichts gezeichnet.
- **R-FPS2 Schadensliste:** bis 32 Rechtecke. Überlappende oder angrenzende werden zusammengefasst. Bei Überlauf das umschließende Rechteck.
- **R-FPS3 Cursor:** Eine Mausbewegung beschädigt nur die alte und die neue Cursor-Box (Save-Under), nicht die Fenster darunter.
- **R-FPS4 Present:** Nur beschädigte Rechtecke werden aus dem Back-Buffer in den Framebuffer kopiert, zeilenweise mit `rep movsq`/`rep movsd` (kein SSE, E12).
- **R-FPS5 Top-Bar:** Die Uhr beschädigt die Top-Bar nur beim Minutenwechsel, das Netz-Widget nur bei geänderten Werten (höchstens 1/s).
- **R-FPS6 Text:** Glyphen-Zeilen über eine Lookup-Tabelle (8 Pixel pro Byte), ohne Division pro Pixel.
- **R-FPS7 Messung:** Renderzeit pro Frame über `Timer::uptime_us()` (kernel_core: TSC, beim `Timer::init` 10 ms gegen den PIT kalibriert. Ohne TSC `uptime_ms()·1000`). `Wm::perf(WmPerf*)` liefert `frames` (seit Boot), `fps` (Frames in der letzten vollen Sekunde), `frame_us_avg` (über die letzten 64 Frames), `frame_us_max` (seit Boot), `idle_ticks` (Ticks ohne Render in der letzten Sekunde).
- **R-FPS8 Marker:** Nach dem ersten vollständigen Frame mit Top-Bar und Dock einmal `TTOS_DESKTOP_READY ms=<uptime>`. In `shutdown_begin` `TTOS_WM_PERF frames=<n> fps=<f> avg_us=<a> max_us=<m>`.
- Ziel (nicht automatisch geprüft): Ein ruhender Desktop rendert 0 Frames pro Sekunde. Ziehen eines Fensters erreicht unter KVM 60 FPS.

---

## 7. Apps, Programme & Runtimes

### 7.1 Registry & Dock-Reihenfolge

unverändert (Rev 6 → Rev 5 §7.1).

### 7.2 Built-in-Apps (Ring 0)

Umfang aus Rev 6 bleibt. **Änderungen in M7a (shell_ui):**

| App | Änderung |
|---|---|
| **TT-Settings** | neu gegliedert nach §7.16 (Sicherheit, TTFS & Tresor, Netzwerk mit statischer IP, System mit Herunterfahren/Neustart) |
| **TT-Sec** | Firewall-Formular: Checkbox `dauerhaft` (setzt `TTNET_FW_F_PERSIST`), Regeltabelle mit Spalte `Dauerhaft` (`ja`/`nein`). Bereich Sandbox: für den ausgewählten Prozess Zeile `Dauerhaft erlaubt: <kw…>  abgelehnt: <kw…>` (aus `ttsb_db_list`, Abgleich über den Pfad) und Knopf `[ Dauerhafte Rechte ]` → TT-Settings, Bereich Sicherheit (shell_ui-interne Warteschlange). |
| **TT-Files** | Tresor-Ansicht nach §7.17. Ctrl+C kopiert den Pfad des ausgewählten Eintrags in die Zwischenablage (Toast `Pfad kopiert`). |
| **TT-Term** | neue Befehle (§7.3), Ctrl+Shift+C/V (§6.4), `foreground_pid()` liefert den laufenden Konsolenprozess |
| **TT-Code** | Zwischenablage über `TextBuffer`/`LineEdit` (automatisch). Statuszeile zählt Spalten in Codepoints. |
| **TT-AI** | Antworten werden als UTF-8 angezeigt (keine Umschreibung mehr, Steuerzeichen außer `\n` entfallen). Enthält die letzte Antwort einen Code-Block: zusätzlich `[ Code kopieren ]` (erster Block in die Ablage, Toast `Code kopiert`). |
| **TT-Monitor** | Zeile `Desktop: <fps> FPS, Frame <avg> ms (max <max> ms)` aus `Wm::perf` (ms mit einer Nachkommastelle). Netzzeile nennt den Treiber. |
| **Spotlight-Launcher** | feste Einträge `Herunterfahren` und `Neustart` (Treffer bei Präfix `herunter`, `shutdown`, `neustart`, `reboot`). Aktivieren → `Wm::show_power_dialog(…)`. |

### 7.3 TT-Shell (in TT-Term)

Wie Rev 6 §7.3. Neue eingebaute Befehle (vor den Ausführungsregeln geprüft):

| Befehl | Verhalten |
|---|---|
| `shutdown` | `power::request(POWEROFF, USER)` ohne Rückfrage (der Nutzer hat es getippt) |
| `reboot` | `power::request(REBOOT, USER)` |
| `clip` | gibt den Inhalt der Zwischenablage aus (UTF-8, `(leer)` wenn leer) |
| `clip <text…>` | setzt die Ablage auf den Rest der Zeile (ohne das Leerzeichen nach `clip`) |
| `clip -c` | leert die Ablage |
| `vault` / `vault lock` | zeigt `Tresor: nicht eingerichtet\|gesperrt\|entsperrt` bzw. sperrt. Entsperren nur in TT-Files/TT-Settings (keine Passworteingabe im Terminal). |
| `netcfg` | zeigt die aktuelle IPv4-Konfiguration (`ttnet_get_ipcfg`) mit Quelle |
| `netcfg dhcp [--save]` | `ttnet_set_ipcfg` mit Modus DHCP (`persist = 1` mit `--save`) |
| `netcfg static <ip>/<p> [gw] [dns] [--save]` | statische Konfiguration. Fehler → `netcfg: <strerror>` |

`help` nennt alle neuen Befehle.

### 7.4 Ring-3-Programme in `/bin`

| Programm | Owner | Manifest-Caps | Verhalten |
|---|---|---|---|
| `selftest` | shell_ui | console gui fs_read fs_write proc sysinfo **clipboard** (weiter ohne `net`) | §11.4, **Prüfungen 1–37** |
| `nettest` | shell_ui | console sysinfo net (unverändert) | + Unterprüfungen `static`, `persist` (§11.4) |
| `python` | sched_abi | console gui fs_read fs_write sysinfo net **clipboard** | + `ttos.clipboard_*`, `tt_ui`-Clipboard (§7.7) |
| `qjs` | sched_abi | console gui fs_read fs_write sysinfo net **clipboard** | + `ttos.clipboard_*`, `tt_ui`-Clipboard (§7.9) |
| übrige | wie Rev 6 | wie Rev 6 | unverändert |

**`userspace/share/` (shell_ui, außer `js/tests/**`):** wie Rev 6, neu:
- `python/examples/clip.py`: ohne Argumente Ausgabe der Ablage, mit Argumenten Setzen (`ttos.clipboard_set(" ".join(sys.argv[1:]))`).
- `js/examples/clip.js`: dasselbe in JS.
- `README.txt`: neue Abschnitte `Herunterfahren & Zero-Trace`, `Dauerhafte Rechte (Immer erlauben, TT-Settings > Sicherheit)`, `Tresor`, `Zwischenablage`, `Statische IP & VirtIO-Net`, `Release-ISO` (Hinweis: Release-ISOs enthalten keine Testprogramme).

### 7.5 Run-Integration

unverändert (Rev 6 → Rev 5 §7.5).

### 7.6 TT-UI (`tt_ui.h` FROZEN, Implementierung wm)

Wie Rev 5 §7.6, geändert bzw. neu (Header §10.9):
- **Text:** UTF-8 wird mit dem Font §6.10 gezeichnet. Die Umschreibung von Umlauten entfällt. Input-Cursor über Codepoints.
- **Input-Tasten:** Ctrl+C (ganzen Text kopieren), Ctrl+X (kopieren, leeren, `on_submit` wird **nicht** ausgelöst), Ctrl+V (erste Zeile an der Cursorposition einfügen, Steuerzeichen entfallen, auf `TTUI_TEXT_MAX` gekürzt an einer Codepoint-Grenze).
- **`ttui_copy(win, id)`**: Label, Button, Input, Checkbox, Textbox → Text in die Ablage (`ttos_clipboard_set`). Progress/Canvas → `INVAL`. Rückgabe 0 oder der Fehler des Syscalls.
- **`ttui_cut(win, id)`**: nur Input → kopieren, dann leeren. Sonst `INVAL`.
- **`ttui_paste(win, id)`**: nur Input → wie Ctrl+V. Rückgabe = eingefügte Bytes (0 bei leerer Ablage).
- **`ttui_clipboard_set(text, len)`**, **`ttui_clipboard_get(buf, cap)`**: dünne Hüllen um libttos. `get` liefert die volle Größe und hängt NUL an, wenn `cap > size`.
- Die Zugriffsregel §4.7 gilt (fokussiertes Fenster → ohne Popup).

### 7.7 MicroPython-Runtime `/bin/python.elf` (Owner sched_abi)

Wie Rev 6 §7.7. Neu:
- `ttos.clipboard_get() -> str` (UTF-8, ungültige Folgen ersetzt), `ttos.clipboard_set(s)` (`str` oder Buffer, sonst `TypeError`), `ttos.clipboard_clear()`. Fehler → `OSError(code, ttos_strerror(code))` (negativer Code).
- `tt_ui.clipboard_get()`, `tt_ui.clipboard_set(s)`, `Widget.copy()`, `Widget.cut()`, `Widget.paste() -> int` (in `port/modtt_ui.c`).
- `ttos.net_info()["dhcp_state"]` kann 3 (statisch) sein, `nic` kann `"virtio"` sein.
- `app.manifest`: `caps=console,gui,fs_read,fs_write,sysinfo,net,clipboard`.

### 7.8 Bekannte Einschränkungen nach M7a (bewusst)

- Wie Rev 6 §7.8, außer: Firewall-Regeln, Netz-Rechte und IP-Konfiguration lassen sich jetzt dauerhaft speichern.
- Dauerhafte Rechte gelten erst nach dem Entsperren von TTFS (vorher nur Sitzungsrechte). Sie gelten für neu gestartete Prozesse.
- Die Zwischenablage kennt nur Text (UTF-8, 16 KiB). Editoren haben keine Textauswahl (Kopieren ganzer Zeilen bzw. Felder).
- Umlaute werden angezeigt, aber nicht über die Tastatur eingegeben (M7b).
- Built-in-Apps laufen weiter in Ring 0 (M7b). Raw-Capture nur in TT-Sec (M7b: `TTOS_CAP_NET_RAW`).
- JS-Sockets bleiben synchron (M7b: Promises).
- Ein vergessenes Tresor-Passwort lässt sich nicht wiederherstellen.

### 7.9 QuickJS-Runtime `/bin/qjs.elf` (Owner sched_abi)

Wie Rev 6 §7.9. Neu:
- `ttos.clipboard_get()`, `ttos.clipboard_set(s)`, `ttos.clipboard_clear()` in `port/mod_ttos.c` (Fehler → `ttos.OSError`).
- `app.manifest`: `caps=console,gui,fs_read,fs_write,sysinfo,net,clipboard`.
- `qjs_port.h` bleibt in M7a **unverändert**.

### 7.10 TypeScript-Subset

unverändert (Rev 6 → Rev 5 §7.10).

### 7.11 JS-`tt_ui`

Wie Rev 5 §7.11. Neu (wm, `port/mod_tt_ui.c`): `tt_ui.clipboard_get() -> string`, `tt_ui.clipboard_set(s)`, `Widget.copy()`, `Widget.cut()`, `Widget.paste() -> number`. Fehler → `ttos.OSError`.

### 7.12 Python-`socket`, 7.13 JS-`socket`, 7.14 TT-Sec, 7.15 TT-AI/Bridge

unverändert (Rev 6 §7.12–§7.15), außer den Änderungen aus §7.2 (TT-Sec-Firewall dauerhaft, TT-AI UTF-8-Anzeige und `[ Code kopieren ]`).

### 7.16 TT-Settings (neu gegliedert, normativ, Owner shell_ui)

Seitenleiste: `Darstellung`, `Tastatur`, `TTFS & Tresor`, `Sicherheit`, `Netzwerk`, `System`, `Ueber`.

| Bereich | Inhalt |
|---|---|
| Darstellung, Tastatur | unverändert |
| **TTFS & Tresor** | bisherige TTFS-Funktionen (Status, Passwort ändern, Sperren). Neu: Zeile `Tresor: nicht eingerichtet\|gesperrt\|entsperrt\|TTFS gesperrt`. `NONE`: Felder `Passwort`, `Wiederholen` (beide `secret`), `[ Tresor einrichten ]` (ungleich → Toast `Passwoerter stimmen nicht ueberein`). `LOCKED`: Feld `Passwort` + `[ Entsperren ]` (falsch → Toast `Falsches Passwort`). `UNLOCKED`: `[ Tresor sperren ]` sowie `Altes Passwort`, `Neues Passwort`, `Wiederholen`, `[ Tresor-Passwort aendern ]`. Fehler über `Vfs::strerror`. Alle Passwortpuffer werden nach Gebrauch genullt. |
| **Sicherheit** | Tabelle aus `ttsb_db_list` (max. 32): `App`, `Pfad`, `Erlaubt` (Keywords), `Abgelehnt` (Keywords), `Geaendert` (Datum `YYYY-MM-DD` aus `updated`, 0 → `-`). Knöpfe `[ Entfernen ]` (`ttsb_db_remove`) und `[ Alle zuruecksetzen ]` (Bestätigung `Alle dauerhaften Rechte loeschen?`, dann `ttsb_db_clear`). Hinweis `Aenderungen gelten fuer neu gestartete Programme.` Zeile `Dauerhafte Firewall-Regeln: <n> (TT-Sec > Firewall)`. Ist TTFS gesperrt: `Dauerhafte Rechte werden nach dem Entsperren geladen.` |
| **Netzwerk** | bisherige Anzeige (MAC, IP, Gateway, DNS, Zähler, Kill-Switch, KI-Bridge) plus `Treiber: <nic>` und `Quelle: DHCP\|statisch\|statisch (Kernel-Cmdline)\|statisch (gespeichert)`. Formular: Modus `DHCP`/`Statisch`, `IP/Prefix` (`a.b.c.d/p`), `Gateway`, `DNS`, Checkbox `dauerhaft speichern`, `[ Uebernehmen ]` → `ttnet_set_ipcfg` (`source = USER`). Fehler → Toast `Vfs::strerror`. Ist die Quelle `CMDLINE`, zeigt das Formular den Hinweis `Durch Kernel-Cmdline festgelegt` und `[ Uebernehmen ]` bleibt trotzdem nutzbar (Laufzeitänderung). |
| **System** | `Build: TTOS 1.0 (dev\|release), Spec Rev 7`, `ACPI: verfuegbar\|nicht verfuegbar`, Leistungszeile wie TT-Monitor. Knöpfe `[ Neu starten ]` und `[ Herunterfahren ]` → `Wm::show_power_dialog`. |
| **Ueber** | wie Rev 6 plus `Netz: smoltcp 0.12.0, <nic>`, `Zwischenablage: UTF-8, 16 KiB`, `Font: UTF-8 (Latin-1)` |

### 7.17 Tresor in TT-Files (neu, normativ, Owner shell_ui)

- Eintrag `Vault` in der Seitenleiste zeigt den Zustand als Badge (`gesperrt`, `offen`, `neu`).
- `NONE`: Panel `Tresor einrichten` mit zwei `secret`-Feldern und Knopf (wie §7.16).
- `LOCKED`: Panel `Tresor gesperrt` mit Passwortfeld und `[ Entsperren ]`. Danach die normale Liste.
- `UNLOCKED`: normale Liste, im Kopf `[ Sperren ]` und Hinweis `Tresor offen - sperrt nach 10 min ohne Zugriff`.
- TTFS gesperrt: Hinweis wie bisher (Unlock).

---

## 8. Grenze C++ ↔ Rust (`abi/kernel_rust.h` FROZEN, **erweitert in M7a**)

### 8.1 Regeln

R1–R15 unverändert (Rev 6 §8.1). Präzisiert bzw. neu:
- **R13** gilt verschärft (§0.4.11): Große Structs nie per Wert zur Laufzeit konstruieren oder zuweisen. Pro Funktion ≤ 4 KiB Stack. Lokale Arrays ≤ 512 B. Der `sandbox.db`-Puffer (≤ 16 KiB) und die Tresor-Arbeitspuffer liegen statisch.
- **R16 (neu):** `ttos_rust_wipe` ist die letzte Rust-Funktion, die aufgerufen wird. Danach gibt es keine Aufrufe mehr (E14).
- **R17 (neu):** `sandbox.db` wird nur in Rust geparst und erzeugt. Der C++-Glue (`sbdb.cpp`) liest und schreibt nur Bytes über `Vfs`.
- **R7** gilt weiter (nur `vfs.cpp` ruft `ttfs_rust_*`, also auch `ttfs_rust_vault_*`). `ttsb_db_*`, `ttsb_persist`, `ttsb_can_persist`: Aufrufer `kernel/syscall` (sched_abi), `kernel/fs/sbdb.cpp` und `fs_selftest.cpp` (rust_drivers), `kernel/gui` (wm, nur `ttsb_can_persist`), `kernel/apps` (shell_ui).

### 8.2 Funktionstabelle

Wie Rev 6 §8.2, zusätzlich:

| Funktion(en) | Implementiert in | Aufgerufen von | Kontext |
|---|---|---|---|
| `ttfs_rust_vault_*` | `rust_modules/ttfs` | `vfs.cpp` | pid 0 oder Syscall |
| `ttsb_proc_identity` | `rust_modules/sandbox` | `kernel/proc` (spawn) | pid 0 oder Syscall |
| `ttsb_can_persist` | `sandbox` | wm (Popup), `kernel/syscall` | pid 0 oder Syscall |
| `ttsb_persist` | `sandbox` | `kernel/syscall` (Prompt-Ergebnis 3) | Syscall |
| `ttsb_db_list/set/remove/clear` | `sandbox` | shell_ui (TT-Settings, TT-Sec), `fs_selftest.cpp` | pid 0 |
| `ttsb_db_dirty/serialize/load/counts` | `sandbox` | `kernel/fs/sbdb.cpp` | pid 0 |
| `ttnet_set_ipcfg`, `ttnet_get_ipcfg` | `net_sec` | `kmain` (8b), shell_ui | pid 0 |
| `ttos_rust_wipe` | alle Rust-Module (Einstieg in `lib.rs` oder `klog.rs`) | `kernel/power` | pid 0, IF = 0 |
| `c_net_driver` (B) | `kernel/drivers/nic.cpp` | `net_sec` | – |
| `ttos_k_unix_time` (B) | `kernel/rust_glue.cpp` | `sandbox` | – |

### 8.3 `rust_modules/abi.rs` & Crate-Struktur

Wie Rev 6 §8.3. `abi.rs` spiegelt alle neuen Typen und Konstanten aus §8.8, `caps.h`, `net.h` und `syscall.h` (`TTOS_CLIP_*`) mit Größenprüfungen. Empfohlene neue Dateien (nicht verbindlich): `sandbox/db.rs`, `sandbox/persist.rs`, `ttfs/vault.rs`, `net_sec/ipcfg.rs`, `wipe.rs`.

### 8.4 Erweiterung aus Rev 6

unverändert (Rev 6 §8.4). Die Rev-7-Änderungen stehen in §8.8.

### 8.5 `net_sec`-Verhalten (Owner rust_drivers)

Wie Rev 6 §8.5. Neu:

**NIC-Name:** `ttnet_init` liest `c_net_driver` in `ttos_net_info_t.nic` (nicht mehr fest `"e1000"`).

**IPv4-Konfiguration (`ttnet_set_ipcfg`):**
- Prüfung: `mode` ∈ {DHCP, STATIC}, `source` ∈ {USER, CMDLINE, DB}, `persist` ∈ {0, 1}. STATIC: `prefix_len` 1–30. `ip` nicht `0.0.0.0`, nicht 127/8, nicht Multicast (224/4), nicht `255.255.255.255`, nicht Netz- oder Broadcast-Adresse des Präfixes. `gateway` = `0.0.0.0` oder im eigenen Netz und ≠ `ip`. `dns` beliebig außer Multicast/Broadcast. Verstoß → `INVAL`. Ohne NIC → `NETDOWN`.
- **Vorrang:** Ist die aktive Quelle `CMDLINE` und kommt ein Aufruf mit `source = DB`, wird er ignoriert (Rückgabe 0, Log `TTOS_NET_STATIC skipped=db`). `USER` überschreibt immer.
- **STATIC:** DHCP-Socket abmelden (bzw. stoppen), Adresse, Default-Route (falls `gateway ≠ 0`) und DNS-Server setzen, `configured = 1`, `dhcp_state = TTOS_NET_DHCP_STATIC`. Bestehende TCP-Verbindungen werden abgebrochen (`abort`, User-Sockets melden `CONNRESET`). Log `TTOS_NET_STATIC ip=<ip>/<p> gw=<gw> dns=<dns>`.
- **DHCP:** Adresse und Route entfernen, DHCP-Socket neu starten, `dhcp_state = RUNNING`, Log `TTOS_NET_STATIC mode=dhcp`.
- `persist = 1` speichert die Konfiguration für `sandbox.db` und setzt das Dirty-Flag. `persist = 0` mit `source = USER` entfernt eine gespeicherte Konfiguration **nicht**.
- `ttnet_get_ipcfg`: aktueller Modus und aktuelle Werte (im DHCP-Modus die Lease-Werte oder Nullen), `source` der letzten wirksamen Änderung, `persist` = 1, wenn eine gespeicherte Konfiguration existiert.
- Der Kill-Switch bleibt unabhängig davon wirksam.

**Firewall:** `ttnet_fw_add` übernimmt `flags` (nur `TTNET_FW_F_PERSIST` erlaubt, sonst `INVAL`). Die Duplikatprüfung (`EXIST`) ignoriert `flags`. Hinzufügen oder Entfernen einer Regel mit `PERSIST` setzt das Dirty-Flag. `ttnet_fw_list` liefert `flags`.

### 8.6 `ai_bridge`, 8.7 Krypto

unverändert (Rev 6 §8.6, §8.7).

### 8.8 Erweiterung von `abi/kernel_rust.h` in Rev 7 (FROZEN, ändert rust_drivers wörtlich)

Änderungen am Header:

1. Nach `#include "ttos/abi/net.h"` die Zeile `#include "ttos/abi/caps.h"` einfügen.
2. Im Kopfkommentar nach der Zeile mit `R6` einfügen:
   ```c
    *   R7  Rev 7 adds A.1b (vault), A.3b (persistent sandbox decisions, policy DB),
    *       A.5b (IPv4 configuration), A.7 (zero-trace wipe) and Section B
    *       c_net_driver / ttos_k_unix_time (spec rev 7 §8.8).
   ```
3. In `ttnet_fw_rule_t` die Zeile `uint8_t  _pad0;` ersetzen durch:
   ```c
       uint8_t  flags;         /* TTNET_FW_F_* (spec rev 7 §8.5, §9.7)                   */
   ```
4. Direkt vor `TTOS_EXTERN_C_BEGIN` einfügen:

```c
/* ---- Rev 7 additions (spec rev 7 §5.11, §8.5, §8.8-§8.11) ---- */
#define TTNET_FW_F_PERSIST       0x01  /* rule is stored in /system/sandbox.db        */

#define TTNET_IPCFG_DHCP         1
#define TTNET_IPCFG_STATIC       2
#define TTNET_IPCFG_SRC_USER     0     /* TT-Settings / TT-Term at runtime             */
#define TTNET_IPCFG_SRC_CMDLINE  1     /* kernel cmdline ip= (wins over the DB)        */
#define TTNET_IPCFG_SRC_DB       2     /* /system/sandbox.db                           */

typedef struct ttnet_ipcfg {
    uint8_t  mode;          /* TTNET_IPCFG_*                                          */
    uint8_t  prefix_len;    /* STATIC: 1..30                                          */
    uint8_t  persist;       /* 1 = store in /system/sandbox.db                        */
    uint8_t  source;        /* TTNET_IPCFG_SRC_*                                      */
    uint8_t  ip[4];
    uint8_t  gateway[4];    /* 0.0.0.0 = no default route                             */
    uint8_t  dns[4];        /* 0.0.0.0 = no DNS server                                */
} ttnet_ipcfg_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_ipcfg_t) == 16, "ttnet_ipcfg_t must be 16 bytes");

#define TTFS_VAULT_NONE          0     /* no vault password set up                     */
#define TTFS_VAULT_LOCKED        1
#define TTFS_VAULT_UNLOCKED      2
#define TTFS_VAULT_PW_MIN        4
#define TTFS_VAULT_PW_MAX        128
#define TTFS_VAULT_SEAL_OVERHEAD 36    /* bytes added to every sealed vault file       */

#define TTSB_DB_ENTRIES_MAX      32
#define TTSB_PERSISTABLE (TTOS_CAP_FS_READ | TTOS_CAP_FS_WRITE | TTOS_CAP_PROC | \
                          TTOS_CAP_NET | TTOS_CAP_CLIPBOARD)

typedef struct ttsb_db_entry {
    char     app[32];        /* manifest name (display only), NUL-terminated          */
    char     path[256];      /* normalized absolute executable path, NUL-terminated   */
    uint8_t  elf_sha256[32]; /* SHA-256 over the whole ELF file                       */
    uint64_t allow;          /* permanently granted caps (subset of TTSB_PERSISTABLE) */
    uint64_t deny;           /* permanently denied caps (allow & deny == 0)           */
    uint64_t updated;        /* unix seconds of the last change, 0 = unknown          */
} ttsb_db_entry_t;
TTOS_STATIC_ASSERT(sizeof(ttsb_db_entry_t) == 344, "ttsb_db_entry_t must be 344 bytes");
```

5. In Section A nach A.2 einfügen:

```c
/* --- A.1b TTFS vault /home/vault (rust_modules/ttfs, spec rev 7 §5.11) --- */
int32_t  ttfs_rust_vault_state(void);   /* TTFS_VAULT_* or TTOS_ERR_LOCKED (volume locked) */
int32_t  ttfs_rust_vault_setup(const uint8_t* pw_ptr, size_t pw_len);
int32_t  ttfs_rust_vault_unlock(const uint8_t* pw_ptr, size_t pw_len); /* TTOS_ERR_PERM: wrong */
void     ttfs_rust_vault_lock(void);
int32_t  ttfs_rust_vault_change_password(const uint8_t* old_ptr, size_t old_len,
                                         const uint8_t* new_ptr, size_t new_len);
```

6. In Section A nach A.3 einfügen:

```c
/* --- A.3b Persistent sandbox decisions & policy DB (rust_modules/sandbox, spec rev 7 §8.9, §8.10) --- */
void     ttsb_proc_identity(uint32_t pid, const uint8_t* path_ptr, size_t path_len,
                            const uint8_t elf_sha256[32]);
         /* Call right after ttsb_proc_register, before any pre-grant. Applies a DB entry
          * with the same path AND hash: allow -> granted, deny -> denied permanently. */
bool     ttsb_can_persist(uint32_t pid, uint64_t cap);
int32_t  ttsb_persist(uint32_t pid, uint64_t cap, bool allow);
         /* Stores the decision for the identity of pid (insert/update by path). */
size_t   ttsb_db_list(ttsb_db_entry_t* out, size_t max);
int32_t  ttsb_db_set(const ttsb_db_entry_t* entry);              /* insert or replace by path */
int32_t  ttsb_db_remove(const uint8_t* path_ptr, size_t path_len);   /* TTOS_ERR_NOENT */
void     ttsb_db_clear(void);                                    /* all entries, not the rules */
bool     ttsb_db_dirty(void);
int64_t  ttsb_db_serialize(uint8_t* out, size_t cap);  /* file bytes, clears dirty; TOOBIG */
int32_t  ttsb_db_load(const uint8_t* data, size_t len);/* 0, TTOS_ERR_IO (corrupt): nothing applied */
void     ttsb_db_counts(uint32_t* grants, uint32_t* rules, uint32_t* netcfg);
```

7. In Section A nach A.6 einfügen:

```c
/* --- A.5b IPv4 configuration (rust_modules/net_sec, spec rev 7 §8.5) --- */
int32_t  ttnet_set_ipcfg(const ttnet_ipcfg_t* cfg);
void     ttnet_get_ipcfg(ttnet_ipcfg_t* out);

/* --- A.7 Zero-trace wipe (all Rust modules, spec rev 7 §8.11) --- */
void     ttos_rust_wipe(void);   /* last Rust call before power-off/reset (R16) */
```

8. In Section B nach den COM2-Funktionen einfügen:

```c
/* NIC driver name (kernel/drivers/nic.cpp, spec rev 7 §5.10) */
size_t   c_net_driver(uint8_t* out, size_t cap);   /* "e1000", "virtio" or "", returns length */
/* Wall clock (kernel/rust_glue.cpp, spec rev 7 §8.8) */
uint64_t ttos_k_unix_time(void);                    /* seconds as syscall 27, 0 if unknown */
```

### 8.9 Dauerhafte Sandbox-Entscheidungen (neu, normativ, Owner rust_drivers; Aufrufe sched_abi, wm, shell_ui)

- **Identität:** Die Prozesstabelle bekommt pro pid `path` (≤ 255 Byte, normalisiert absolut), `elf_sha256` und `has_identity`.
- **`ttsb_proc_identity`** (sched_abi ruft es in `proc::spawn` direkt nach `ttsb_proc_register` auf, auch für den Boot-Selftest): Ungültige Argumente → keine Wirkung. Speichert die Identität. Gibt es einen Eintrag mit gleichem `path`:
  - gleicher Hash → `granted |= allow & declared & TTSB_PERSISTABLE`, `denied_permanent |= deny & declared`. Log `TTOS_SBDB_APPLY app=<app> allow=0x<hex> deny=0x<hex> pid=<n>` (Hex klein, ohne führende Nullen, angewendete Bits).
  - anderer Hash → Eintrag wird ignoriert (nicht gelöscht). Log `TTOS_SBDB_STALE app=<app> path=<path>`.
- **`ttsb_check`** (Rev 7, erste zutreffende Zeile gilt): 1 pid 0 → ALLOW. 2 nicht genau ein definiertes Bit → DENY. 3 pid unbekannt → DENY. 4 `FS_SYSTEM` → DENY. 5 nicht deklariert → DENY. **5b dauerhaft abgelehnt → DENY.** 6 erteilt → ALLOW. 7 abgelehnt → DENY. 8 sonst → ASK.
- **`ttsb_resolve(pid, cap, true)`** hat für dauerhaft abgelehnte Caps keine Wirkung (auch nicht durch die Vorab-Freigabe im Selftest). `resolve(false)` (TT-Sec-Widerruf) wirkt nur für die Sitzung, die DB bleibt unverändert.
- **`ttsb_can_persist(pid, cap)`** = Identität vorhanden ∧ genau ein Bit ∧ `cap ∈ TTSB_PERSISTABLE` ∧ deklariert.
- **`ttsb_persist(pid, cap, allow)`**: `!can_persist` → `INVAL`. Eintrag nach `path` suchen oder anlegen (`app` aus dem Register, Hash aus der Identität, `updated = ttos_k_unix_time()`). Das Bit wird in `allow` bzw. `deny` gesetzt und im jeweils anderen gelöscht. Hash weicht ab → Eintrag wird mit dem neuen Hash neu begonnen (`allow = deny = 0`, dann das Bit). Mehr als 32 Einträge → `LIMIT`. Dirty. Log `TTOS_SBDB_PERSIST app=<app> cap=<kw> allow=<0|1>`.
- **`ttsb_db_set`**: Prüfung wie beim Laden (§8.10), Ersetzen nach `path`, sonst Anlegen (`LIMIT`). Dirty. **`ttsb_db_remove`**: `NOENT`, sonst entfernen + Dirty. **`ttsb_db_clear`**: alle Einträge + Dirty (Regeln und IP-Konfiguration bleiben).
- Laufende Prozesse behalten ihre Rechte bei `remove`/`clear`.
- **Glue (`kernel/fs/sbdb.cpp`, rust_drivers):**
  - `boot_init()`: setzt `ready`. Ist TTFS entsperrt → `load()`.
  - `on_unlock()`: `ready` und noch nicht geladen → `load()`.
  - `load()`: `Vfs::read_all(PATH, buf, 16384)`. `NOENT` → Log `TTOS_SBDB_LOAD none`. Anderer Fehler → `TTOS_SBDB_LOAD fail err=<code>`. Sonst `ttsb_db_load` → bei 0 `TTOS_SBDB_LOAD ok grants=<g> rules=<r> netcfg=<0|1>` (aus `ttsb_db_counts`), bei Fehler `TTOS_SBDB_CORRUPT err=<code>` (die Datei wird beim nächsten Speichern überschrieben). Danach gilt die DB als geladen (auch bei `none`).
  - `flush_if_dirty(now)`: `ttsb_db_dirty()` ∧ TTFS entsperrt ∧ geladen ∧ ≥ 1000 ms seit dem letzten Schreibversuch → `flush()`.
  - `flush()`: `ttsb_db_serialize` in den statischen Puffer, `Vfs::write_all(PATH, …)`. Log `TTOS_SBDB_SAVE ok grants=<g> rules=<r> netcfg=<n> bytes=<b>` bzw. `TTOS_SBDB_SAVE fail err=<code>` (dann bleibt Dirty gesetzt; `serialize` setzt Dirty vorher zurück, der Glue setzt es bei Fehler über einen erneuten Aufruf von `ttsb_db_set`… **nein**: Für diesen Fall gilt: `flush()` merkt sich den Fehler selbst und versucht es bei `flush_if_dirty` erneut, solange der letzte Versuch fehlgeschlagen ist).
  - Der Puffer wird nach jedem Lesen und Schreiben genullt.
- **Test-Seed (`Sbdb::boot_selftest(1)`, `kernel/fs/fs_selftest.cpp`):**
  1. Für `/bin/selftest.elf` und `/bin/nettest.elf`: `Vfs::initrd_file` + `ttcrypto_sha256` über die ganze Datei.
  2. `ttsb_db_set({app "selftest", path "/bin/selftest.elf", hash, allow PROC|FS_READ (0x24), deny FS_WRITE (0x8)})`.
  3. `ttsb_db_set({app "nettest", path "/bin/nettest.elf", hash, allow NET (0x80), deny 0})`.
  4. `ttnet_fw_add({dir IN, action ALLOW, proto TCP, port 7778, pid 0, app "nettest", flags PERSIST})` (`EXIST` gilt als Erfolg).
  5. `Sbdb::flush()` → erwartet `TTOS_SBDB_SAVE ok grants=2 rules=1`.
  6. Tresor-Test Phase 1: Zustand `NONE` → `vault_setup("tresor-test")`. `write_all("/home/vault/m7.txt", "TTOS-VAULT-M7\n")`. `vault_lock`. `read_all` → `LOCKED`. `vault_unlock("falsch")` → `PERM`. `vault_unlock("tresor-test")` → 0. `read_all` = Inhalt. `vault_lock`. Log `TTOS_VAULT_TEST phase=1 ok` bzw. `TTOS_VAULT_TEST phase=1 FAIL step=<n>`.
- **`Sbdb::boot_selftest(2)`:** Tresor-Zustand muss `LOCKED` sein. `vault_unlock("tresor-test")`, `read_all("/home/vault/m7.txt")` = `TTOS-VAULT-M7\n`, `vault_lock`. Log `TTOS_VAULT_TEST phase=2 ok` bzw. `… FAIL step=<n>`.
- Ohne entsperrtes TTFS loggen beide Phasen `FAIL step=0`.

### 8.10 Dateiformat `/system/sandbox.db` (neu, normativ, Owner rust_drivers)

Little Endian, Strukturen in ihrer C-Darstellung:

| Offset | Größe | Inhalt |
|---|---|---|
| 0 | 8 | Magic `TTSBDB01` |
| 8 | 4 | Version = 1 |
| 12 | 4 | `total_len` (ganze Datei inkl. Prüfsumme) |
| 16 | 2 | `grant_count` (≤ 32) |
| 18 | 2 | `rule_count` (≤ 32) |
| 20 | 1 | `has_netcfg` (0/1) |
| 21 | 11 | Nullen |
| 32 | 344·g | `ttsb_db_entry_t[g]` |
| … | 56·r | `ttnet_fw_rule_t[r]` (`id = 0`, `hits = 0`, `flags = PERSIST`) |
| … | 16·n | `ttnet_ipcfg_t` (`persist = 1`, `source = DB`) |
| … | 32 | SHA-256 über alle vorherigen Bytes |

Größe höchstens 12 880 Byte. **Laden (`ttsb_db_load`)**: Länge ≥ 64, Magic, Version, `total_len == len`, Zählergrenzen, Länge passt genau zu den Zählern, Prüfsumme. Jeder Eintrag: `app` und `path` NUL-terminiert, `path` beginnt mit `/`, `allow`/`deny` ⊆ `TTSB_PERSISTABLE`, `allow & deny == 0`, kein `path` doppelt. Jede Regel erfüllt die Regeln von `ttnet_fw_add` (Rev 6 §9.7). `ipcfg` erfüllt §8.5. Ein Fehler → **nichts** wird übernommen, `TTOS_ERR_IO`. Erfolg: Einträge ersetzen die DB im Speicher, Regeln werden hinzugefügt (`EXIST` ignoriert), `ipcfg` über `ttnet_set_ipcfg` mit `source = DB`. Dirty bleibt `false`.

### 8.11 `ttos_rust_wipe` (neu, normativ, Owner rust_drivers)

Nullt volatil mit anschließendem `SeqCst`-Fence: TTFS (VMK, Tresor-Schlüssel, KEK- und Block-Puffer), Krypto (DRBG-Zustand), `net_sec` (Socket-Puffer, Frame-Puffer, Capture-Ring, Scanner-Ergebnisse, Ereignisse, Regeln, IP-Konfiguration), `ai_bridge` (Antwort- und Sendepuffer, Modellname), Sandbox (Prozesstabelle, Identitäten, DB-Einträge, Serialisierungspuffer). Ausführung durch Schleifen bzw. `write_volatile` über die statischen Bereiche, ohne Struct-Temporaries (R13). Am Ende Log `TTOS_RUST_WIPE ok`.

---

## 9. Sandbox & Security

### 9.1 Policy von `ttsb_check(pid, cap)` (**geändert**)

Tabelle nach §8.9 (neue Zeile 5b). AUTO_GRANT bleibt `CONSOLE|GUI|SYSINFO`. `ttsb_cap_describe(CLIPBOARD)` = `Zwischenablage lesen und schreiben`, Keyword `clipboard`. Sonst wie Rev 6 §9.1.

### 9.2 Manifest-Grammatik

Wie Rev 5 §9.2. Neues Keyword `clipboard`. Liste: `console gui fs_read fs_write fs_system proc sysinfo net vault clipboard`.

### 9.3 Pfad → Capability

unverändert (Rev 5 §9.3).

### 9.4 Ablauf bei Syscalls mit Prompt (Owner sched_abi)

Wie Rev 6 §9.4. Geändert:
- Beim Neustart: `prompt_state` = 1 → `resolve(true)`. **= 3 → `resolve(true)` und `ttsb_persist(pid, cap, true)`** (Fehler von `persist` werden ignoriert, es bleibt bei „einmal“). = 2 → `resolve(false)`, `PERM`.
- **Identität:** `proc::spawn` berechnet SHA-256 über die ganze ELF-Datei (`ttcrypto_sha256`) und ruft `ttsb_proc_identity` direkt nach `ttsb_proc_register` und vor der Vorab-Freigabe auf. Für Initrd-Dateien wird der Hash pro Initrd-Eintrag zwischengespeichert (die Initrd ist unveränderlich). TTFS-Dateien (≤ 48 KiB) werden jedes Mal gehasht.
- **Vorab-Freigabe im Selftest-Modus:** wie Rev 6, aber (a) dauerhaft abgelehnte Caps bleiben abgelehnt (§8.9), (b) **enthält `args` von `boot_selftest` das Token `persist=2`, gibt es im ganzen Selftest-Baum keine Vorab-Freigabe** (Lauf B prüft die dauerhaften Rechte).

### 9.5 Invarianten (alle Worker)

Wie Rev 6 §9.5. Neu:
- **SMAP:** Kernelzugriffe auf User-VAs nur in User-Access-Fenstern (E15). AC wird bei jedem Eintritt in den Kernel gelöscht.
- **Dauerhafte Rechte** entstehen nur durch einen Mausklick auf `[ Immer erlauben ]`, in TT-Settings oder TT-Sec (pid 0) oder durch den Test-Seed. Ring 3 kann `sandbox.db` weder lesen noch schreiben.
- **Zwischenablage:** Inhalt nie im Log. Lesen und Schreiben ohne Fokus braucht `clipboard`. Passwortfelder lassen sich nicht kopieren.
- **Tresor-Schlüssel** existiert nur im entsperrten Zustand im RAM. Er wird beim Sperren, Auto-Lock, TTFS-Lock und Shutdown genullt.
- **Release-Kernel** startet nie Testcode (§9.9).

### 9.6 Bekannte Einschränkungen (bewusst)

Wie Rev 6 §9.6, geändert: Regeln und Rechte können dauerhaft sein. Neu: Kein ASLR, kein KASLR. SMAP/SMEP nur, wenn die CPU sie hat. Zero-Trace nullt nicht den Kernel-Code, nicht die Limine-Bereiche (Boot-Stack, Page-Tables) und keine Firmware-Bereiche (§9.10). Ein Cold-Boot-Angriff während des Betriebs bleibt möglich. Dauerhafte Rechte gelten pro Programm, nicht pro Skript (Python/JS-Skripte erben die Rechte von `python`/`qjs`). Der Tresor hat keine Wiederherstellung.

### 9.7 Firewall-Policy

Wie Rev 6 §9.7. Geändert: Regeln mit `flags = PERSIST` werden in `sandbox.db` gespeichert und beim Laden wiederhergestellt. Ohne geladene DB (TTFS gesperrt) gibt es beim Boot weiterhin keine Regeln.

### 9.8 Kill-Switch

unverändert (Rev 6 §9.8). Der Shutdown aktiviert ihn als Schritt 4 (§5.12).

### 9.9 Release-Härtung (neu, normativ)

- Übersetzungsschalter `TTOS_RELEASE=1`: `main.cpp` ignoriert alle Test-Tokens (§3.3), `proc::boot_selftest` wird nie aufgerufen, also gibt es keine Vorab-Freigabe und keinen Test-Seed.
- Die Release-Initrd enthält keine Testprogramme (§2.9). Der Limine-Editor ist aus. Die Offline-Variante steht als dritter Menüeintrag bereit.
- `SHA256SUMS` erlaubt die Prüfung der ausgelieferten Dateien.

### 9.10 Zero-Trace (neu, normativ)

- **Stealth-Modus:** Kein Block wird je auf eine Disk geschrieben (Rev 5). Der Test prüft das über den Hash des Disk-Images vor und nach dem Lauf (§11.2).
- **Beim Ausschalten und Neustart (beide Modi):** genullt werden Zwischenablage, Back-Buffer und Framebuffer, alle Rust-Zustände mit Schlüsseln und Nutzdaten (§8.11), die RAM-Disk, alle freien Heap-Blöcke, alle freien PMM-Frames (nach Prozessende sind das auch alle User-Seiten, Surfaces, FD-Puffer, Kernel-Stacks), NIC-Ringe und COM2-Ringe.
- **Nicht genullt** (dokumentiert): Kernel-Image und `.data` außerhalb von Rust (enthalten keine Nutzdaten), Limine-Bereiche, Firmware.
- **Normalmodus:** Die Disk enthält nur das TTFS-Volume (verschlüsselt). Der Shutdown schreibt höchstens `sandbox.db` (§5.12 Schritt 5).

---

## 10. Userspace-ABI (libttos, `ttos.h` FROZEN; Implementierung kernel_core, libm rust_drivers)

### 10.1–10.8

unverändert (Rev 6 §10.1–§10.8).

### 10.9 Header-Änderungen in Rev 7 (wörtlich)

**`userspace/libttos/include/ttos.h`** (kernel_core):
1. Kopfkommentar `spec rev 6 §10` → `spec rev 7 §10`.
2. Nach dem Netz-Block (vor `/* pure user-space helpers (no syscall) */`) einfügen:

```c
/* ---- clipboard (spec rev 7 §4.7, §10.9) ------------------------------------- */
int64_t ttos_clipboard_get(char* buf, size_t cap);      /* full size, no NUL appended */
int64_t ttos_clipboard_set(const char* data, size_t len);
int64_t ttos_clipboard_clear(void);
```

Die Wrapper rufen `TTOS_SYS_CLIPBOARD` roh auf (`ttos_syscall3`).

**`kernel/include/ttos/abi/syscall.h`** (sched_abi):
1. Kopfkommentar `spec rev 6 §4.4, §4.6` → `spec rev 7 §4.4, §4.6, §4.7`. In der Liste der Aufrufe, die nur wegen eines Popups warten, `CLIPBOARD` ergänzen.
2. Die Zeile `/*      28 reserved: CLIPBOARD (M7) -> TTOS_ERR_NOSYS … */` ersetzen durch:

```c
#define TTOS_SYS_CLIPBOARD    28  /* (uint32 op, void* buf, size_t len)        GET: full size, else 0 */
```

3. Nach dem Block `/* TTOS_SYS_WAIT flags */` einfügen:

```c
/* TTOS_SYS_CLIPBOARD operations (spec rev 7 §4.7). Content is UTF-8 text without NUL. */
#define TTOS_CLIP_GET    1u      /* copy min(len, size) bytes into buf, return size   */
#define TTOS_CLIP_SET    2u      /* replace content with buf[0..len), len 0 = clear   */
#define TTOS_CLIP_CLEAR  3u      /* zero-fill and empty the clipboard                 */
#define TTOS_CLIP_MAX    16384u  /* max clipboard bytes                               */
```

**`kernel/include/ttos/abi/caps.h`** (sched_abi):
1. Im Kopfkommentar die Keyword-Zeile → `Capability keywords: console gui fs_read fs_write fs_system proc sysinfo net vault clipboard`.
2. Zeile `  - user decision is remembered for the lifetime of the process` ersetzen durch `  - user decision is remembered for the lifetime of the process, or permanently in /system/sandbox.db ("Immer erlauben", spec rev 7 §8.9)`.
3. Nach `TTOS_CAP_VAULT` einfügen:

```c
#define TTOS_CAP_CLIPBOARD  (1ull << 9)  /* clipboard without focus (ASK, spec rev 7 §4.7) */
/*      bit 10 reserved: TTOS_CAP_NET_RAW (M7b)                                          */
```

4. `#define TTOS_CAP_ALL_DEFINED (0x1FFull)` → `#define TTOS_CAP_ALL_DEFINED (0x3FFull)`.

**`kernel/include/ttos/abi/net.h`** (sched_abi):
1. Nach `TTOS_NET_DHCP_BOUND` einfügen: `#define TTOS_NET_DHCP_STATIC    3       /* static IPv4 configuration (spec rev 7 §8.5) */`
2. Kommentar von `nic[16]` → `/* "e1000", "virtio" or "", NUL-terminated */`.

**`kernel/proc/proc.hpp`** (sched_abi):
1. Kommentar von `boot_selftest` ersetzen durch:

```cpp
// Spawns /bin/selftest.elf (no console) with the argument string `args`
// (may be nullptr; built by kmain from the cmdline tokens nettest=<port>,
// aitest=1 and persist=<n>, spec rev 7 §3.4). With "persist=2" in args the
// selftest tree gets no pre-grant (spec rev 7 §9.4). On its exit logs
// "TTOS_USER_OK" (code 0) or "TTOS_USER_FAIL code=<c>".
```

2. Nach `boot_selftest` einfügen:

```cpp
// True exactly once, after the boot selftest process was reaped and
// TTOS_USER_OK / TTOS_USER_FAIL was logged; *exit_code receives its status.
// pid 0 main loop only (spec rev 7 §3.6).
bool selftest_finished(int64_t* exit_code);

// Shutdown (spec rev 7 §5.12, E14): ends every user process like EXIT (dirty
// file buffers are written back, logged exit code -9) in descending pid order
// and reaps them. pid 0 only. Afterwards spawn() returns TTOS_ERR_PERM.
void shutdown_all();
```

**`kernel/fs/vfs.hpp`** (rust_drivers): nach `change_password` einfügen:

```cpp
    // ---- Vault /home/vault (spec rev 7 §5.11) ------------------------------
    static constexpr int VAULT_NONE     = 0;   // == TTFS_VAULT_NONE
    static constexpr int VAULT_LOCKED   = 1;   // == TTFS_VAULT_LOCKED
    static constexpr int VAULT_UNLOCKED = 2;   // == TTFS_VAULT_UNLOCKED
    // VAULT_* or TTOS_ERR_LOCKED while the TTFS volume itself is locked.
    static int  vault_state();
    static int  vault_setup(const char* password);              // NONE -> UNLOCKED
    static int  vault_unlock(const char* password);             // TTOS_ERR_PERM: wrong
    static void vault_lock();
    static int  vault_change_password(const char* old_pw, const char* new_pw);
```

Und die Kommentare: über `unlock` `// On success also calls Sbdb::on_unlock() (spec rev 7 §8.9).`, über `lock` `// Also locks the vault (spec rev 7 §5.11).`

**`kernel/gui/wm.hpp`** (wm):
1. Vor `class Wm` einfügen:

```cpp
// Frame statistics (spec rev 7 §6.11).
struct WmPerf {
    uint64_t frames;          // rendered frames since boot
    uint32_t fps;             // frames rendered during the last full second
    uint32_t frame_us_avg;    // average render time of the last 64 frames
    uint32_t frame_us_max;    // maximum render time since boot
    uint32_t idle_ticks;      // render ticks without damage during the last second
};
```

2. Kommentar von `prompt_open`/`prompt_state` ersetzen durch:

```cpp
    // Queues a kernel-drawn modal "<app> (PID n) moechte: <description>"
    // [Ablehnen] [Einmal erlauben] and, if ttsb_can_persist(pid, cap),
    // [Immer erlauben] (spec rev 7 §6.6). Returns prompt id > 0 or TTOS_ERR_LIMIT.
    static int32_t prompt_open(uint32_t pid, const char* app_name, uint64_t cap);
    // 0 = pending, 1 = allowed once, 2 = denied (also after TTOS_PROMPT_TIMEOUT_MS
    // or when the process died), 3 = allowed permanently. Finished prompts are
    // freed after being read once.
    static int32_t prompt_state(int32_t prompt_id);
```

3. Vor dem Abschnitt `// ---- User (ring-3) windows` einfügen:

```cpp
    // ---- Clipboard (spec rev 7 §4.7, §6.9) ----------------------------------
    static constexpr size_t CLIPBOARD_MAX = 16384;   // == TTOS_CLIP_MAX
    // Copies min(size, cap) bytes (no NUL appended), returns the full size.
    static size_t   clipboard_get(char* out, size_t cap);
    // Valid UTF-8 without NUL, len <= CLIPBOARD_MAX; len 0 clears.
    // Returns 0, TTOS_ERR_TOOBIG or TTOS_ERR_INVAL. owner_pid 0 = desktop.
    static int32_t  clipboard_set(const char* data, size_t len, uint32_t owner_pid);
    static void     clipboard_clear();               // zero-fills
    static size_t   clipboard_size();
    // Focused user window -> its owner; focused built-in window -> its
    // App::foreground_pid(); nothing focused -> 0.
    static uint32_t focused_pid();

    // ---- Power & performance (spec rev 7 §5.12, §6.7, §6.11) ----------------
    // Modal confirmation; on confirm calls ttos::power::request(...).
    static void show_power_dialog(bool reboot);
    // Called only by ttos::power: shutdown screen, destroys all built-in apps
    // without asking, clears the clipboard, logs TTOS_WM_PERF.
    static void shutdown_begin(bool reboot);
    // Called only by ttos::power after the wipe: zero-fills back buffer and
    // framebuffer. Nothing is drawn afterwards.
    static void shutdown_final();
    static void perf(WmPerf* out);
```

**`kernel/gui/ui.hpp`** (wm):
1. In `class App` nach `on_close_request()` einfügen:

```cpp
    // pid of the ring-3 process this window currently fronts (TT-Term: its
    // foreground console process), 0 = none. Clipboard focus rule (spec rev 7
    // §4.7). Default implementation returns 0.
    virtual uint32_t foreground_pid() const;
```

2. Über den Text-Funktionen von `Canvas` (`text`, `text_n`, `text_colored`, `text_width`) den Kommentar `// Text is UTF-8, drawn with the 8x16 font of spec rev 7 §6.10; n counts bytes.` einfügen.
3. In `LineEdit` den Kommentar von `handle_key` ersetzen durch:

```cpp
    // Handles printable 0x20..0x7E (without ctrl/alt), BACKSPACE, DELETE, LEFT,
    // RIGHT, HOME, END and the clipboard keys Ctrl+C (copy whole text), Ctrl+X
    // (cut whole text), Ctrl+V (insert the first clipboard line at the cursor).
    // Cursor movement and deletion work on whole UTF-8 code points
    // (spec rev 7 §6.9, §6.10). Returns true if text or cursor changed.
```

   und danach einfügen:

```cpp
    // Secret fields (passwords): Ctrl+C and Ctrl+X do nothing (spec rev 7 §6.9).
    void        set_secret(bool secret);
    bool        secret() const;
```

   sowie im `private`-Teil nach `size_t cursor_;` die Zeile `bool   secret_;`.
4. In `TextBuffer` den Kommentar von `handle_key` ersetzen durch:

```cpp
    // printable (no ctrl/alt), ENTER (keeps indentation of current line), TAB (4 spaces),
    // BACKSPACE, DELETE, UP, DOWN, LEFT, RIGHT, HOME, END, PAGE_UP, PAGE_DOWN,
    // Ctrl+C (copy current line incl. '\n'), Ctrl+X (cut current line),
    // Ctrl+V (insert clipboard at the cursor, '\r' dropped). cursor()/line_start()/
    // line_length() count bytes, cursor_col()/set_cursor_line_col() count UTF-8
    // code points (spec rev 7 §6.9, §6.10). Returns true if text or cursor changed.
```

**`userspace/tt_ui/include/tt_ui.h`** (wm):
1. `FROZEN INTERFACE (owner: architect, spec rev 4 §7.6)` → `FROZEN INTERFACE (owner: architect, spec rev 7 §7.6)`.
2. Die zwei Zeilen `Text is UTF-8. Rendering is ASCII (8x16 font): …` ersetzen durch:

```c
 *   - Text is UTF-8, rendered with the 8x16 font of spec rev 7 §6.10 (ASCII,
 *     Latin-1, selected symbols); other code points are drawn as U+FFFD.
```

3. Nach `ttui_focus` einfügen:

```c
/* ---- clipboard (spec rev 7 §7.6; syscall TTOS_SYS_CLIPBOARD, focus rule §4.7) -- */
/* label/button/input/checkbox/textbox text -> clipboard. 0 or TTOS_ERR_*. */
int64_t ttui_copy(ttui_window_t* win, ttui_id_t id);
/* input only: copy, then clear (no on_submit). */
int64_t ttui_cut(ttui_window_t* win, ttui_id_t id);
/* input only: insert the first clipboard line at the cursor; returns inserted bytes. */
int64_t ttui_paste(ttui_window_t* win, ttui_id_t id);
int64_t ttui_clipboard_set(const char* text, size_t len);
/* returns the full size; NUL-terminates if cap > size. */
int64_t ttui_clipboard_get(char* buf, size_t cap);
```

**`kernel/power/power.hpp`** (neu, FROZEN, kernel_core legt die Datei wörtlich an):

```cpp
#pragma once

/*
 * TTOS 1.0 - Power management: ACPI S5 / reset with zero-trace shutdown
 *
 * FROZEN INTERFACE (owner: architect, spec rev 7 §5.12). Implementation:
 * kernel_core (kernel/power/power.cpp, kernel/drivers/acpi.cpp).
 * Consumers: kmain (poll, selftest end), wm (power dialog), shell_ui
 * (TT-Settings, TT-Term). pid 0 only, never from IRQ or syscall context.
 */

#include <stdint.h>

namespace ttos::power {

enum class Action : uint8_t { POWEROFF = 1, REBOOT = 2 };
enum class Reason : uint8_t { USER = 1, BUTTON = 2, SELFTEST = 3 };

// Records a request; poll() executes it in the pid-0 main loop. The first
// request wins, later ones are ignored.
void request(Action action, Reason reason);
bool pending();

// pid-0 main loop (spec rev 7 §3.5): turns a latched ACPI power-button event
// into request(POWEROFF, BUTTON) and executes a pending request. Does not
// return once a request is executed.
void poll();

// true if the FADT with a PM1a control block was found (TTOS_ACPI_OK).
bool acpi_available();

} // namespace ttos::power
```

**`kernel/fs/sbdb.hpp`** (neu, FROZEN, rust_drivers legt die Datei wörtlich an):

```cpp
#pragma once

/*
 * TTOS 1.0 - Persistent policy database /system/sandbox.db (C++ glue)
 *
 * FROZEN INTERFACE (owner: architect, spec rev 7 §8.9, §8.10). Implementation:
 * rust_drivers (kernel/fs/sbdb.cpp, kernel/fs/fs_selftest.cpp). The file format
 * is parsed and produced in Rust (ttsb_db_*). Consumers: kmain, ttos::power,
 * kernel/fs/vfs.cpp. pid 0 only.
 */

#include <stdint.h>

namespace ttos::fs {

class Sbdb {
public:
    static constexpr const char* PATH = "/system/sandbox.db";

    // Boot step 8d: marks the subsystem ready and loads the DB if TTFS is unlocked.
    static void boot_init();
    // Called by Vfs::unlock() after a successful unlock: loads once per boot.
    static void on_unlock();
    // pid-0 main loop: writes the DB if dirty and TTFS is unlocked, at most
    // once per 1000 ms.
    static void flush_if_dirty(uint64_t now_ms);
    // Writes immediately (shutdown, selftest seed). 0 or TTOS_ERR_*.
    static int  flush();
    // Test hooks (dev kernel, selftest=1, spec rev 7 §3.6, §8.9):
    // phase 1 = seed grants/rule + vault test 1, phase 2 = vault test 2.
    static void boot_selftest(int phase);
};

} // namespace ttos::fs
```

---

## 11. Integration, Test & Abnahme

### 11.1 Ablauf nach der Welle

1. `python scripts/build_iso.py --test` (Lauf A + Lauf B)
2. `python scripts/build_iso.py --test --stealth`
3. `python scripts/build_iso.py --release`

Link-Fehler → Owner des fehlenden Symbols (§12.2). Fehlender Marker oder Pflichtzeile → Owner aus §11.3/§11.4. Host-Prüfung fehlgeschlagen → kernel_core (Harness) und der Owner der Gegenstelle. QEMU schaltet nicht aus → kernel_core (ACPI/Power), bei fehlendem `TTOS_ZERO_TRACE` der Owner des hängenden Schritts aus §5.12.

### 11.2 QEMU & Host-Harness (Owner kernel_core in `build_iso.py`)

**Gemeinsam:** Alle QEMU-Aufrufe (Test, Release-Smoke, `--run`) nutzen **`-cpu qemu64,+smep,+smap`**.

**Interaktiv (`--run`):** wie Rev 6 §11.2 plus `-cpu …`. Mit `--virtio`: `-device virtio-net-pci,netdev=net0,mac=52:54:00:12:34:57,disable-modern=on` statt E1000.

**Host-Dienste:** wie Rev 6 §11.2 (TCP-/UDP-Echo auf `echo_port`, KI-Attrappe auf `ai_port`, Inbound-Sonde auf `in_port`). Neu: `in_port2` (frei gewählt wie `in_port`) für Lauf B.

**Stopplogik (neu, alle Läufe):** `TTOS_PANIC` → QEMU sofort beenden, FAIL. Nach `TTOS_USER_OK`/`TTOS_USER_FAIL` (bzw. im Smoke nach dem Power-Button) **nicht** beenden, sondern bis zu 45 s warten, bis QEMU sich selbst beendet. Tut es das nicht: beenden, `[TTOS][FAIL] acpi shutdown: QEMU did not power off`. Exit-Code ≠ 0 → FAIL. Sonst `[TTOS][PASS] acpi shutdown: qemu exit=0 after <s.s>s`. Gesamt-Timeout Lauf A 330 s, Lauf B 150 s.

**Lauf A (`--test` und `--test --stealth`):**
1. `build/ttfs-test.img` frisch genullt (wie bisher). Bei `--stealth` vorher SHA-256 des Images merken.
2. Test-ISO A (`build/ttos-test.iso`) mit den Tokens aus §3.2.
3. QEMU:

```text
qemu-system-x86_64 -M pc -m 512M -cpu qemu64,+smep,+smap -cdrom build/ttos-test.iso \
  -drive file=build/ttfs-test.img,format=raw,if=ide,index=0 \
  -serial file:build/serial-test.log -serial tcp:127.0.0.1:<ai_port> \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:<in_port>-:7777 \
  -device e1000,netdev=net0,mac=52:54:00:12:34:56 \
  -rtc base=localtime -vga std -display none -no-reboot
```

4. Inbound-Sonde 7777 wie Rev 6.
5. Marker, Pflichtzeilen, Verbote nach §11.3. Host-Prüfung wie Rev 6 (`tcp ≥ 3`, `udp ≥ 3`, `ai ≥ 1`, `probe = 1`).
6. Nur `--stealth`: SHA-256 des Images danach == vorher, sonst `[TTOS][FAIL] zero-trace: disk image modified`. Sonst `[TTOS][PASS] zero-trace: disk untouched`.

**Lauf B (nur `--test` ohne `--stealth`, direkt nach bestandenem Lauf A, gleiches Image):**
1. Test-ISO B (`build/ttos-test-b.iso`), Eintrag 1, Tokens aus §3.2.
2. Frische Host-Dienste (nur TCP-/UDP-Echo, keine KI-Attrappe).
3. QEMU:

```text
qemu-system-x86_64 -M pc -m 512M -cpu qemu64,+smep,+smap -cdrom build/ttos-test-b.iso \
  -drive file=build/ttfs-test.img,format=raw,if=ide,index=0 \
  -serial file:build/serial-test-b.log \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:<in_port2>-10.0.2.16:7778 \
  -device virtio-net-pci,netdev=net0,mac=52:54:00:12:34:57,disable-modern=on \
  -rtc base=localtime -vga std -display none -no-reboot
```

4. **Sonde 7778:** Die Log-Schleife erkennt `TTOS_NET_PROBE_IN port=7778` und startet einmal einen Thread: bis zu 5 Versuche im Abstand von 1 s, solange `[nettest] persist ok` noch nicht im Log steht: TCP-Connect auf `127.0.0.1:<in_port2>` (3 s Timeout), `probe\n` senden, 3 s offen halten, schließen. Merkt sich „Sonde 2 ausgeführt“.
5. Host-Prüfung B: TCP-Echo-Verbindungen ≥ 1, Sonde 2 ausgeführt. Ausgabe `[TTOS][PASS] host checks B: tcp=<n> probe2=1`.

**Release-Smoke:** §11.7.

### 11.3 Erwartete Marker & Pflichtzeilen (Owner der Prüfung: kernel_core)

**Lauf A – Marker (Reihenfolge verbindlich):**

| # | Marker | Normal | Stealth |
|---|---|---|---|
| 1 | `TTOS_BUILD kind=dev` | ✓ | ✓ |
| 2 | `TTOS_CPU nx=1 smep=1 smap=1` | ✓ | ✓ |
| 3 | `TTOS_INITRD_OK files=` | ✓ | ✓ |
| 4 | `TTOS_TTFS_FORMAT reason=empty` | ✓ | – |
| 5 | `TTOS_TTFS_OK mode=` | `mode=normal disk=1 unlocked=0` | `mode=stealth disk=0 unlocked=1` |
| 6 | `TTOS_SANDBOX_OK` | ✓ | ✓ |
| 7 | `TTOS_CRYPTO_OK sha256=ok blake3=ok chacha20=ok` | ✓ | ✓ |
| 8 | `TTOS_ACPI_OK` | ✓ | ✓ |
| 9 | `TTOS_NET_OK nic=e1000 mac=52:54:00:12:34:56` | ✓ | ✓ |
| 10 | `TTOS_COM2_OK` | ✓ | ✓ |
| 11 | `TTOS_TTFS_UNLOCK ok source=test` | ✓ | – |
| 12 | `TTOS_SBDB_LOAD none` | ✓ | ✓ |
| 13 | `TTOS_FPU_OK mode=fxsave` | ✓ | ✓ |
| 14 | `TTOS_SCHED_OK` | ✓ | ✓ |
| 15 | `TTOS_WM_OK` | ✓ | ✓ |
| 16 | `TTOS_BOOT_OK` | ✓ | ✓ |
| 17 | `TTOS_PROC_SPAWN pid=1 name=selftest` | ✓ | ✓ |
| 18 | `TTOS_USER_OK` | ✓ | ✓ |
| 19 | `TTOS_SBDB_SAVE ok grants=2 rules=1` | ✓ | ✓ |
| 20 | `TTOS_VAULT_TEST phase=1 ok` | ✓ | ✓ |
| 21 | `TTOS_SHUTDOWN action=poweroff reason=selftest` | ✓ | ✓ |
| 22 | `TTOS_RUST_WIPE ok` | ✓ | ✓ |
| 23 | `TTOS_ZERO_TRACE ok` | ✓ | ✓ |
| 24 | `TTOS_POWEROFF method=acpi` | ✓ | ✓ |

**Lauf A – Pflichtzeilen** (beliebige Reihenfolge, vor `TTOS_USER_OK`):
- alle Pflichtzeilen aus Rev 6 §11.3 (M5b/M5c/M6, inkl. `TTOS_NET_DHCP ip=10.0.2.15/24 gw=10.0.2.2`, `TTOS_AI_BRIDGE state=connected model=ttos-test`, `TTOS_FW_BLOCK dir=in proto=tcp dport=7777`, `TTOS_NET_KILLSWITCH on=1`, `[selftest] 26 … 34 … ok`, `PY_NET_OK`, `JS_NET_OK`)
- **neu:** `TTOS_DESKTOP_READY`, `[selftest] 35 clipboard ok`, `[selftest] 36 net_static skip`, `[selftest] 37 sbdb_persist skip`, `[py] 17 clipboard ok`, `[js] 19 clipboard ok`
- **neu, nach `TTOS_USER_OK`:** `TTOS_WM_PERF frames=`

**Lauf B – Marker (Reihenfolge verbindlich):** `TTOS_BUILD kind=dev` · `TTOS_CPU nx=1 smep=1 smap=1` · `TTOS_INITRD_OK files=` · `TTOS_TTFS_OK mode=normal disk=1 unlocked=0` · `TTOS_SANDBOX_OK` · `TTOS_CRYPTO_OK` · `TTOS_ACPI_OK` · `TTOS_NET_OK nic=virtio mac=52:54:00:12:34:57` · `TTOS_NET_STATIC ip=10.0.2.16/24 gw=10.0.2.2 dns=10.0.2.3` · `TTOS_TTFS_UNLOCK ok source=test` · `TTOS_SBDB_LOAD ok grants=2 rules=1 netcfg=0` · `TTOS_VAULT_TEST phase=2 ok` · `TTOS_FPU_OK` · `TTOS_SCHED_OK` · `TTOS_WM_OK` · `TTOS_BOOT_OK` · `TTOS_PROC_SPAWN pid=1 name=selftest` · `TTOS_USER_OK` · `TTOS_SHUTDOWN action=poweroff reason=selftest` · `TTOS_ZERO_TRACE ok` · `TTOS_POWEROFF method=acpi`

**Lauf B – Pflichtzeilen** (vor `TTOS_USER_OK`): `TTOS_SBDB_APPLY app=selftest allow=0x24 deny=0x8`, `TTOS_SBDB_APPLY app=nettest allow=0x80 deny=0x0`, `[nettest] static ok`, `[nettest] persist ok`, `[selftest] 36 net_static ok`, `[selftest] 37 sbdb_persist ok`.

**Verboten in allen Läufen** (zusätzlich zu Rev 6 §11.3): `TTOS_POWEROFF_FAIL`, `TTOS_POWEROFF method=fallback`, `TTOS_ACPI_NONE`, `TTOS_TESTTOKEN`, `TTOS_SBDB_CORRUPT`, `TTOS_SBDB_SAVE fail`, `TTOS_SBDB_LOAD fail`, `TTOS_VAULT_TEST phase=1 FAIL`, `TTOS_VAULT_TEST phase=2 FAIL`, `TTOS_TTFS_UNLOCK fail`.

**Zusätzlich verboten in Lauf B:** `TTOS_TTFS_FORMAT`, `TTOS_PROC_PREGRANT`, `TTOS_PROMPT `, `TTOS_NET_DHCP ip=`, `TTOS_SBDB_STALE`, `TTOS_NET_NONE`. **Erlaubt in Lauf B:** `TTOS_COM2_NONE` (kein COM2-Server), `[selftest] <n> … skip` für 1–35.

### 11.4 Prüfumfang von `selftest` (Owner shell_ui)

Format und Prüfungen 1–34 **unverändert** (Rev 6 §11.4). `main` wertet zusätzlich `persist=<1|2>` aus.

- **Normalmodus** (ohne `persist=2`): Prüfungen 1–35 laufen, 36 und 37 melden `skip`. Prüfung 34 bleibt die letzte **Netz**-Prüfung, Prüfung 35 nutzt kein Netz.
- **`persist=2`**: Prüfungen 1–35 melden `skip`, es laufen nur 36 und 37 (in dieser Reihenfolge). Es gibt keine Vorab-Freigabe: Jede Rückfrage würde blockieren und den Test scheitern lassen.

| Nr | Name | Prüfung |
|---|---|---|
| 35 | `clipboard` | 1. `ttos_clipboard_set("TTOS-CLIP-42 \xc3\xa4", 15) == 0`. 2. `ttos_clipboard_get(buf, 64) == 15`, Bytes gleich. 3. `ttos_clipboard_get(buf, 4) == 15`, `buf[0..4] == "TTOS"`. 4. `ttos_clipboard_set(<16385 x 'a'>, 16385) == TOOBIG`, `ttos_clipboard_set("\xff", 1) == INVAL`, danach `get == 15`. 5. TT-UI: `w = ttui_window_create("clip", 240, 120)`, Inputs `a` (10,10) und `b` (10,50), `ttui_set_text(w, a, "kopiert")`, `ttui_copy(w, a) == 0`, `ttos_clipboard_get == "kopiert"` (7). `ttui_clipboard_set("eingefuegt", 10) == 0`, `ttui_paste(w, b) == 10`, `ttui_get_text(w, b) == "eingefuegt"`. `ttui_cut(w, a) == 0`, `ttui_get_text(w, a) == ""`, Ablage `== "kopiert"`. `ttui_window_destroy(w)`. 6. `ttos_clipboard_clear() == 0`, `get == 0`. |
| 36 | `net_static` | `/bin/nettest.elf static <echo_port>` (30 s), Status 0 |
| 37 | `sbdb_persist` | a) `t0 = uptime`, `ttos_cap_request(TTOS_CAP_PROC) == 1`, Dauer < 2000 ms. b) `ttos_open("/tmp/sbdb_deny.txt", WRITE\|CREATE) == PERM`, Dauer < 2000 ms. c) `ttos_cap_request(TTOS_CAP_FS_WRITE) == PERM`, Dauer < 2000 ms. d) `/bin/nettest.elf persist` (30 s), Status 0. |

**Neue `nettest`-Unterprüfungen** (shell_ui):

| Unterprüfung | Ablauf |
|---|---|
| `static <p>` | `ttos_net_info`: `present == 1`, `nic == "virtio"`, `mac == 52:54:00:12:34:57`, `killswitch == 0`. Bis 5 s auf `configured == 1` warten. Dann `dhcp_state == TTOS_NET_DHCP_STATIC`, `ip == 10.0.2.16`, `prefix_len == 24`, `gateway == 10.0.2.2`, `dns == 10.0.2.3`. Bis zu 3 Versuche `ttos_net_ping(10.0.2.2, 2000) ≥ 0`. Danach TCP-Echo wie `tcp <p>` (Banner, 15 Byte Echo). |
| `persist` | `t0`, `socket(TCP)` ≥ 1 in < 2000 ms (keine Rückfrage), `bind(7778)`, `listen`, `ttos_log("TTOS_NET_PROBE_IN port=7778")`, `accept(h, &peer, 15000)` ≥ 1 (sonst FAIL „dauerhafte Regel fehlt“), `peer.addr == 10.0.2.2`, `recv` (≤ 3000 ms) beginnt mit `probe\n`, beide schließen. |

**`/share/python/selftest.py`:** neu Prüfung **17 `clipboard`**: `ttos.clipboard_set("py-clip \u00e4")`, `ttos.clipboard_get() == "py-clip \u00e4"`. `tt_ui.clipboard_set("x")`, `tt_ui.clipboard_get() == "x"`. `w = tt_ui.Window("c", 200, 100)`, `i = w.add_input()`, `i.set_text("abc")`, `i.copy()`, `ttos.clipboard_get() == "abc"`. `j = w.add_input(y=40)`, `j.paste() == 3`, `j.get_text() == "abc"`. `w.close()`, `ttos.clipboard_clear()`, `ttos.clipboard_get() == ""`. Ausgabe `[py] 17 clipboard ok`.

**`/share/js/selftest.js`:** neu Prüfung **19 `clipboard`**: dieselben Schritte in JS (`ttos.clipboard_*`, `tt_ui.clipboard_*`, `Widget.copy/paste`). Ausgabe `[js] 19 clipboard ok`.

(Die Quelltexte enthalten `ä` nur als Escape `\u00e4`, §0.4.5.)

### 11.5 `fpustress`

unverändert (Rev 5 §11.5).

### 11.6 Manuelle Checkliste (nach bestandenem `--test`)

Offene Punkte aus Rev 6 §11.6 bleiben. **Neu in M7a** (mit `--run`):
- [ ] `[TT]` → `Herunterfahren...` → Dialog → QEMU-Fenster schließt sich. `Neustart...` startet neu.
- [ ] QEMU-Menü „Machine > Power Down“ (ACPI) schaltet TTOS sauber aus.
- [ ] `python /share/python/examples/portscan.py 10.0.2.2 80` → Popup mit drei Knöpfen → `Immer erlauben`. Nach einem Neustart (entsperrt) läuft der Scan ohne Popup. TT-Settings > Sicherheit zeigt den Eintrag `python`, `Entfernen` stellt das Popup wieder her.
- [ ] TT-Sec Firewall: Regel `ein/erlauben/tcp/8000/app=python` mit `dauerhaft` → nach einem Neustart noch vorhanden.
- [ ] TT-Settings > Netzwerk: `Statisch 10.0.2.20/24, 10.0.2.2, 10.0.2.3`, `dauerhaft` → Neustart → Netz-Widget zeigt `10.0.2.20`. Zurück auf DHCP.
- [ ] Tresor in TT-Files einrichten, Datei anlegen, sperren → Öffnen meldet `gesperrt`. Entsperren mit falschem Passwort → Toast. TT-Term `vault` zeigt den Zustand.
- [ ] TT-Code: Zeile mit Ctrl+C kopieren, in TT-AI mit Ctrl+V einfügen. TT-Term Ctrl+Shift+V. `python /share/python/examples/clip.py` zeigt die Ablage ohne Popup (Terminal fokussiert).
- [ ] Datei mit Umlauten in TT-Code öffnen: `äöüß€` werden korrekt angezeigt, Cursor springt über ganze Zeichen.
- [ ] TT-Monitor zeigt die FPS-Zeile. Ruhender Desktop: 0 FPS.
- [ ] `--run --virtio`: Netz läuft über `virtio`.
- [ ] Stealth-Boot und Herunterfahren: Bildschirm wird schwarz, QEMU beendet sich.

### 11.7 Release-Smoke (neu, normativ, Owner kernel_core)

1. Frisches, genulltes `B/release/ttfs-smoke.img` (16 MiB wie die anderen Images).
2. QEMU:

```text
qemu-system-x86_64 -M pc -m 512M -cpu qemu64,+smep,+smap -cdrom B/release/ttos-1.0-release.iso \
  -drive file=B/release/ttfs-smoke.img,format=raw,if=ide,index=0 \
  -serial file:B/release/serial-smoke.log \
  -netdev user,id=net0 -device e1000,netdev=net0,mac=52:54:00:12:34:56 \
  -monitor tcp:127.0.0.1:<mon_port>,server=on,wait=off \
  -rtc base=localtime -vga std -display none -no-reboot
```

3. Warten auf `TTOS_DESKTOP_READY` (höchstens 120 s), dann 2 s.
4. Verbindung zum Monitor, Banner lesen, `system_powerdown\n` senden.
5. Warten, bis QEMU sich selbst beendet (höchstens 45 s), Exit-Code 0.
6. **Marker (Reihenfolge):** `TTOS_BUILD kind=release` · `TTOS_CPU` · `TTOS_INITRD_OK` · `TTOS_TTFS_FORMAT reason=empty` · `TTOS_TTFS_OK mode=normal disk=1 unlocked=0` · `TTOS_SANDBOX_OK` · `TTOS_CRYPTO_OK` · `TTOS_ACPI_OK` · `TTOS_NET_OK nic=e1000` · `TTOS_FPU_OK` · `TTOS_SCHED_OK` · `TTOS_WM_OK` · `TTOS_BOOT_OK` · `TTOS_DESKTOP_READY` · `TTOS_SHUTDOWN action=poweroff reason=button` · `TTOS_ZERO_TRACE ok` · `TTOS_POWEROFF method=acpi`.
7. **Verboten:** `selftest`, `TTOS_PROC_SPAWN`, `TTOS_PROC_PREGRANT`, `TTOS_TESTTOKEN`, `TTOS_TTFS_UNLOCK`, `TTOS_USER_`, `TTOS_PANIC`, `CPU EXCEPTION`, `TTOS_POWEROFF_FAIL`, `TTOS_POWEROFF method=fallback`. `TTOS_COM2_NONE` ist erlaubt.

---

## 12. Ownership

### 12.1 FROZEN (nur der Architekt ändert)

| Datei | Umfang | M7a |
|---|---|---|
| `kernel/include/ttos/abi/syscall.h` | komplett | **ändert sched_abi wörtlich** (§10.9: Nr. 28, `TTOS_CLIP_*`) |
| `kernel/include/ttos/abi/caps.h` | komplett | **ändert sched_abi wörtlich** (§10.9: `CLIPBOARD`, `ALL_DEFINED`) |
| `kernel/include/ttos/abi/net.h` | komplett | **ändert sched_abi wörtlich** (§10.9: `DHCP_STATIC`, Kommentar `nic`) |
| `kernel/include/ttos/abi/{types,fs,proc,win}.h` | komplett | unverändert |
| `kernel/include/ttos/abi/kernel_rust.h` | komplett | **ändert rust_drivers wörtlich** (§8.8) |
| `kernel/proc/proc.hpp` | komplett | **ändert sched_abi wörtlich** (§10.9) |
| `kernel/fs/vfs.hpp` | komplett | **ändert rust_drivers wörtlich** (§10.9: Tresor) |
| **`kernel/fs/sbdb.hpp`** | komplett | **neu, legt rust_drivers wörtlich an** (§10.9) |
| **`kernel/power/power.hpp`** | komplett | **neu, legt kernel_core wörtlich an** (§10.9) |
| `kernel/gui/wm.hpp`, `kernel/gui/ui.hpp` | komplett | **ändert wm wörtlich** (§10.9) |
| `userspace/tt_ui/include/tt_ui.h` | komplett | **ändert wm wörtlich** (§10.9) |
| `userspace/libttos/include/ttos.h` | komplett | **ändert kernel_core wörtlich** (§10.9) |
| `kernel/mm/address_space.hpp`, `kernel/fs/initrd.hpp`, `kernel/apps/registry.hpp`, `kernel/drivers/rtc.hpp` | komplett | unverändert |
| `kernel/drivers/keyboard.hpp` | FROZEN-Teile | unverändert |
| `kernel/arch/x86_64/idt.hpp` | `InterruptFrame`, `IrqHandlerFn`, öffentliche Methoden | unverändert |
| `userspace/runtimes/quickjs/port/qjs_port.h`, `…/ts_strip.h` | komplett | unverändert |
| `scripts/build_micropython.py`, `scripts/build_quickjs.py` (`build_objects`), `scripts/vendor_crates.py` (`verify_offline`) | Signaturen | unverändert |
| `rust_modules/Cargo.toml`, `rust_modules/.cargo/config.toml`, `Cargo.lock`, `vendor/` | Inhalt | unverändert |
| `docs/**`, `PLAN.md`, diese Datei, Archive Rev 5 und Rev 6 | komplett | – |

### 12.2 Schreibrechte pro Worker (exklusiv)

**kernel_core**
- `boot/**` (dritter Menüeintrag), `Makefile` (Ziel `release`), `scripts/**` außer `fetch_runtimes.py`, `build_micropython.py`, `build_quickjs.py`, `vendor_crates.py` (insbesondere `build_iso.py`: Release-Modus, Harness)
- `kernel/main.cpp`, `kernel/linker.ld`, `kernel/include/limine.h`, `kernel/rust_glue.cpp` (+ `ttos_k_unix_time`), `kernel/cxxrt.cpp`
- `kernel/arch/x86_64/{boot.asm,gdt.hpp,gdt.cpp,io.hpp}` (+ User-Access-Fenster)
- `kernel/mm/**` außer `address_space.hpp` (+ SMAP, Wipe)
- `kernel/drivers/{serial,timer,keyboard,rtc,ata,pci,e1000}.{hpp,cpp}` (FROZEN-Teile ausgenommen), **neu `kernel/drivers/{acpi,virtio_net,nic}.{hpp,cpp}`**
- **neu `kernel/power/**`** (`power.hpp` nur wörtlich nach §10.9)
- `userspace/libttos/**` außer `include/math.h`, `src/math/**` (inkl. `ttos.h` nur nach §10.9)

**sched_abi**
- `kernel/arch/x86_64/{idt.hpp,idt.cpp,interrupts.asm}` (`idt.hpp` nur nicht-FROZEN-Teile)
- `kernel/proc/**` (`proc.hpp` nur §10.9), `kernel/syscall/**` (neu u. a. `sys_clip.cpp`, SMAP in `usercopy.cpp`), `kernel/fs/initrd.cpp`
- `kernel/include/ttos/abi/{syscall,caps,net}.h` nur nach §10.9
- `userspace/runtimes/**` außer `quickjs/port/mod_tt_ui.c` und `quickjs/port/ts_strip.{h,c}` (inkl. beider `app.manifest`), `runtimes.lock` außer `crate:`-Zeilen
- `scripts/fetch_runtimes.py`, `scripts/build_micropython.py`, `scripts/build_quickjs.py`

**rust_drivers**
- `rust_modules/**` außer `Cargo.toml`, `Cargo.lock`, `.cargo/`, `vendor/` (in M7a unverändert)
- `kernel/fs/vfs.cpp`, `kernel/fs/vfs.hpp` nur nach §10.9, **neu `kernel/fs/{sbdb.hpp,sbdb.cpp,fs_selftest.cpp}`** (`sbdb.hpp` nur wörtlich)
- `kernel/include/ttos/abi/kernel_rust.h` nur nach §8.8
- `scripts/vendor_crates.py`, `userspace/libttos/include/math.h`, `userspace/libttos/src/math/**`, `userspace/apps/mathtest/**`, `userspace/runtimes/quickjs/port/ts_strip.{h,c}`, `userspace/share/js/tests/**`

**wm**
- `kernel/gui/**` (neu u. a. `clipboard.cpp`; `wm.hpp`, `ui.hpp` nur nach §10.9), `kernel/drivers/framebuffer.{hpp,cpp}`
- `userspace/tt_ui/**` (`tt_ui.h` nur nach §10.9), `userspace/apps/uidemo/**`, `userspace/runtimes/quickjs/port/mod_tt_ui.c`

**shell_ui**
- `kernel/apps/**` außer `registry.hpp`
- `userspace/apps/**` außer `mathtest/` und `uidemo/` (inkl. `selftest/app.manifest`)
- `userspace/share/**` außer `share/js/tests/**`

Niemand schreibt in M7a in `userspace/tt_ai/`, `docs/`, `.agents/prompts/`, `agent_pipeline.py`. Neue interne Header sind erlaubt, wenn sie im eigenen Bereich liegen und nur dort eingebunden werden. Ausnahme mit Vertrag: `Timer::uptime_us()` (kernel_core, genutzt von wm), `Vmm::smap_enabled()` u. a. (kernel_core, genutzt von `main.cpp`), `arch_user_access_begin/end` in `io.hpp` (kernel_core, genutzt von sched_abi), `Nic::*` (nur kernel_core).

### 12.3 Abhängigkeiten zur Link-Zeit

| Konsument | benötigt von |
|---|---|
| kernel_core (`main.cpp`, `power.cpp`) | sched_abi (`proc::boot_selftest/selftest_finished/shutdown_all`), rust_drivers (`Sbdb::*`, `Vfs::unlock/lock`, `ttnet_set_ipcfg`, `ttnet_set_killswitch`, `ttos_rust_wipe`), wm (`Wm::shutdown_begin/shutdown_final`, `Compositor`) |
| kernel_core (`acpi.cpp`, `virtio_net.cpp`) | sched_abi (`Idt::register_irq_handler`) |
| sched_abi (Kernel) | kernel_core (`arch_user_access_*`, `as_*`, `Pmm`, `Heap`, `Timer`), rust_drivers (`ttsb_proc_identity`, `ttsb_persist`, `ttsb_can_persist`, `ttcrypto_sha256`, `Vfs`), wm (`Wm::clipboard_*`, `Wm::focused_pid`, `prompt_*`) |
| sched_abi (`python.elf`, `qjs.elf`) | kernel_core (`ttos_clipboard_*`), wm (`ttui_copy/cut/paste/clipboard_*`) |
| rust_drivers | kernel_core (`c_net_driver`, `ttos_k_unix_time`, `c_net_*`, `c_block_*`), sched_abi (Header) |
| wm | kernel_core (`power::request`, `Timer::uptime_us`), rust_drivers (`ttsb_can_persist`, `Vfs::vault_*`), shell_ui (`App::foreground_pid`-Overrides) |
| shell_ui | wm (`Wm::*`, `ui::*`), kernel_core (`power::request`), rust_drivers (`ttsb_db_*`, `Vfs::vault_*`, `ttnet_set/get_ipcfg`), sched_abi (`proc::*`) |

---

## 13. Arbeitspakete M7a

### 13.0 Definition of Done (für alle Pakete)

1. Alle Symbole der Checkliste sind implementiert und signaturgleich mit den FROZEN-Headern.
2. Selbstprüfung (§2.5) für **jede** geänderte oder neue Datei grün, ohne Warnungen aus `-Wall -Wextra` in eigenem Code.
3. Keine Datei außerhalb der eigenen Ownership verändert, außer den wörtlichen FROZEN-Änderungen aus §12.1. Keine weak-Symbole, keine Platzhalter.
4. Die eigenen Marker und Pflichtzeilen werden exakt so geloggt (§3.4, §5.10–§5.12, §6.6, §6.11, §8.5, §8.9, §8.11, §11.3).
5. Kein Regress gegenüber M6 (§0.4.8). Regeln §0.4.11 eingehalten.
6. Abschlussbericht nach §0.4.7.

M5a–M6 sind abgeschlossen. Die dort genannten Symbole bestehen und behalten ihre Signaturen.

### 13.1 `kernel_core`: ACPI/Power, VirtIO-Net, SMAP, Boot, libttos, Release & Harness

1. **Zuerst:** `ttos.h` nach §10.9 ändern, `kernel/power/power.hpp` wörtlich anlegen.
2. **SMAP:** `CR4.SMAP` in `Vmm::init`, `Vmm::smap_enabled/smep_enabled/nx_enabled`, `arch_user_access_begin/end` in `boot.asm` + Deklaration in `io.hpp` (§4.5), Zeile `TTOS_CPU`.
3. **ACPI & Power** nach §5.12: `acpi.{hpp,cpp}` (RSDP-Request in `main.cpp`, FADT, `_S5_`, ACPI-Enable, SCI-Handler), `power.cpp` (Ablauf, Power-Off, Reset, Fallbacks), `Pmm::wipe_free`, `Heap::wipe_free`, `Ata::wipe`, `Serial::wipe_com2`.
4. **NIC:** `nic.{hpp,cpp}` mit allen `c_net_*` und `c_net_driver`, `c_net_*` aus `e1000.cpp` entfernen (Verhalten gleich), `E1000::shutdown`, `virtio_net.{hpp,cpp}` nach §5.10.
5. **`Timer::uptime_us()`** (TSC-Kalibrierung, §6.11), `ttos_k_unix_time` in `rust_glue.cpp`.
6. **`main.cpp`:** `TTOS_BUILD`, Cmdline-Tokens §3.3 (inkl. `TTOS_RELEASE`-Behandlung, `ip=`, `nic=`), Boot-Schritte §3.4 (8a, 8b neu, 8d, 8e), Hauptschleife §3.5, Selftest-Ende §3.6.
7. **libttos:** `ttos_clipboard_get/set/clear`.
8. **`boot/limine.conf`** nach §3.2.
9. **`build_iso.py`:** `-DTTOS_RELEASE`, `--release`/`--no-smoke` (§2.9), `--virtio`, `-cpu qemu64,+smep,+smap` überall, Test-Configs A/B (§3.2), Läufe A/B/Stealth mit neuer Stopplogik, Sonde 7778, Image-Hash im Stealth-Lauf, Marker/Pflichtzeilen/Verbote §11.3, Release-Smoke §11.7 (QEMU-Monitor über TCP).
10. **Eigene Prüfung:** C++-Syntaxprüfung aller geänderten Kernel-Dateien (auch `main.cpp` mit `-DTTOS_RELEASE=1`), `nasm_to_gas` + Assemblierung von `boot.asm`, Testprogramm mit den Clipboard-Wrappern in `<TEMP>` linken, `python -m py_compile scripts/build_iso.py`, Host-Selbsttest der Parser-Hilfen in `build_iso.py` (Test-Config-Erzeugung mit allen Tokens, Release-Config-Prüfung, Initrd-Filter) mit einem kleinen Python-Skript in `<TEMP>`.

**Symbole:** `ttos::power::request/pending/poll/acpi_available`, `Acpi::init` (intern), `Nic::*` (intern), `VirtioNet::*` (intern), `c_net_present c_net_link_up c_net_rx c_net_tx c_net_driver`, `ttos_k_unix_time`, `arch_user_access_begin`, `arch_user_access_end`, `Vmm::smap_enabled`, `Timer::uptime_us`, `Pmm::wipe_free`, `Heap::wipe_free`, `Ata::wipe`, `Serial::wipe_com2`, `ttos_clipboard_get/set/clear`, Release-/Harness-Funktionen in `build_iso.py`.

### 13.2 `sched_abi`: ABI-Header, CLIPBOARD, SMAP-Kopien, Identität, Shutdown, Runtimes

1. **Zuerst:** `syscall.h`, `caps.h`, `net.h`, `proc.hpp` wörtlich nach §10.9.
2. **ISR-Stub:** AC löschen (§4.2).
3. **SMAP:** alle User-VA-Zugriffe in `usercopy.cpp` in User-Access-Fenstern. Prüfen (und belegen im Bericht), dass ELF-Loader, Argument-Stack, `WIN_*`, FD-Puffer und Netz-Syscalls keine User-VA außerhalb davon berühren.
4. **Syscall 28** in `kernel/syscall/sys_clip.cpp` nach §4.7 (Fokus-Regel über `Wm::focused_pid`, Cap `CLIPBOARD` über den Prompt-Fluss).
5. **Prompt-Fluss:** Ergebnis 3 → `ttsb_persist` (§9.4).
6. **Proc:** SHA-256-Identität mit Initrd-Cache, `ttsb_proc_identity` vor der Vorab-Freigabe, keine Vorab-Freigabe bei `persist=2`, `selftest_finished`, `shutdown_all` (danach `spawn` → `PERM`).
7. **MicroPython:** `ttos.clipboard_*`, `tt_ui.clipboard_*`, `Widget.copy/cut/paste` (`modtt_ui.c`), Manifest. **QuickJS:** `ttos.clipboard_*` (`mod_ttos.c`), Manifest.
8. **Eigene Prüfung:** Header einzeln (C11 und C++), Kernel-C++-Syntaxprüfung, `interrupts.asm` über `nasm_to_gas`, `build_micropython.py` und `build_quickjs.py` nach `<TEMP>`, Testlink `python.elf`/`qjs.elf` in `<TEMP>`.

**Symbole:** Dispatcher-Eintrag 28, `proc::selftest_finished`, `proc::shutdown_all`, `proc::boot_selftest(const char*)` (neue Semantik), Python `ttos.clipboard_get/set/clear`, `tt_ui.clipboard_get/set`, `Widget.copy/cut/paste`, JS `ttos.clipboard_get/set/clear`.

### 13.3 `rust_drivers`: Tresor, Sandbox-Persistenz, sandbox.db, statische IP, Wipe, Glue

1. **Zuerst:** `kernel_rust.h` nach §8.8, `vfs.hpp` nach §10.9, `sbdb.hpp` wörtlich anlegen.
2. **`abi.rs`** spiegelt alle neuen Typen und Konstanten (inkl. `TTOS_CAP_CLIPBOARD`, `TTOS_CLIP_*`, `TTOS_NET_DHCP_STATIC`).
3. **Sandbox:** Keyword `clipboard`, `ttsb_cap_describe(CLIPBOARD)`, Regel 5b, Identität, `can_persist`, `persist`, `db_*` nach §8.9, Format §8.10.
4. **TTFS:** Tresor nach §5.11 (Block 6, Siegel, Auto-Lock, Altbestand).
5. **net_sec:** NIC-Name aus `c_net_driver`, `ttnet_set/get_ipcfg`, Regel-Flags und Dirty-Kopplung (§8.5).
6. **Wipe** nach §8.11.
7. **`vfs.cpp`:** Tresor-Wrapper, `LOCKED`-Regeln §5.4 Nr. 20, Hook `Sbdb::on_unlock` in `unlock`. **`sbdb.cpp`** und **`fs_selftest.cpp`** nach §8.9.
8. **Eigene Prüfung:** `cargo check` (§2.5), Stack-Prüfung mit `llvm-objdump` (§0.4.11), Host-Tests (`sandbox.db`-Rundlauf mit Fehlerfällen, Tresor-Siegel mit falschem Passwort und manipuliertem Chiffrat, IP-Validierung), Syntaxprüfung `vfs.cpp`, `sbdb.cpp`, `fs_selftest.cpp`.

**Symbole:** alle Funktionen aus §8.8 (A.1b, A.3b, A.5b, A.7), `Vfs::vault_*`, `Sbdb::boot_init/on_unlock/flush_if_dirty/flush/boot_selftest`.

### 13.4 `wm`: Popups, Zwischenablage, Widgets, UTF-8-Font, TT-UI, Power-UI, 60 FPS

1. **Zuerst:** `wm.hpp`, `ui.hpp`, `tt_ui.h` wörtlich nach §10.9.
2. **Popups** nach §6.6 (drei Knöpfe, Tresor-Hinweis, `prompt_state` 3, Log).
3. **Zwischenablage** nach §6.9 (`clipboard.cpp`, `focused_pid`), `LineEdit` (inkl. `secret`) und `TextBuffer` mit Ctrl+C/X/V. Der Unlock-Dialog nutzt `set_secret(true)`.
4. **UTF-8** nach §6.10 (Font-Tabelle Kernel + TT-UI, Dekodierung, Cursor über Codepoints).
5. **TT-UI** nach §7.6 (Input-Tasten, `ttui_copy/cut/paste/clipboard_*`), **JS-`tt_ui`** nach §7.11.
6. **Systemmenü, Power-Dialog, Shutdown-Bildschirm** nach §6.7, `shutdown_begin`/`shutdown_final`.
7. **60 FPS** nach §6.11 (R-FPS1–8, `perf`, `TTOS_DESKTOP_READY`, `TTOS_WM_PERF`).
8. **Eigene Prüfung:** C++-Syntaxprüfung von `kernel/gui/**`, TT-UI-Quellen kompilieren, `mod_tt_ui.c` mit den QuickJS-Port-Flags, ein Host-Test der UTF-8-Dekodierung (ungültige Folgen, Überlangkodierung, abgeschnittene Folge) in `<TEMP>`.

**Symbole:** `Wm::clipboard_get/set/clear/size`, `Wm::focused_pid`, `Wm::show_power_dialog`, `Wm::shutdown_begin`, `Wm::shutdown_final`, `Wm::perf`, `App::foreground_pid` (Standard), `LineEdit::set_secret/secret`, `ttui_copy`, `ttui_cut`, `ttui_paste`, `ttui_clipboard_set`, `ttui_clipboard_get`, JS `tt_ui.clipboard_get/set`, `Widget.copy/cut/paste`.

### 13.5 `shell_ui`: TT-Settings, TT-Files, TT-Sec, TT-Term, Apps, Selftest, nettest

1. **TT-Settings** nach §7.16, **TT-Files-Tresor** nach §7.17 (alle Passwortfelder `set_secret(true)`).
2. **TT-Sec** (Firewall `dauerhaft`, Sandbox-Zeile), **TT-AI** (UTF-8, `[ Code kopieren ]`), **TT-Monitor** (FPS, Treiber), **TT-Code** (Statuszeile), **Spotlight** (Power-Einträge) nach §7.2.
3. **TT-Term:** Befehle §7.3, Ctrl+Shift+C/V, `foreground_pid()`.
4. **Selftest:** `persist=`-Auswertung, Prüfungen 35–37, Manifest mit `clipboard` (§11.4). Prüfungen 1–34 unverändert.
5. **nettest:** Unterprüfungen `static`, `persist`.
6. **Share:** `selftest.py` Prüfung 17, `selftest.js` Prüfung 19, `examples/clip.{py,js}`, `README.txt` (§7.4).
7. **Eigene Prüfung:** C++-Syntaxprüfung der Apps, `selftest` und `nettest` kompilieren, `python -m py_compile` für alle geänderten `.py`, JS-Dateien ASCII ohne Konstrukte aus Rev 5 §7.10.5.

**Symbole:** `main` in `selftest` und `nettest`, geänderte `App`-Methoden von TT-Settings, TT-Files, TT-Sec, TT-Term, TT-AI, TT-Monitor, TT-Code, `TermApp::foreground_pid`, `launcher_query`/`launcher_activate` (Verhalten).

### 13.6 Integrationsreihenfolge

Alle Pakete laufen parallel. Innerhalb der Welle gilt: sched_abi ändert **zuerst** `syscall.h`, `caps.h`, `net.h`, `proc.hpp`. rust_drivers **zuerst** `kernel_rust.h`, `vfs.hpp`, `sbdb.hpp`. wm **zuerst** `wm.hpp`, `ui.hpp`, `tt_ui.h`. kernel_core **zuerst** `ttos.h`, `power.hpp`. Nach der Welle gilt §11.1. Bei Fehlern startet eine **Reparaturwelle** nur mit den betroffenen Ownern und dem Build- bzw. Serial-Log (`serial-test.log`, `serial-test-b.log`, `release/serial-smoke.log`).

### 13.7 Folge-Meilensteine (Vorschau, **nicht** eingefroren, in M7a nicht implementieren)

| Meilenstein | Inhalt | Geplante Schnittstellen |
|---|---|---|
| **M7b Ring-3-Plattform** | **Built-in-Apps nach Ring 3** (schrittweise: TT-Monitor, TT-Files, TT-Code, TT-AI, TT-Settings, TT-Sec, zuletzt TT-Term) als `/bin/tt_<app>.elf` mit eigenen Manifesten. Registry und Dock starten dann Prozesse. TT-UI wird erweitert (Listen/Tabellen, Tabs, Menüs, Scrollbereiche, Mausrad, Fenster-Resize, Datei-Dialog, Textauswahl). **`TTOS_CAP_NET_RAW`** (Bit 10, ASK, Keyword `net_raw`) für Capture und Scanner aus Ring 3. **Promise-basierte JS-Sockets** (`socket.connect_async`, `recv_async`, `accept_async`, …) über Event-Quellen im QuickJS-Loop. **UTF-8-Tastatureingabe** (DE-Umlaute, ß, €). Tresor-Passwort im Popup für Ring-3-Zugriffe. | Syscalls ab 45: `NET_POLL(handles*, events*, n, timeout)` (Bereitschaft mehrerer Sockets), `NET_CAP_START/READ/STOP` (Cap `net_raw`), `NET_SCAN_START/STATUS/RESULTS` (Cap `net_raw`), `NET_FW_LIST/ADD/REMOVE` und `SB_DB_*` (nur Programme mit neuer Cap `sys_admin` und Popup), `POWER(action)` (Cap `sys_admin`), `PROMPT_*` nicht nötig. `qjs_port.h`: `qjs_add_event_source(int64 handle, uint32 events, cb)`, `qjs_remove_event_source`, Loop wartet über `NET_POLL` + `WIN_POLL`. `win.h`: `TTOS_EV_WHEEL`, `TTOS_EV_RESIZE`, `ttos_event_t` mit Unicode-Codepoint. `keyboard.hpp`: `KeyEvent.cp` (uint32). TT-UI-Header-Erweiterung für die neuen Widgets. |
| **M6b TT-AI lokal** | unverändert aus Rev 6 §13.7 | unverändert |

---

## 14. Änderungen & Klarstellungen gegenüber Headern und Docs

| ID | Betrifft | Festlegung |
|---|---|---|
| A1–A53 | wie Rev 3–6 | gelten weiter (Archive Rev 5 §14, Rev 6 §14) |
| A54 | Rev 6 §13.7 (M7 als eine Welle) | aufgeteilt in M7a (diese Revision) und M7b (§13.7) |
| A55 | `syscall.h` Nr. 28 „reserviert“ | jetzt `TTOS_SYS_CLIPBOARD` (§4.7), `TTOS_SYS_COUNT` bleibt 45 |
| A56 | `caps.h` (`ALL_DEFINED` 0x1FF) | neue Cap `TTOS_CAP_CLIPBOARD` (Bit 9), `ALL_DEFINED` 0x3FF, Bit 10 für `NET_RAW` (M7b) reserviert |
| A57 | Rev 6 §7.8, §9.6, §9.7 (Rechte und Regeln nur pro Sitzung) | optional dauerhaft in `/system/sandbox.db` (§8.9, §8.10) |
| A58 | Rev 5 §6.6 (zwei Knöpfe), `wm.hpp` `prompt_state` 0–2 | drei Knöpfe, Zustand 3 = immer erlaubt |
| A59 | `tt_ui.h`/Rev 5 §7.6 (ASCII-Rendering mit Umschreibung) | UTF-8-Font §6.10 |
| A60 | Rev 5 §5.5 (Block 6 Journal reserviert) | Tresor-Kopf (§5.11) |
| A61 | `kernel_rust.h` `ttnet_fw_rule_t._pad0` | jetzt `flags` (`TTNET_FW_F_PERSIST`), Layout unverändert |
| A62 | Rev 6 §5.8 (`c_net_*` in `e1000.cpp`) | in `nic.cpp` (Dispatch E1000/VirtIO) |
| A63 | Rev 6 §11.2 (Harness beendet QEMU nach `TTOS_USER_OK`) | Gast schaltet sich per ACPI selbst aus (§11.2), Timeout 330 s |
| A64 | Rev 6 §3.4 (Boot-Reihenfolge) | neue Schritte 1 (`TTOS_BUILD`), 3 (`TTOS_CPU`), 8a, 8d, 8e |
| A65 | Rev 6 §11.4 „Prüfung 34 immer als letzte Prüfung“ | 34 bleibt die letzte Netz-Prüfung von Lauf A. 35 nutzt kein Netz. 36/37 laufen nur mit `persist=2`. |
| A66 | Rev 6 §7.4 (Selftest-Manifest unverändert) | + `clipboard`. Prüfung 9 (`deny_cap_net`) bleibt gültig. |
| A67 | `docs/SECURITY.md` §1.2 (`Blockieren / Einmal erlauben / Immer erlauben`) | umgesetzt (§6.6) |
| A68 | `docs/SECURITY.md` §1.1 (`CAP_FS_VAULT` „Fragt Benutzer + Passwort“) | M7a: Popup für die Cap + Tresor-Passwort in TT-Files/TT-Settings. Passwort im Popup folgt in M7b. |
| A69 | `docs/TTFS_SPEC.md` §6.3 (Zero-Trace) | umgesetzt nach §9.10 für beide Modi, Grenzen dokumentiert |
| A70 | Rev 5 §9.5 (nur SMEP) | SMEP + SMAP (E15) |
| A71 | `net.h` (`nic` nur `"e1000"`, DHCP-Zustände 0–2) | `"virtio"`, `TTOS_NET_DHCP_STATIC` 3 |
| A72 | `docs/ROADMAP.md` Phase 7 | aufgeteilt in M7a/M7b. Bootzeit-Ziel „< 2 s“ wird nicht automatisch geprüft. |
| A73 | `docs/ARCHITECTURE.md` (AHCI/VirtIO-Block, VirtIO-Tablet) | nicht in M7. ATA PIO bleibt. |
| A74 | Rev 6 §13.7 (Section B `ttos_k_unix_time`, `power.hpp`) | umgesetzt (§8.8, §10.9) |
| A75 | Rev 5 §6.7 (Unlock-Dialog „beim Boot“) | Verhalten unverändert. Im Test entsperrt `testunlock=1` vor `Compositor::init`, der Dialog erscheint dann nicht. |
| A76 | Rev 6 §0.4.10 (rust_drivers braucht einmalig Internet) | entfällt in M7a. Keine Crate-Änderungen. |
| A77 | Rev 5 §9.6 „Release-ISOs (M7) booten nie mit `selftest=1`“ | umgesetzt durch `TTOS_RELEASE` (§9.9) |
| A78 | `ui.hpp` `App` ohne Bezug zu Ring-3-Prozessen | neue virtuelle Methode `foreground_pid()` (Fokus-Regel der Zwischenablage) |
| A79 | §8.9 Glue `flush()` Fehlerbehandlung | maßgeblich ist der letzte Satz des Punkts: `flush()` merkt sich einen Fehlschlag und versucht es über `flush_if_dirty` erneut, bis ein Schreiben gelingt |