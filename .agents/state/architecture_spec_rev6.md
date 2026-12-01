# TTOS 1.0 – Architektur-Spezifikation (Interface-Vertrag)

**Revision 6 · Stand 2026-11-28 · Owner: System-Architekt · Gültig für Meilenstein M6 „Netz & Security“ (Roadmap Phase 6)**

> Verbindlich für Orchestrator und alle Worker. Rangfolge bei Widersprüchen:
> (1) diese Spec → (2) FROZEN-Header (§12.1) → (3) Archiv Rev 5 (`.agents/state/architecture_spec_rev5.md`) → (4) `docs/*.md` → (5) `PLAN.md`.
> Rev 6 ersetzt Rev 5. **Alle Verträge aus Rev 5 (M5c) gelten weiter**, soweit Rev 6 sie nicht ausdrücklich ändert (Liste: §14, A35 ff.). Der M5c-Code ist der Ist-Stand und darf nicht regressieren.
> Abschnitte, die hier nur mit „unverändert (Rev 5 §x)“ stehen, gelten **wörtlich** wie im Archiv `.agents/state/architecture_spec_rev5.md`. Wer an solchen Teilen arbeitet, liest dort nach.
> Die Abschnittsnummern §4.3, §4.4, §5.4, §5.6, §6, §6.4, §7, §7.6 und §10 werden von FROZEN-Headern zitiert und bleiben stabil. Neue Abschnitte: §2.8, §4.6, §5.8, §5.9, §6.8, §7.12–§7.15, §8.4–§8.7, §9.7, §9.8, §10.8.
> Die `tasks.json` aus der M5c-Welle ist **veraltet**. Der Orchestrator ersetzt sie nach §0.3.

---

## 0. Lagebild & Auftrag

### 0.1 Ist-Stand (am 28.11.2026 im Repository geprüft)

| Bereich | Stand |
|---|---|
| M5c komplett: QuickJS 2025-04-26 (`/bin/qjs.elf`), TS-Stripper, JS-`tt_ui`, MicroPython mit `json`/`re`/`io`, libttos-Datei-Streams, Zeitfunktionen | implementiert und **abgenommen**: `python scripts/build_iso.py --test` besteht normal und `--stealth` (Vorgabe des Auftrags; `build/serial-test.log` belegt den Stealth-Lauf mit `[selftest] 1–25 ok`, `[py] 1–16 ok`, `[js] 1–18 ok`, `[ts] 1–10 ok`, `TTOS_USER_OK`, Initrd `files=49`) |
| `userspace/runtimes/runtimes.lock` | `micropython 1.24.1 sha256=a291…40ad`, `quickjs 2025-04-26 sha256=2f20…83bf`. Parser in `fetch_runtimes.py` verlangt **genau 3 Felder** pro Zeile. |
| Rust-Build | `build_iso.py` ruft `rustc` direkt auf `rust_modules/lib.rs` auf (ein Crate, keine Abhängigkeiten). `rust_modules/net_sec/` ist **leer**. Module: `abi klog crypto sandbox ttfs`. |
| Toolchain | `rustc`/`cargo` 1.102.0-nightly (Standard-Toolchain `nightly-x86_64-pc-windows-gnu`), Target `x86_64-unknown-none` installiert. Im Cargo-Cache liegen `bitflags`, `byteorder`, `cfg-if`, **kein `smoltcp`**. LLVM unter `C:\Program Files\LLVM\bin`, QEMU unter `C:\Program Files\qemu`, Python 3. **Kein WSL**, kein `make`, kein `nasm`, kein `xorriso`. |
| Treiber | `serial` (nur COM1 0x3F8, nur Senden), `timer`, `keyboard`, `rtc`, `ata`, `framebuffer`. **Kein PCI, kein NIC, kein COM2.** |
| IRQs | `Idt::register_irq_handler` trägt nur den Handler ein, **demaskiert nicht**. PIC-Maske nach `remap_pic`: nur IRQ 0, 1, 2, 12 offen. |
| Sandbox | `ttsb_check` Regel 4 verweigert `NET` und `FS_SYSTEM` hart. Die Vorab-Freigabe im Selftest-Modus nimmt beide aus. `ttsb_cap_describe(NET)` = „Netzwerkzugriff (ab Phase 6)“. |
| Selftest | Prüfung 9 `deny_cap_net` erwartet `cap_request(TTOS_CAP_NET) == PERM` (Selftest-Manifest deklariert `net` nicht). |
| Top-Bar | Badge `FW: --` (62 px) als Platzhalter, `[AI]`-Knopf öffnet Spotlight. |
| Spotlight | `LaunchKind::ASSISTANT` existiert bereits (Zeile „TT-AI fragen“ → `util::enqueue_ai_query` + `Wm::launch("ai")`). |
| TT-Sec | Tabs `Sandbox`, `Hash`, `Hex` (Viewer), `Firewall` (Platzhalter). Rust-Krypto: SHA-256, HMAC, PBKDF2, ChaCha20(-Poly1305) intern, **kein BLAKE3**. |
| TT-AI | Offline-Regelmodus, Banner „LLM folgt in Phase 6“. |
| Syscalls | 0–27, Nr. 28 reserviert (`CLIPBOARD`, M7) → `NOSYS`, `TTOS_SYS_COUNT` = 28. `ttos.h` hat Roh-Stubs bis `ttos_syscall5`. |
| `agent_pipeline.py` | Build-Schritt ruft `wsl make` auf (§0.5 P11). |

### 0.2 Ziel von M6

Nach M6 ist TTOS eine vernetzte Security-Workstation:

- Ein **E1000-Treiber** (C++) bringt die Netzwerkkarte von QEMU in Betrieb. Ein **TCP/IP-Stack in Rust** (`net_sec` auf Basis des **gepinnten, vendorten `smoltcp` 0.12.0**) holt sich per DHCP eine Adresse und bietet TCP, UDP, ICMP-Echo und DNS.
- Die **Kernel-Firewall** in `net_sec` blockiert eingehend alles (**Default-Deny**), außer Antworten auf eigene Verbindungen und Regeln, die an einen Prozess (App-Name, optional PID) gebunden sind. Ausgehend dürfen nur Prozesse mit der Berechtigung `net` (Popup) ins Netz, Block-Regeln greifen pro App.
- Ein **Network-Kill-Switch** kappt mit einem Klick im Top-Bar-Menü sofort jeden Verkehr auf Kernel-Ebene (auch die KI-Bridge). Ring 3 kann ihn nur **einschalten**.
- Die Top-Bar zeigt ein **Live-Traffic-Widget** (Status-Punkt, Upload/Download pro Sekunde).
- **Socket-Syscalls ab Nr. 29**, libttos-Wrapper, ein Python-Modul **`socket`** (CPython-Teilmenge) und ein synchrones JS-Modul **`socket`** für `qjs`.
- **TT-Sec** bekommt die Tabs Verbindungen, Firewall, Port-Scanner, Packet-Sniffer (Hex/ASCII), Hex-Editor und Crypto (SHA-256, BLAKE3, ChaCha20).
- **TT-AI** spricht über **COM2** mit einer Host-Bridge (`scripts/ai_bridge.py` → z. B. Ollama). Die Spotlight-Leiste (`Alt+Space`) leitet Fragen an TT-AI weiter, Ring-3-Programme erreichen die Bridge über `AI_ASK`.
- Der automatische QEMU-Test nutzt eine E1000-Karte mit User-Mode-Netz (slirp) und prüft DHCP, Ping zum Gateway, TCP und UDP zum Host, die Inbound-Firewall, Python- und JS-Sockets, die KI-Bridge und den Kill-Switch.

Abnahme: §11. `python scripts/build_iso.py --test` und `--test --stealth` bestehen.

**Entscheidungen:**

| Punkt | Entscheidung | Begründung |
|---|---|---|
| Lokale Mini-LLM-Engine (llama2.c) | **verschoben auf M6b** (§13.7) | Kleinste sinnvolle Modelle haben ≥ 15 MB. TTFS-Dateien sind auf 48 KiB begrenzt, das Volume auf 1 MiB, `READ` kennt keine Offsets, die Initrd wird ganz kopiert. Nötig sind zuerst ein Modell-Container (zweites Limine-Modul, `/models` nur lesend) und ein Syscall für Lesen ab Offset bzw. Datei-Mapping. Das sprengt M6. |
| JS-Modul `socket` | **ja**, synchron (blockiert wie `ttos.sleep_ms`) | Sinnvoll für Skripte (Scanner, HTTP-Abruf). Promise-Integration bräuchte eine Änderung am FROZEN `qjs_port.h` (M7). |
| Sockets als Datei-Deskriptoren | **nein**, eigener Handle-Namensraum | Die FD-Tabelle puffert ganze Dateien (§4.4). Sockets brauchen andere Semantik. Getrennt bleibt `READ/WRITE/CLOSE` unverändert. |
| Ring-3-Zugriff auf Kill-Switch | **nur einschalten** | Ein kompromittiertes Programm darf das Netz nie wieder freigeben. Ausschalten nur durch den Nutzer (Top-Bar, TT-Sec, TT-Settings). |
| Firewall-Regeln | nur über TT-Sec (pid 0), nur für die Sitzung | Ring 3 ändert keine Regeln. Dauerhafte Regeln mit `/system/sandbox.db` in M7. |
| Scanner, Sniffer | nur TT-Sec (Ring 0) | Ring 3 bekommt keine Raw-Sockets (`CAP_NET_RAW` aus `docs/SECURITY.md` → M7). |
| KI-Bridge für Ring 3 | Syscall `AI_ASK` (Cap `net`) | `docs/ARCHITECTURE.md` sieht `sys_ai_query` vor. Die Bridge ist ein externer Kanal, deshalb Cap `net` und Kill-Switch. |
| IPv6, TLS, IP-Fragmente, VirtIO-Net, statische IP | **nicht in M6** | Umfang. VirtIO-Net und statische IP folgen in M7. |
| Netz im Stealth-Modus | aktiv wie im Normal-Modus | Der Test verlangt es. Wer offline booten will, nutzt das neue Cmdline-Token `net=off` (Kill-Switch ab Boot). |

**Nicht Teil von M6** (siehe §13.7): lokales LLM, dauerhafte Rechte, Raw-Sockets für Ring 3, Promise-Sockets in JS, Python `select`/`ssl`, Zwischenablage (Nr. 28 bleibt reserviert).

### 0.3 Regeln für den Orchestrator

1. Gib genau die 5 Schlüssel `kernel_core`, `sched_abi`, `rust_drivers`, `wm`, `shell_ui` aus. Jeder Schlüssel bekommt genau das Paket §13.1 bis §13.5.
2. Jeder Aufgabentext beginnt mit: *„Lies `.agents/state/architecture_spec.md` (Revision 6) vollständig, insbesondere §0.4, §12 und §13.0. Für Abschnitte mit dem Vermerk ‚unverändert (Rev 5 §x)‘ gilt `.agents/state/architecture_spec_rev5.md`. Setze Paket §13.n vollständig um. Keine Rückfragen.“* Danach folgen die Kernpunkte des Pakets, die Ownership-Liste aus §12.2 und die Symbol-Checkliste.
3. Erfinde keine neuen Schnittstellen und verschiebe keine Dateien zwischen Workern.

### 0.4 Regeln für alle Worker (verbindlich)

1. Schreibe nur Dateien aus deiner eigenen Ownership (§12.2). FROZEN-Dateien (§12.1) bleiben unverändert. **Ausnahme:** Die in §12.1 mit „ändert <Worker>“ markierten FROZEN-Header passt genau dieser Worker **als Erstes** in der Welle **wörtlich** nach dieser Spec an (nur die angegebenen Änderungen, sonst nichts). Brauchst du eine Änderung an fremden oder FROZEN-Dateien, notiere sie in `.agents/state/cr_<worker>.md`.
2. Implementiere **jedes** Symbol, das dein Paket nennt (Checkliste §13.n). Verboten: `__attribute__((weak))`, Stubs für Symbole anderer Worker, leere Funktionsrümpfe, „TODO“-Platzhalter.
3. Keine vollständigen Builds nach `build/` während der Welle. Prüfe deinen Code mit der Selbstprüfung aus §2.5, Ausgaben gehen ins Temp-Verzeichnis. Link- und QEMU-Test laufen nach der Welle (§11).
4. C++ im Kernel: keine globalen Objekte mit Konstruktor, keine funktionslokalen `static` mit nichttrivialem Konstruktor, **kein x87/MMX/SSE** (E12), keine Exceptions, kein RTTI.
5. Texte, die Kernel, TT-UI oder Runtimes ausgeben, sind reines **ASCII** (Umlaute als ae/oe/ue/ss). Code-Kommentare auf Englisch.
6. Rückfragen gibt es nicht. Bei Unklarheit wählst du die konservativste Lösung, die zur Spec passt, und notierst sie in `cr_<worker>.md`.
7. Am Ende berichtest du: geänderte Dateien, Ausgabe der Selbstprüfung, offene CRs.
8. **Kein Regress:** Alle M5a–M5c-Funktionen, Marker und Prüfungen (`[selftest] 1–25`, `[py] 1–16`, `[js] 1–18`, `[ts] 1–10`, `mathtest`, `fpustress`) funktionieren unverändert. Insbesondere bleibt Selftest-Prüfung 9 (`deny_cap_net`) gültig, weil das Selftest-Manifest `net` weiterhin **nicht** deklariert (§11.4).
9. **Fremde Dateien für die Selbstprüfung:** Fehlt eine Datei eines anderen Workers (z. B. `abi/net.h`, `kernel_rust.h`-Erweiterung, `vendor/`), wiederhole die Prüfung am Ende deiner Arbeit. Fehlt sie dann noch, notiere das im Bericht. Lege fremde Dateien nie selbst an.
10. **Netzwerkzugriff des Workers:** Nur rust_drivers braucht einmalig Internet (crates.io, §2.8). Alle anderen arbeiten offline.

### 0.5 Hinweise zur Pipeline (für den Nutzer, nicht für Worker)

| ID | Befund | Empfehlung |
|---|---|---|
| P1 | `agent_pipeline.py` überschreibt diese Datei mit der End-Ausgabe des Architekten. Diese Datei **ist** diese End-Ausgabe. Die vollständige Rev 5 liegt als Archiv in `.agents/state/architecture_spec_rev5.md`. | Archiv nicht löschen. |
| P2 | Die `WORKERS[...]["dir"]`-Angaben überschneiden sich. | Maßgeblich ist §12.2. |
| P3 | `worker_template.md` verweist auf „Header aus `include/`“. | Richtig: `kernel/include/ttos/abi/`, `userspace/libttos/include/`, `userspace/tt_ui/include/`, `userspace/runtimes/quickjs/port/`. |
| P4 | Die veraltete `tasks.json` wird nur ersetzt, wenn der Orchestrator durchläuft. | Bricht er ab, die Datei vor `--resume` löschen. |
| P5 | Die Pipeline baut und testet nicht zuverlässig (siehe P11). | Nach der Welle `python scripts/build_iso.py --test` und `--test --stealth` ausführen (§11). |
| P6 | `build/` und `*.iso` sind in Git eingecheckt. | In `.gitignore` aufnehmen (Entscheidung des Nutzers). `rust_modules/vendor/` und `rust_modules/Cargo.lock` **müssen** dagegen eingecheckt werden. |
| P10 | rust_drivers braucht für `scripts/vendor_crates.py` **einmalig Internet** zu `index.crates.io` und `static.crates.io` (§2.8). | Worker mit Netz laufen lassen. Danach ist der Build offline. |
| P11 | Der Build-Schritt der Pipeline ruft `wsl make` auf, WSL ist nicht installiert. Der Schritt scheitert immer. | Ergebnis ignorieren und §11.1 manuell ausführen. (Pipeline-Anpassung ist Sache des Nutzers.) |
| P12 | Der automatische Test öffnet lokal drei TCP/UDP-Ports auf `127.0.0.1` (Echo-Server, KI-Bridge-Attrappe, Inbound-Weiterleitung). | Eine Windows-Firewall-Abfrage für `python.exe`/`qemu-system-x86_64.exe` darf abgelehnt werden: Es wird nur Loopback genutzt. |
| P9 | Die Boot-Zeile im Serial-Log nennt noch „M5a“. | Kosmetisch. kernel_core darf sie in M6 auf „M6“ ändern, kein Marker hängt daran. |

---

## 1. Systemüberblick & Schnittstellen-Matrix

```text
Ring 3   /bin/python.elf            /bin/qjs.elf                 /bin/<prog>.elf (C11), /bin/nettest.elf
         (socket, ttos.net_*)       (socket, ttos.net_*)
            │                          │                                │
         userspace/tt_ui (§7.6) ───────┴────────────────────────────────┤
         userspace/libttos (libc, libm, Streams, ttos_net_*, ttos_ai_ask, §10) ──┘
            │  int 0x80  (§4.4, abi/syscall.h, abi/net.h)                 Userspace-ABI (§10)
════════════╪═════════════════════════════════════════════════════════════════════════════════
Ring 0      ▼
         kernel/syscall   Dispatcher, User-Copy, FD-Tabelle, Prompt-Fluss, sys_net (29–44)   (sched_abi)
         kernel/proc      Scheduler, FPU, Prozesse, ELF, Consoles                          (sched_abi)
         kernel/gui       Window-Server, Top-Bar mit Netz-Widget & Kill-Switch-Menue         (wm)
         kernel/apps      7 Dock-Apps (TT-Sec-Suite, TT-AI-Client), Spotlight-Launcher       (shell_ui)
         kernel/fs        Vfs (vfs.cpp) · Initrd (initrd.cpp)                       (rust_drivers · sched_abi)
            │  extern "C"  (§8, abi/kernel_rust.h, Section A)
         rust_modules     TTFS v2 · Sandbox · Crypto (+BLAKE3) · net_sec (smoltcp, Firewall,
                          DHCP, DNS, Ping, Scanner, Sniffer) · ai_bridge (COM2-Protokoll)   (rust_drivers)
            │  extern "C"  (Section B)
         kernel/mm, drivers   PMM/VMM (+MMIO), Heap, ATA, PIT, KBD, RTC, Serial COM1/COM2,
                              PCI, E1000                                                    (kernel_core)
         kernel/arch/x86_64   GDT/TSS, boot.asm (kernel_core) · IDT, ISR-Stubs, PIC (sched_abi)
════════════════════════════════════════════════════════════════════════════════════════════════
Boot     Limine v8 → kmain (§3)                                                             (kernel_core)
Host     scripts/ai_bridge.py ⇄ QEMU-COM2 (TCP) · slirp 10.0.2.0/24 ⇄ Host-Loopback          (kernel_core)
```

| Grenze | Mechanismus | Vertrag | Dateien |
|---|---|---|---|
| Limine → Kernel | Limine-Requests, `limine.conf` | §3 | `main.cpp`, `boot/limine.conf` |
| ASM ↔ C++ | `extern "C"`, `InterruptFrame` | §4.1, §4.2 | `interrupts.asm`, `boot.asm`, `idt.*`, `gdt.*` |
| Kernel ↔ Ring 3 | `int 0x80`, C11-ABI-Header | §4.4–§4.6, §10 | `abi/{types,syscall,fs,proc,win,caps,net}.h`, `ttos.h` |
| C++ ↔ Rust | `extern "C"`, (ptr, len), `TTOS_ERR_*` | §8 | `abi/kernel_rust.h`, `rust_modules/abi.rs` |
| C++ ↔ C++ (zwischen Workern) | FROZEN-C++-Header | §4.3, §5–§7 | `proc.hpp`, `address_space.hpp`, `initrd.hpp`, `vfs.hpp`, `wm.hpp`, `ui.hpp`, `registry.hpp`, `rtc.hpp`, `keyboard.hpp` |
| Ring-3-Programm ↔ TT-UI / libc | C11-API | §7.6, §10 | `tt_ui.h`, `userspace/libttos/include/**` |
| Python-Skript ↔ System | Module `ttos`, `time`, `tt_ui`, `json`, `re`, `io`, **`socket`** | §7.7, §7.12 | `userspace/runtimes/micropython/port/` |
| JS/TS-Skript ↔ System | Module `ttos`, `tt_ui`, **`socket`**, Globals | §7.9, §7.11, §7.13 | `userspace/runtimes/quickjs/port/` |
| QuickJS-Port intern | C-Funktionen | Rev 5 §7.9.2 | `qjs_port.h` (FROZEN, unverändert) |
| Build ↔ Runtimes/Crates | `build_objects`, `verify_offline`, Cargo | §2.6–§2.8 | `scripts/build_*.py`, `scripts/vendor_crates.py`, `rust_modules/Cargo.toml` |
| **Gast ↔ Host-KI** | Zeilenprotokoll über COM2 | §7.15 | `rust_modules/ai_bridge/`, `scripts/ttai_host.py`, `scripts/ai_bridge.py` |
| **Gast ↔ Test-Harness** | slirp (TCP/UDP-Echo, hostfwd), COM2-Attrappe, Serial-Marker | §11.2 | `scripts/build_iso.py` |

**Welche Sprache wofür (unverändert):** Assembly nur für Einsprünge, Stack-Tausch, `setjmp`. C++ für Kernel-Kern, Treiber (inkl. PCI/E1000/COM2), GUI, Built-in-Apps. **Rust für alles im Kernel, was nicht vertrauenswürdige Bytes parst oder verschlüsselt** – also Ethernet/IP/TCP/UDP/DHCP/DNS (smoltcp + `net_sec`), Firewall-Klassifikation, das COM2-Bridge-Protokoll und die Krypto. C11 für Ring 3. Python und JS/TS für Nutzer-Skripte.

---

## 2. Build- & Toolchain-Vertrag

### 2.1 Kanonischer Build

`python scripts/build_iso.py` ist der **einzige** kanonische Build (Windows nativ, kein WSL). Das `Makefile` delegiert nur.

| Aufruf | Wirkung |
|---|---|
| `python scripts/build_iso.py` | prüft vendorte Crates (§2.8), baut Kernel, **Rust per Cargo**, libttos, TT-UI, alle Programme (neu `nettest.elf`), `python.elf`, `qjs.elf`, `initrd.tar`, `ttos-1.0.iso` |
| `… --run [--stealth]` | Build, dann QEMU interaktiv mit E1000 und COM2-Server (§11.2) |
| `… --test [--stealth]` | Build, Test-ISO, Host-Harness (§11.2), QEMU headless, Marker-Prüfung (§11.3). Exit 0 = bestanden. |
| `… --build-dir <pfad>` | alle Zwischen- und Ausgabedateien in `<pfad>` |

Ausgaben wie Rev 5, zusätzlich `build/rust/` (Cargo-Target-Verzeichnis) und `build/user/nettest.elf`. `build/libttos_rust.a` bleibt der Linker-Eingang.

### 2.2 Flags

- **Kernel C++:** unverändert (`-mno-80387 -mno-mmx -mno-sse -mno-sse2 -mno-red-zone -mcmodel=kernel …`).
- **Rust (neu über Cargo, §2.8):** Edition 2021, Target `x86_64-unknown-none`, `staticlib`, Profil `release` mit `opt-level = 2`, `panic = "abort"`, `codegen-units = 1`, RUSTFLAGS `-C code-model=kernel -C relocation-model=static -C target-feature=-sse,-sse2` (aus `rust_modules/.cargo/config.toml`). Kein `alloc`-Crate (R4). Einzige externe Abhängigkeit: `smoltcp` (+ transitive Crates), vendort.
- **Userspace C, MicroPython, QuickJS, Userspace-Link:** unverändert (Rev 5 §2.2).

### 2.3 NASM-Subset

unverändert (Rev 5 §2.3).

### 2.4 Userspace-Konvention

Wie Rev 5 §2.4. Neu bzw. geändert:

| Quelle | Ziel in `initrd.tar` |
|---|---|
| `userspace/apps/nettest/*.c`, `app.manifest` | `bin/nettest.elf`, `bin/nettest.manifest` |
| `userspace/runtimes/micropython/app.manifest` | `bin/python.manifest` (Caps um `net` erweitert, §7.4) |
| `userspace/runtimes/quickjs/app.manifest` | `bin/qjs.manifest` (Caps um `net` erweitert) |
| `userspace/share/**` | `share/**` (neu: `python/net_selftest.py`, `python/examples/{portscan,http_get,tcp_server,ai_frage}.py`, `js/net_selftest.js`, `js/examples/{portscan,ai_frage}.js`) |

Erwartet nach M6: etwa 58 Initrd-Einträge (Grenze 256).

### 2.5 Selbstprüfung pro Worker (schreibt nichts nach `build/`)

Wie Rev 5 §2.5, mit dieser Änderung für Rust:

```text
Rust   : cd rust_modules && cargo check --frozen --release --target x86_64-unknown-none --target-dir <TEMP>/rs
         (cwd MUSS rust_modules sein, damit rust_modules/.cargo/config.toml gilt)
Crates : python scripts/vendor_crates.py --verify                       (alle; prüft Lock + Vendor offline)
Py-Syn : python -m py_compile <datei.py>                                (auch scripts/*.py)
```

### 2.6 MicroPython-Vendoring

unverändert (Rev 5 §2.6).

### 2.7 QuickJS-Vendoring

unverändert (Rev 5 §2.7).

### 2.8 Cargo-Workspace & vendorte Crates (neu, Owner rust_drivers)

**Dateien (alle eingecheckt):**

| Pfad | Inhalt |
|---|---|
| `rust_modules/Cargo.toml` | Workspace-Root **und** einziges Paket `ttos_rust` (siehe unten) |
| `rust_modules/Cargo.lock` | von Cargo erzeugt, danach nur über §2.8-Ablauf geändert |
| `rust_modules/.cargo/config.toml` | Quellenersatz auf `vendor/`, Offline, RUSTFLAGS |
| `rust_modules/vendor/<name>-<version>/` | `cargo vendor --versioned-dirs`, **unverändert** (inklusive `.cargo-checksum.json`) |
| `rust_modules/lib.rs` | Crate-Wurzel wie bisher, Module jetzt `abi klog crypto sandbox ttfs net_sec ai_bridge` |

**`rust_modules/Cargo.toml` (normativ):**

```toml
[workspace]
resolver = "2"
members = ["."]

[package]
name = "ttos_rust"
version = "1.0.0"
edition = "2021"
publish = false

[lib]
path = "lib.rs"
crate-type = ["staticlib"]

[dependencies]
smoltcp = { version = "=0.12.0", default-features = false, features = [
    "medium-ethernet", "proto-ipv4", "proto-dns",
    "socket-tcp", "socket-udp", "socket-icmp", "socket-dhcpv4", "socket-dns",
] }

[profile.release]
opt-level = 2
panic = "abort"
codegen-units = 1
debug = false
lto = false
overflow-checks = false

[profile.dev]
panic = "abort"
```

**`rust_modules/.cargo/config.toml` (normativ):**

```toml
[source.crates-io]
replace-with = "vendored-sources"

[source.vendored-sources]
directory = "vendor"

[net]
offline = true

[target.x86_64-unknown-none]
rustflags = ["-C", "code-model=kernel", "-C", "relocation-model=static", "-C", "target-feature=-sse,-sse2"]
```

Hinweis: Cargo liest `.cargo/config.toml` relativ zum **Arbeitsverzeichnis**. Build und Selbstprüfung laufen deshalb mit `cwd = rust_modules`. Das Vendoring-Skript läuft dagegen mit `cwd = Repo-Root` (dort gibt es keine `.cargo/`), damit Cargo online auflösen kann.

**Hash-Pinning in `userspace/runtimes/runtimes.lock`:** Pro Registry-Crate aus `Cargo.lock` eine Zeile im **bestehenden 3-Feld-Format**:

```text
crate:<name> <version> sha256=<hex>
```

`<hex>` ist die SHA-256 der `.crate`-Datei. Sie ist identisch mit `checksum` in `Cargo.lock` und mit `"package"` in `vendor/<name>-<version>/.cargo-checksum.json`. Erwartet sind `crate:smoltcp 0.12.0` und die transitiven Crates (u. a. `managed`, `heapless`, `hash32`, `stable_deref_trait`, `byteorder`, `bitflags`, `cfg-if`). Deren genaue Versionen legt `Cargo.lock` beim ersten Vendoring fest. Danach ändern sie sich nur über eine Spec-Revision. `fetch_runtimes.py` (sched_abi) liest diese Zeilen mit (3 Felder, Name `crate:…`) und ignoriert sie. rust_drivers darf in `runtimes.lock` **nur** Zeilen anhängen, die mit `crate:` beginnen, und keine fremde Zeile ändern.

**`scripts/vendor_crates.py`** (neu, Owner rust_drivers, FROZEN-Signatur von `verify_offline`):

- `python scripts/vendor_crates.py` (einziger Schritt mit Netz, manuell):
  1. `cwd = Repo-Root`. Fehlt `rust_modules/Cargo.lock`: `cargo generate-lockfile --manifest-path rust_modules/Cargo.toml`.
  2. `cargo vendor --locked --versioned-dirs --manifest-path rust_modules/Cargo.toml rust_modules/vendor` (Zielverzeichnis vorher leeren).
  3. Für jedes Registry-Paket aus `Cargo.lock`: Fehlt die `crate:`-Zeile, wird sie angehängt (`TOFU: hash recorded crate:<name>`). Weicht sie ab: Exit 1.
  4. Danach `verify_offline` ausführen. Exit 0 = Erfolg.
- `python scripts/vendor_crates.py --verify`: nur `verify_offline`, offline, Exit 0/1.

```python
def verify_offline(rust_dir: Path, lock_file: Path) -> list[tuple[str, str]]:
    """Check that rust_dir/Cargo.lock, rust_dir/vendor/ and the crate: lines of lock_file agree.

    rust_dir  : <repo>/rust_modules
    lock_file : <repo>/userspace/runtimes/runtimes.lock
    returns   : sorted list of (name, version) of all vendored registry crates
    raises    : RuntimeError with a one-line hint, e.g.
                "Rust-Crates fehlen: python scripts/vendor_crates.py ausfuehren (einmalig mit Internet)"
                "Rust-Crate-Hash weicht ab: crate:<name> <version>"
    Checks per registry package of Cargo.lock: vendor/<name>-<version>/ exists, its
    .cargo-checksum.json "package" == Cargo.lock checksum == runtimes.lock sha256.
    Pure Python (json, tomllib or a minimal parser), no network, no cargo invocation.
    """
```

**Build (kernel_core in `build_iso.py`):**

1. `vendor_crates.verify_offline(ROOT/"rust_modules", ROOT/"userspace/runtimes/runtimes.lock")`. Eine `RuntimeError` bricht den Build mit ihrer Meldung ab.
2. `cargo build --frozen --release --target x86_64-unknown-none --target-dir <build>/rust` mit `cwd = rust_modules` (Cargo über `find_tool(["cargo"], [~/.cargo/bin])`).
3. `<build>/rust/x86_64-unknown-none/release/libttos_rust.a` → `<build>/libttos_rust.a` kopieren und wie bisher linken.

Build-Skripte der Crates (`smoltcp`, ggf. `heapless`) laufen auf dem Host-Target der Standard-Toolchain (`x86_64-pc-windows-gnu`, selbstenthaltener MinGW-Linker von rustup). Scheitert das, notiert rust_drivers einen CR mit der Fehlermeldung. Ein Ausweichen auf eine andere smoltcp-Version oder auf Kopien außerhalb von `vendor/` ist ohne Spec-Revision verboten.

---

## 3. Boot-Vertrag

### 3.1 Limine-Requests, 3.2 `boot/limine.conf`

unverändert (Rev 5 §3.1, §3.2). Für die Test-ISO hängt `build_iso.py` an jede `cmdline` ` selftest=1 nettest=<echo_port> aitest=1` an (§11.2).

### 3.3 Kernel-Cmdline

| Token | Bedeutung |
|---|---|
| `mode=normal` / `mode=stealth` | Boot-Modus, Standard `normal` |
| `selftest=1` | startet `/bin/selftest.elf` |
| **`net=off`** | **neu:** Kill-Switch ab Boot aktiv (`ttnet_init(…, killswitch=true)`) |
| **`nettest=<port>`** | **neu:** nur mit `selftest=1` wirksam. Port 1–65535 des Host-Echo-Servers (§11.2). Wird an den Selftest weitergereicht. |
| **`aitest=1`** | **neu:** nur mit `selftest=1` wirksam. Kündigt die KI-Bridge-Attrappe an. Wird weitergereicht. |

Unbekannte oder ungültige Tokens werden ignoriert.

### 3.4 Boot-Reihenfolge in `kmain` (normativ)

| # | Schritt | Marker (Serial, Teilstring) |
|---|---|---|
| 1 | `Serial::init` (COM1), Limine-Revision, Cmdline parsen | – |
| 2 | `Gdt::init`, `Idt::init` | – |
| 3 | `Pmm::init`, `Vmm::init`, `Heap::init` + Prüfung, `arch_enable_sse()` | – |
| 4 | `Rtc::init` | – |
| 5 | `Initrd::init(module)` | `TTOS_INITRD_OK files=<n>` |
| 6 | `Ata::init(stealth)`, `Vfs::init(stealth)` | `TTOS_TTFS_OK mode=… disk=… unlocked=…` |
| 7 | `ttsb_init()` | `TTOS_SANDBOX_OK` |
| **7b** | **`ttcrypto_selftest()`** (loggt selbst, §8.7). `false` → nur Warnung. | **`TTOS_CRYPTO_OK sha256=ok blake3=ok chacha20=ok`** |
| 8 | `Framebuffer::init`, `Timer::init`, `Keyboard::init`, `Cursor::init` | – |
| **8b** | **`Pci::init()`, `E1000::init()`** (§5.8), dann **`ttnet_init(present, mac, net_off)`** | **`TTOS_NET_OK nic=e1000 mac=<mac> irq=<n\|none>`** oder `TTOS_NET_NONE` (Warnung) |
| **8c** | **`Serial::init_com2()`** (§5.9), dann **`ttai_init(present)`** | **`TTOS_COM2_OK`** oder `TTOS_COM2_NONE` (Warnung) |
| 9 | `proc::init()` | `TTOS_FPU_OK mode=fxsave`, `TTOS_SCHED_OK` |
| 10 | `Compositor::init(stealth, heap_ok)` | `TTOS_WM_OK windows=16 apps=7` |
| 11 | `Idt::enable_interrupts()` | `TTOS_BOOT_OK` |
| 12 | wenn `selftest=1`: **`proc::boot_selftest(args)`**. `args` = die vorhandenen Tokens `nettest=<port>` und `aitest=1` in dieser Reihenfolge, durch ein Leerzeichen getrennt, oder `nullptr`. | `TTOS_PROC_SPAWN pid=1 name=selftest`, danach `TTOS_USER_OK` |
| 13 | Hauptschleife (§3.5) | – |

### 3.5 Hauptschleife von pid 0

1. `Cursor::poll_and_update()`
2. Alle `Keyboard::poll_event` an `Compositor::handle_key_event`
3. **`ttnet_poll()`** (neu)
4. **`ttai_poll()`** (neu)
5. `Compositor::tick_and_render()`
6. `proc::idle()` (einziger Safe-Point, §4.3)

---

## 4. CPU, Interrupts, Ausführungsmodell, Syscall-ABI

### 4.1 GDT/TSS

unverändert (Rev 5 §4.1).

### 4.2 IDT & ISR-Stub-Vertrag (Owner sched_abi)

Wie Rev 5 §4.2. **Neu (normativ, Signatur in `idt.hpp` unverändert):**
- `Idt::register_irq_handler(irq, handler)` trägt den Handler ein **und demaskiert** die Leitung im PIC. Bei `irq ≥ 8` bleibt die Kaskade (IRQ 2) offen. `irq ≥ 16` → keine Wirkung.
- EOI: für IRQ ≥ 8 an Slave und Master, sonst an den Master. Die Spurious-Prüfung (IRQ 7/15) bleibt.
- Ein IRQ ohne registrierten Handler wird nur quittiert.

### 4.3 Ausführungsmodell (normativ, zitiert von `proc.hpp` und `kernel_rust.h`)

E1–E5, E9, E12 unverändert (Rev 5 §4.3). Geändert bzw. neu:

- **E6 Scheduling-Politik**, Schritt 2: pid 0 wird gewählt, wenn es in `idle()` steht **und** mindestens eine Bedingung gilt: **ein IRQ außer IRQ 0 (Timer) seit dem letzten Lauf von pid 0** (bisher: nur Tastatur/Maus; jetzt auch NIC und COM2), oder pid 0 lief seit ≥ 16 ms nicht, oder kein User-Task ist READY. Die übrigen Schritte bleiben.
- **E7 Blockieren = Neustart:** wie bisher. Der Neustart-Kontext wird erweitert um `net_started` (bool, für Syscalls mit „erstem Aufruf“: `NET_RESOLVE`, `NET_PING`, `AI_ASK`) und `ai_req_id` (int32). Beides ist sched_abi-intern (`proc.hpp` ändert sich dafür nicht).
- **E8 Abbau beim Ende eines Prozesses**, neue Reihenfolge:
  1. ZOMBIE, aus der Run-Queue. 2. ggf. `as_activate(nullptr)`. 3. ggf. `fpu_owner = nullptr`. 4. FDs schließen. 5. `as_destroy`. 6. `Wm::proc_exited(pid)`. **7. `ttnet_proc_exited(pid)`** (schließt alle Sockets hart, verwirft Ping/DNS). **8. Läuft ein `AI_ASK` dieses Prozesses: `ttai_cancel(ai_req_id)`.** 9. `ttsb_proc_unregister(pid)`. 10. `console_release`. 11. Kinder an pid 0. 12. `TTOS_PROC_EXIT pid=<n> code=<c>`.
- **E10 IRQ-Kontext:** Neue Handler: E1000 (quittiert `ICR`, zählt) und COM2 (SPSC-Ringe RX/TX, §5.9). Weiterhin keine Aufrufe von `proc`, `Wm`, `Vfs`, Rust, `kmalloc`.
- **E11 Dauer von Syscalls:** Netz-Syscalls kopieren ≤ `TTOS_NET_IO_MAX` (8 KiB) bzw. ≤ 16 KiB (`AI_ASK`). Ein `ttnet_poll` verarbeitet ≤ 32 empfangene und ≤ 32 gesendete Frames und startet ≤ 8 Scanner-Proben. Ein `ttai_poll` verarbeitet ≤ 4096 Byte.
- **E13 Netzwerk-Ausführungsmodell (neu):**
  1. `net_sec`- und `ai_bridge`-Funktionen laufen nur in pid 0 oder im Syscall-Kontext (E5), **nie** im IRQ. Sie brauchen keine Locks.
  2. Fortschritt: pid 0 ruft in jeder Runde `ttnet_poll()` und `ttai_poll()` auf (§3.5). Zusätzlich ruft jeder Netz-Syscall (29–44) **einmal `ttnet_poll()` vor** seiner Operation auf.
  3. Wartende Netz-Syscalls blockieren nach E7 (Neustart alle ≤ 10 ms). Kommt ein Paket, weckt der NIC-IRQ `hlt` auf, und E6 bringt pid 0 an die Reihe.
  4. Der E1000-Treiber funktioniert auch ohne IRQ (reines Polling, Marker `irq=none`).

### 4.4 Syscall-ABI (Grenze Kernel ↔ Ring 3, `abi/syscall.h` FROZEN, **erweitert in M6**)

Konvention, Legende, Nr. 0–27, FD-Regeln: unverändert (Rev 5 §4.4). Nr. 28 bleibt **reserviert für `CLIPBOARD` (M7)** und liefert `NOSYS`.

**Neu ab Nr. 29** (Details §4.6; Typen aus `abi/net.h`; `h` = Socket-Handle; `to` = Timeout in ms nach §4.6):

| Nr | Syscall | Cap | Blockiert | Ergebnis / Fehler (Kurzform) |
|---|---|---|---|---|
| 29 | `NET_SOCKET(type)` | NET | Prompt | Handle ≥ 1. `type` ∉ {TCP, UDP} → `INVAL`, Grenzen → `LIMIT` |
| 30 | `NET_BIND(h, port)` | NET | Prompt | 0. `port = 0` → ephemer. Belegt → `ADDRINUSE` |
| 31 | `NET_LISTEN(h)` | NET | Prompt | 0. Nur TCP, gebunden, Port ≠ 0 (sonst `INVAL`) |
| 32 | `NET_ACCEPT(h, peer*\|NULL, to)` | NET | ja | neues Handle. `AGAIN`, `TIMEOUT`, `LIMIT` |
| 33 | `NET_CONNECT(h, addr*, to)` | NET | ja | 0. `NETDOWN`, `BLOCKED`, `UNREACH`, `CONNREFUSED`, `TIMEOUT`, `AGAIN` |
| 34 | `NET_SEND(h, buf, len, to)` | NET | ja | Bytes ≥ 1. `NOTCONN`, `CONNRESET`, `NETDOWN`, `TOOBIG` (UDP) |
| 35 | `NET_RECV(h, buf, len, to)` | NET | ja | Bytes ≥ 1, **0 = EOF** (TCP). `AGAIN`, `TIMEOUT`, `CONNRESET` |
| 36 | `NET_SENDTO(h, buf, len, addr*)` | NET | Prompt | Bytes. Nur UDP. `TOOBIG` > 1472, `BLOCKED`, `NETDOWN` |
| 37 | `NET_RECVFROM(h, buf, len, from*\|NULL, to)` | NET | ja | Bytes eines Datagramms (gekürzt auf `len`). Nur UDP. |
| 38 | `NET_CLOSE(h)` | – | – | 0. Fremdes/unbekanntes Handle → `BADF` |
| 39 | `NET_INFO(out*)` | SYSINFO | – | 0, füllt `ttos_net_info_t` |
| 40 | `NET_CONNS(out*, max)` | SYSINFO | – | Anzahl (`max ≤ 32`, sonst `INVAL`), `ttos_net_conn_t[]` |
| 41 | `NET_RESOLVE(name, len, out*, to)` | NET | ja | 0, `out->addr` gesetzt, `port = 0`. `NOENT`, `TIMEOUT`, `NETDOWN` |
| 42 | `NET_PING(addr*, to)` | NET | ja | Laufzeit in ms (≥ 0). `TIMEOUT`, `NETDOWN`, `UNREACH` |
| 43 | `NET_KILLSWITCH(on)` | NET | Prompt | `on = 1` → 0 (aktiviert). `on = 0` → `PERM`. Sonst `INVAL` |
| 44 | `AI_ASK(prompt, plen, out, cap, to)` | NET | ja | Antwort-Bytes (≤ `cap`). `NETDOWN`, `IO`, `TIMEOUT`, `TOOBIG` |
| ≥ 45 | – | – | – | `NOSYS` |

`TTOS_SYS_COUNT` = 45.

### 4.5 Grenze Kernel ↔ User: Speicherzugriffe

unverändert (Rev 5 §4.5). Netz-Datenpuffer > 256 Byte kopiert die Syscall-Schicht über `kmalloc`-Puffer (Stack-Budget 2 KiB).

### 4.6 Netz-Syscalls: Semantik (neu, normativ, Owner sched_abi; Rust-Seite rust_drivers)

**Ablauf jedes Netz-Syscalls (Kernel):**
1. Argumente prüfen und kopieren (§4.5). `ttos_sockaddr_t._pad ≠ 0` → `INVAL`.
2. Capability nach Tabelle §4.4 über den Prompt-Fluss §9.4 (`NET` ist jetzt ASK).
3. `ttnet_poll()`.
4. Rust-Funktion aufrufen (Zuordnung §8.4). Liefert sie `TTOS_ERR_AGAIN` und erlaubt der Timeout Warten: blockieren nach E7 bis zum Deadline (`start_ms + to`), dann `TIMEOUT` (bei `NET_CONNECT` zusätzlich `ttnet_reset(pid, h)`, bei `NET_PING`/`NET_RESOLVE` `ttnet_cancel(pid)`, bei `AI_ASK` `ttai_cancel(id)`).
5. Ergebnis kopieren, zurückgeben.

**Timeouts (`int64 to`):**

| Wert | Bedeutung |
|---|---|
| `0` (`TTOS_NET_NOWAIT`) | nie blockieren, `AGAIN` statt Warten |
| `1 … 600000` | höchstens so viele ms warten, dann `TIMEOUT` |
| `-1` (`TTOS_NET_FOREVER`) | ohne Grenze. **Nur** bei `ACCEPT`, `SEND`, `RECV`, `RECVFROM`. Sonst `INVAL`. |
| anderes | `INVAL` |

`NET_PING`, `NET_RESOLVE`, `AI_ASK` verlangen `to ≥ 1`.

**Handles:** globaler Zähler ab 1, nie wiederverwendet innerhalb einer Sitzung. Rust prüft bei jedem Aufruf, dass das Handle dem `pid` gehört, sonst `BADF`. Grenzen: `TTOS_NET_SOCK_MAX_PROC` = 8 pro Prozess, `TTOS_NET_SOCK_MAX` = 16 systemweit (User-Sockets), sonst `LIMIT`. Handles aus `NET_ACCEPT` zählen mit.

**Einzelne Syscalls:**

- **`NET_SOCKET(type)`**: `TTOS_NET_TCP` oder `TTOS_NET_UDP`. Der neue Socket ist ungebunden.
- **`NET_BIND(h, port)`**: `port = 0` wählt einen freien ephemeren Port (49152–65535, zufälliger Start, dann aufsteigend). Belegt (gleiches Protokoll) → `ADDRINUSE`. Zweites `BIND` → `INVAL`.
- **`NET_LISTEN(h)`**: nur TCP und gebunden mit Port ≠ 0, sonst `INVAL`. Backlog ist 1 (smoltcp-Semantik, §8.5).
- **`NET_ACCEPT(h, peer, to)`**: liefert eine wartende, aufgebaute Verbindung als neues Handle des Aufrufers. `peer` (falls nicht NULL) = Gegenstelle. Ist das Prozesslimit erreicht → `LIMIT`, die Verbindung bleibt wartend. Eingehende Verbindungen erreichen den Socket nur, wenn eine Firewall-Regel sie erlaubt (§9.7).
- **`NET_CONNECT(h, addr, to)`**:
  - TCP: ungebunden → ephemerer Port. Erster Aufruf startet den Aufbau. Weitere Aufrufe (Neustart oder Nutzer mit `to = 0`) liefern `AGAIN`, bis die Verbindung steht (→ 0) oder scheitert. RST während des Aufbaus → `CONNREFUSED`. Läuft schon ein Aufbau zu einer anderen Adresse → `INVAL`. Bereits verbunden → `INVAL`.
  - UDP: setzt die Standard-Gegenstelle und liefert sofort 0.
  - Vorprüfungen in dieser Reihenfolge: Kill-Switch aktiv, kein Link oder keine Adresse → `NETDOWN`. Ziel `0.0.0.0`, `255.255.255.255`, Multicast (224/4) oder Port 0 → `INVAL`. Ziel außerhalb des eigenen Netzes ohne Gateway → `UNREACH`. Ausgehende Firewall-Regel blockiert → `BLOCKED` (§9.7).
- **`NET_SEND(h, buf, len, to)`**: `len` > 8192 wird auf 8192 gekürzt. TCP: ≥ 1 Byte in den Sendepuffer, voll → `AGAIN`/Warten. Nicht verbunden → `NOTCONN`, Verbindung zurückgesetzt → `CONNRESET`, Kill-Switch → `NETDOWN`. UDP: braucht eine Standard-Gegenstelle (sonst `NOTCONN`), `len > 1472` → `TOOBIG`, sendet genau ein Datagramm. `len = 0` → 0.
- **`NET_RECV(h, buf, len, to)`**: TCP: ≥ 1 vorhandenes Byte, **0 = EOF** (FIN empfangen, Puffer leer), `CONNRESET` nach RST. UDP: nächstes Datagramm (bei Standard-Gegenstelle nur von dieser), auf `len` gekürzt, der Rest verfällt.
- **`NET_SENDTO(h, buf, len, addr)`**: nur UDP (TCP → `INVAL`). Ungebunden → ephemerer Port. Prüfungen wie `CONNECT` (Kill-Switch, Ziel, Firewall). `len > 1472` → `TOOBIG`.
- **`NET_RECVFROM(h, buf, len, from, to)`**: nur UDP. `from` = Absender.
- **`NET_CLOSE(h)`**: TCP wird geordnet geschlossen (FIN), der Kernel räumt im Hintergrund auf (§8.5). Das Handle ist sofort ungültig.
- **`NET_INFO(out)`**: Momentaufnahme `ttos_net_info_t`.
- **`NET_CONNS(out, max)`**: alle Sockets (auch Kernel-Sockets für DHCP/DNS und Scanner-Proben, `pid = 0`).
- **`NET_RESOLVE(name, len, out, to)`**: `len` 1–253, Zeichen `[A-Za-z0-9.-]`, sonst `INVAL`. Punktnotation `a.b.c.d` → sofort 0 ohne DNS. Sonst DNS-A-Abfrage an den DNS-Server aus DHCP (kein Server → `NETDOWN`). Keine A-Antwort oder NXDOMAIN → `NOENT`.
- **`NET_PING(addr, to)`**: ICMP-Echo (32 Byte Nutzlast), liefert die Laufzeit in ms. Eine Anfrage pro Prozess gleichzeitig.
- **`NET_KILLSWITCH(on)`**: nur Einschalten (§9.8). Log `TTOS_NET_KILLSWITCH on=1 by=<pid>`.
- **`AI_ASK(prompt, plen, out, cap, to)`**: `plen` 1–4096 (0 → `INVAL`, größer → `TOOBIG`), `cap` 1–16384 (sonst `INVAL`). Ist die Bridge belegt, wartet der Aufruf (Neustart) bis sie frei ist, innerhalb von `to`. Keine Bridge (kein COM2, Host nicht verbunden) oder Kill-Switch → `NETDOWN`. Host meldet Fehler → `IO`. Erfolg: die Antwort (UTF-8, ohne NUL) wird gekürzt auf `cap` kopiert, Rückgabe = kopierte Bytes.

---

## 5. Speicher, Initrd, VFS, TTFS, Treiber

### 5.1 Speicher & Adressräume (`address_space.hpp` FROZEN, Owner kernel_core)

Wie Rev 5 §5.1. **Neu: MMIO-Fenster** des Kernels ab `0xFFFF_C000_0000_0000` (PML4-Index 384), höchstens 16 MiB, Seiten mit `PRESENT|WRITABLE|PCD|PWT|NX`, nur Kernel. `Vmm::map_mmio(uint64_t phys, size_t size) → uint64_t virt` (0 bei Fehler) in `vmm.hpp` (kernel_core, nicht FROZEN) mappt fortlaufend und seitenweise. Weil `as_activate` die PML4-Einträge 256–511 abgleicht, ist das Fenster in jedem Adressraum sichtbar. DMA-Puffer des NIC kommen aus dem PMM und werden über HHDM angesprochen.

### 5.2 Initrd, 5.3 Pfade, 5.5 TTFS, 5.6 Tastatur, 5.7 RTC/Timer/ATA

unverändert (Rev 5 §5.2, §5.3, §5.5, §5.6, §5.7).

### 5.4 VFS-Pfad-API (`vfs.hpp` FROZEN, Owner rust_drivers)

Wie Rev 5 §5.4. Punkt 15 (`strerror`) und `ttos_strerror` (kernel_core) kennen zusätzlich die neuen Codes mit **identischen** Texten:

| Code | Text |
|---|---|
| `NETDOWN` (−23) | `Netzwerk nicht verfuegbar` |
| `CONNREFUSED` (−24) | `Verbindung abgelehnt` |
| `CONNRESET` (−25) | `Verbindung zurueckgesetzt` |
| `NOTCONN` (−26) | `Nicht verbunden` |
| `ADDRINUSE` (−27) | `Port bereits belegt` |
| `UNREACH` (−28) | `Ziel nicht erreichbar` |
| `BLOCKED` (−29) | `Von der Firewall blockiert` |

### 5.8 PCI & E1000 (neu, Owner kernel_core)

**Dateien:** `kernel/drivers/pci.{hpp,cpp}`, `kernel/drivers/e1000.{hpp,cpp}` (intern, nicht FROZEN). `e1000.cpp` definiert die Section-B-Funktionen `c_net_*` (§8.4).

**PCI:**
- Konfigurationsmechanismus #1 (Ports `0xCF8`/`0xCFC`), 32-Bit-Zugriffe.
- Scan: Bus 0–255, Gerät 0–31, Funktion 0. Funktion 1–7 nur, wenn Bit 7 des Header-Typs gesetzt ist. Vendor `0xFFFF` = leer.
- Treffer: Vendor `0x8086`, Device `0x100E` (82540EM, QEMU-Standard) oder `0x100F` (82545EM). Der erste Treffer gewinnt.

**E1000-Initialisierung (`E1000::init() → bool`):**
1. PCI-Command: Memory Space (Bit 1) und Bus Master (Bit 2) setzen, INTx-Disable (Bit 10) löschen.
2. BAR0 muss ein Memory-BAR sein (32 oder 64 Bit). 128 KiB über `Vmm::map_mmio` mappen. Alle Register-Zugriffe sind 32 Bit `volatile`.
3. Reset: `CTRL |= RST` (Bit 26). Warten, bis RST wieder 0 ist, höchstens 100 ms. **Warten nur über `io_wait`-Schleifen (Port 0x80, ca. 1 µs), nicht über Timer-Ticks** (IF = 0 beim Boot). Danach `IMC = 0xFFFFFFFF`, `ICR` lesen.
4. `CTRL |= SLU | ASDE`. MAC aus `RAL0`/`RAH0` (`0x5400`/`0x5404`), wenn `RAH0.AV` gesetzt ist, sonst aus dem EEPROM über `EERD` (`0x14`, Wörter 0–2). `RAL0`/`RAH0` mit `AV` zurückschreiben. `MTA` (`0x5200`–`0x53FC`) nullen.
5. **RX:** 32 Legacy-Deskriptoren (16 B, eine PMM-Seite), Puffer je 2048 B (2 pro PMM-Seite). `RDBAL/RDBAH`, `RDLEN = 512`, `RDH = 0`, `RDT = 31`. `RCTL = EN | BAM | SECRC` (BSIZE 2048, **kein** Promiscuous-Modus).
6. **TX:** 32 Deskriptoren, je ein eigener 2048-B-Puffer. `TDBAL/TDBAH`, `TDLEN = 512`, `TDH = TDT = 0`. `TCTL = EN | PSP | (0x10 << 4) | (0x40 << 12)`, `TIPG = 0x0060200A`.
7. IRQ: Leitung aus Config-Offset `0x3C`. Liegt sie in 1–15: `Idt::register_irq_handler(line, handler)` und `IMS = RXT0 | RXO | RXDMT0 | LSC` (`0xD4`). Sonst nur Polling (`irq=none`).
8. Log: `TTOS_NET_OK nic=e1000 mac=52:54:00:12:34:56 irq=11` (MAC in Kleinbuchstaben mit `:`). Kein Gerät oder Fehler: `TTOS_NET_NONE` (Warnung), Boot läuft weiter.

**IRQ-Handler:** `ICR` lesen (quittiert), Zähler erhöhen. Keine Ringverarbeitung (E10).

**Section B (aufgerufen nur aus Rust, pid 0 oder Syscall):**
- `c_net_rx(buf, cap)`: Deskriptor an der nächsten Position mit gesetztem `DD`? Nein → 0. Fehlerbits gesetzt → Frame verwerfen, Deskriptor recyceln, nächsten prüfen (höchstens 32 pro Aufruf). Länge > `cap` → verwerfen, `TTOS_ERR_TOOBIG`. Sonst kopieren, Status nullen, `RDT` auf diesen Index, Länge zurück (ohne CRC).
- `c_net_tx(frame, len)`: `len` außerhalb 14–1514 → `INVAL`. Nächster TX-Deskriptor noch nicht fertig (`DD` fehlt bei benutztem Deskriptor) → `AGAIN`. Sonst kopieren, `CMD = EOP | IFCS | RS`, `TDT` weiterschalten, 0.
- `c_net_present()`, `c_net_link_up()` (`STATUS.LU`, Bit 1).

### 5.9 COM2-UART (neu, Owner kernel_core)

- `kernel/drivers/serial.{hpp,cpp}` bekommt `Serial::init_com2() → bool` und die Section-B-Funktionen `c_com2_*`. COM1 (Log) bleibt unverändert.
- 16550 an Port `0x2F8`, IRQ 3. Erkennung: Scratch-Register (`+7`) schreiben/lesen mit `0xA5` und `0x5A`, und `LSR ≠ 0xFF`. Fehlt der Port → `TTOS_COM2_NONE`.
- 115200 Baud (Divisor 1), 8N1, FIFO an (`FCR = 0xC7`), `MCR = 0x0B` (DTR, RTS, OUT2), `IER = 0x01` (Empfang).
- Zwei SPSC-Ringe zu je 4096 Byte:
  - **RX:** Produzent IRQ-Handler, Konsument `c_com2_read`. Ist der Ring voll, verwirft der Handler das neue Byte und zählt.
  - **TX:** Produzent `c_com2_write`, Konsument IRQ-Handler bei THRE (je bis zu 16 Byte). Ist der Ring leer, löscht der Handler `IER.THRE`.
- `c_com2_write(buf, len)`: übernimmt so viele Bytes, wie in den Ring passen (Rückgabe), und setzt `IER.THRE` in einem kurzen kritischen Abschnitt mit gesicherten RFLAGS (`pushf; cli … popf`). Das ist die einzige erlaubte `cli`-Stelle außerhalb von IRQ-Handlern. Sie aktiviert Interrupts nie neu, sondern stellt nur den vorigen Zustand wieder her (vereinbar mit E5).
- Log: `TTOS_COM2_OK`.

---

## 6. Window-Server & TT-UI (Owner wm)

### 6.1 Komponenten, 6.2 Fenstermodell, 6.3 Rendering, 6.5 User-Fenster

unverändert (Rev 5 §6.1, §6.2, §6.3, §6.5).

### 6.4 Globale Shortcuts & Eingabe-Routing (normativ)

| Taste | Aktion |
|---|---|
| `Alt+Space` | Spotlight ein/aus |
| `Alt+Tab` | nächstes nicht minimiertes Fenster |
| `Alt+F4` | Schließ-Anfrage an das fokussierte Fenster |
| `Ctrl+Alt+T` | `Wm::launch("term")` |
| **`Ctrl+Alt+K`** | **neu:** Kill-Switch **ein** (`ttnet_set_killswitch(true, 0)`), Toast `Netzwerk gekappt (Kill-Switch)`. Schaltet nie aus. |
| `F2` | Theme hell/dunkel |
| `Esc` | schließt Spotlight, Systemmenü **oder Netz-Menü**, wenn eines offen ist |

Priorität unverändert: 1. Berechtigungs-Popup, 2. Unlock-Dialog, 3. Spotlight, 4. globale Shortcuts (das Netz-Menü verhält sich wie das Systemmenü), 5. fokussiertes Fenster.

### 6.6 Berechtigungs-Popups

Wie Rev 5 §6.6. Neu: Auch `net` löst Popups aus. Text aus `ttsb_cap_describe(NET)` = `Netzwerk und KI-Host-Bridge nutzen`, Keyword `net`.

### 6.7 Top-Bar, Dock, Overlays

Wie Rev 5 §6.7. Geändert: Das Badge `FW: --` wird durch das **Netz-Widget** (§6.8) ersetzt. Der Knopf `[AI]` wird in `OK`-Farbe gezeichnet, wenn `ttai_state() == TTAI_STATE_CONNECTED`, sonst wie bisher.

### 6.8 Netz-Widget & Kill-Switch-Menü (neu, normativ, Owner wm)

**Widget** (Top-Bar, links neben `[AI]`, Breite 150 px, Höhe 20 px):
- Daten: `ttnet_get_info` einmal pro Sekunde (in `tick_and_render`) und `ttnet_killswitch()` in jedem Frame, in dem die Top-Bar gezeichnet wird.
- Inhalt: Status-Punkt (Kreis 8 px), dann Text.

| Zustand (erste passende Zeile gilt) | Punktfarbe | Text |
|---|---|---|
| `killswitch = 1` | `DANGER` | `OFFLINE` |
| `present = 0` oder `link_up = 0` | `MUTED` | `kein Netz` |
| `last_block_ms` jünger als 5000 ms | `DANGER` | Raten |
| `configured = 0` oder ein offener Prompt mit Cap `NET` | `WARN` | Raten (bzw. `DHCP...`, solange `configured = 0`) |
| sonst | `OK` | Raten |

- Raten: `^<tx> v<rx>` aus `tx_rate`/`rx_rate` (Bytes/s). Format: `< 1000` → `<n>B`, `< 10000` → `<n.n>K` (eine Nachkommastelle, abgeschnitten), `< 1 000 000` → `<n>K`, sonst `<n.n>M`. Beispiel `^1.2K v14K`.
- Ein Klick öffnet bzw. schließt das Netz-Menü.

**Netz-Menü** (Panel 260×156 px unter dem Widget, rechtsbündig, Schatten wie Systemmenü). Zeilen:
1. `Netz: <ip>/<prefix> (e1000)` · `Netz: DHCP laeuft...` · `Netz: keine Karte`
2. `Firewall: aktiv, <in_blocked> blockiert`
3. `Verbindungen: <active_conns>`
4. Schalter `[ Kill-Switch: AUS ]` (Text `FG`) bzw. `[ Kill-Switch: AN ]` (Text `DANGER`). Ein Klick schaltet um (`ttnet_set_killswitch(!on, 0)`), Toast `Netzwerk gekappt (Kill-Switch)` bzw. `Netzwerk wieder freigegeben`. Das Menü bleibt offen.
5. `TT-Sec oeffnen` → `Wm::launch("sec")`, Menü zu.

Klick außerhalb oder `Esc` schließt. Das Ausschalten ist für den Nutzer genau dieser eine Klick im Menü (bzw. in TT-Sec/TT-Settings). Ring 3 kann es nicht (§9.8).

---

## 7. Apps, Programme & Runtimes

### 7.1 Registry & Dock-Reihenfolge

unverändert (Rev 5 §7.1, `registry.hpp` FROZEN und unverändert; TT-Sec bleibt 780×500).

### 7.2 Built-in-Apps (Ring 0)

Umfang aus Rev 5 bleibt. **Änderungen in M6 (shell_ui):**

| App | Änderung |
|---|---|
| **TT-Sec** | sieben Bereiche nach §7.14 (Sandbox, Verbindungen, Firewall, Scanner, Sniffer, Hex, Crypto). Der bisherige Tab `Hash` geht in `Crypto` auf. |
| **TT-AI** | Host-Bridge-Client, neue Regeln, Code-Übergabe nach §7.15. Das Banner „LLM folgt in Phase 6“ entfällt. Neu: Zustandszeile (§7.15.4). |
| **Spotlight-Launcher** (`launcher.cpp`) | Zeile `ASSISTANT` mit Untertitel nach Bridge-Zustand, Präfix `?` (§7.15.5) |
| **TT-Term** | neue Befehle `net` und `ping` (§7.3) |
| **TT-Monitor** | zusätzliche Zeile `Netz: <ip\|offline>  ^<tx>/s v<rx>/s  Verbindungen: <n>` (Format der Raten wie §6.8, Aktualisierung 1 s) |
| **TT-Settings** | neuer Bereich `Netzwerk`: MAC, IP/Prefix, Gateway, DNS, DHCP-Zustand, Zähler, Kill-Switch-Schalter (ein/aus), Zustand der KI-Bridge (`Host-KI: <model>` / `wartet` / `kein COM2` / `gesperrt`). `Ueber` zusätzlich: `Netz: smoltcp 0.12.0, E1000` und `TT-AI Host-Bridge: COM2, Protokoll 1`. |

### 7.3 TT-Shell (in TT-Term)

Wie Rev 5 §7.3. Neue eingebaute Befehle (vor den Ausführungsregeln geprüft):

| Befehl | Verhalten |
|---|---|
| `net` | gibt `ttnet_get_info` aus: `Karte`, `MAC`, `IP`, `Gateway`, `DNS`, `DHCP`, `Kill-Switch`, `RX/TX` (Pakete, Bytes), `Blockiert ein/aus`. Ohne Karte: `Keine Netzwerkkarte`. |
| `ping <ip\|name> [anzahl]` | `anzahl` 1–20 (Standard 4). Auflösen über `ttnet_resolve(TTNET_OWNER_TERM, …)`, Echo über `ttnet_ping(TTNET_OWNER_TERM, …)`, nicht blockierend in `on_tick` (Intervall 1 s, Timeout 2 s). Ausgabe `Antwort von <ip>: Zeit=<n> ms` bzw. `Zeitueberschreitung` bzw. `ping: <strerror>`. Ctrl+C bricht ab (`ttnet_cancel`). Am Ende `<gesendet> gesendet, <empfangen> empfangen`. |

`help` nennt beide. Der Hinweis zu direkt startbaren Dateien bleibt.

### 7.4 Ring-3-Programme in `/bin`

| Programm | Owner | Manifest-Caps | Verhalten |
|---|---|---|---|
| `selftest` | shell_ui | console gui fs_read fs_write proc sysinfo (**unverändert, ohne `net`**) | §11.4, **Prüfungen 1–34** |
| **`nettest`** | **shell_ui** | **console sysinfo net** | **neu:** Netz-Unterprüfungen für den Selftest (§11.4), auch manuell nutzbar |
| `hello`, `sysinfo`, `spin`, `crash`, `writer`, `paint`, `fpustress`, `mathtest`, `uidemo` | wie Rev 5 | wie Rev 5 | unverändert |
| `python` | sched_abi | console gui fs_read fs_write sysinfo **net** | + Modul `socket`, `ttos`-Netzfunktionen (§7.7, §7.12) |
| `qjs` | sched_abi | console gui fs_read fs_write sysinfo **net** | + Modul `socket`, `ttos`-Netzfunktionen (§7.9, §7.13) |

**`userspace/share/` (shell_ui, außer `js/tests/**` = rust_drivers).** Wie Rev 5, neu:
- `python/net_selftest.py`, `js/net_selftest.js` (§11.4)
- `python/examples/portscan.py`: `python portscan.py <host> [ports]`, Ports wie `22,80,443` oder `1-100` (Standard `22,80,443,8080`), TCP-Connect mit 0,5 s Timeout, Ausgabe `<port> offen|zu`.
- `python/examples/http_get.py`: `python http_get.py <host> [port=80] [pfad=/]`, sendet `GET <pfad> HTTP/1.0\r\nHost: <host>\r\n\r\n`, gibt bis 8 KiB der Antwort aus.
- `python/examples/tcp_server.py`: lauscht auf Port 8000 (`bind`/`listen`/`accept`), schickt `Hallo von TTOS\n` und spiegelt danach Zeilen. Für den Inbound-Test über eine Firewall-Regel (§11.6).
- `python/examples/ai_frage.py`: `python ai_frage.py <frage …>` → `ttos.ai_ask` → Ausgabe.
- `js/examples/portscan.js` (wie `portscan.py`), `js/examples/ai_frage.js` (wie `ai_frage.py`).
- `README.txt`: neuer Abschnitt Netzwerk (Firewall, Kill-Switch, `socket` in Python/JS, Popups, `nettest`), KI-Bridge (`python scripts/ai_bridge.py` auf dem Host, Ollama), Hinweis „Nur eigene oder freigegebene Netze scannen“.

### 7.5 Run-Integration, 7.6 TT-UI

unverändert (Rev 5 §7.5, §7.6).

### 7.7 MicroPython-Runtime `/bin/python.elf` (Owner sched_abi)

Wie Rev 5 §7.7. Neu:
- **Modul `socket`** in `port/modsocket.c` (§7.12), registriert per `MP_REGISTER_MODULE`.
- **`ttos` erweitert** (in `port/modttos.c`):

| Funktion | Ergebnis |
|---|---|
| `net_info()` | dict: `present link_up configured killswitch` (bool), `mac` (`"52:54:00:12:34:56"`), `ip gateway dns` (Strings), `prefix_len dhcp_state active_conns rx_packets tx_packets rx_bytes tx_bytes in_blocked out_blocked rx_rate tx_rate last_block_ms` (int), `nic` (str) |
| `connections()` | Liste von dicts `id pid app proto("tcp"\|"udp") state(int) local_port remote(str) remote_port rx_bytes tx_bytes` |
| `ping(host, timeout_ms=2000)` | Laufzeit in ms. `host` als Punktnotation oder Name (Auflösung mit 5000 ms). |
| `killswitch()` | aktiviert den Kill-Switch, `None` |
| `ai_ask(prompt, timeout_ms=60000)` | Antwort als `str` (UTF-8, ungültige Folgen ersetzt) |

  Fehler der `ttos`-Funktionen bleiben `OSError(code, ttos_strerror(code))` mit **negativem** `TTOS_ERR_*` (wie Rev 5).
- `app.manifest`: `caps=console,gui,fs_read,fs_write,sysinfo,net`.

### 7.8 Bekannte Einschränkungen nach M6 (bewusst)

- Wie Rev 5 §7.8, außer: Python hat jetzt `socket`.
- Netz: nur IPv4, kein TLS, keine Fragmente, kein Promiscuous-Modus, keine statische IP, Backlog 1 pro Listen-Socket, höchstens 16 User-Sockets.
- Sockets blockieren den ganzen Prozess (Python wie JS). In UI-Skripten kurze Timeouts oder `NOWAIT` verwenden.
- Firewall-Regeln und Netz-Berechtigungen gelten nur bis zum Neustart.
- Lokales LLM folgt in M6b. Ohne Host-Bridge bleibt TT-AI im Regelmodus.

### 7.9 QuickJS-Runtime `/bin/qjs.elf` (Owner sched_abi)

Wie Rev 5 §7.9 (alle Unterabschnitte). Neu:
- **Natives ES-Modul `"socket"`** in `port/mod_socket.c` (sched_abi), registriert in `loader.c` wie `ttos`/`tt_ui` (§7.13). Es gibt **kein** Global `socket`.
- **`ttos` erweitert** (in `port/mod_ttos.c`): `net_info()`, `connections()`, `ping(host, timeout_ms=2000)`, `killswitch()`, `ai_ask(prompt, timeout_ms=60000)` mit denselben Schlüsseln wie Python (Wahrheitswerte als `boolean`). Fehler → `ttos.OSError` (negativer Code).
- `app.manifest`: `caps=console,gui,fs_read,fs_write,sysinfo,net`.
- `qjs_port.h` bleibt **unverändert**.

### 7.10 TypeScript-Subset, 7.11 JS-`tt_ui`

unverändert (Rev 5 §7.10, §7.11).

### 7.12 Python-Modul `socket` (neu, normativ, Owner sched_abi)

CPython-kompatible Teilmenge. Implementiert über die libttos-Wrapper (§10.8).

```text
socket.AF_INET = 2   socket.SOCK_STREAM = 1   socket.SOCK_DGRAM = 2
socket.SOL_SOCKET = 1   socket.SO_REUSEADDR = 2   socket.IPPROTO_TCP = 6   socket.IPPROTO_UDP = 17
socket.socket(family=AF_INET, type=SOCK_STREAM, proto=0)  -> socket
  .connect(address)            address = (host, port), host = Punktnotation oder Name
  .bind(address)               host "" | "0.0.0.0" | eigene IP, sonst OSError(EADDRNOTAVAIL=99)
  .listen(backlog=1)           backlog wird ignoriert (immer 1)
  .accept()                    -> (socket, (host, port))
  .send(bytes) -> int · .sendall(bytes) -> None · .recv(bufsize) -> bytes (b"" = EOF)
  .sendto(bytes, address) -> int · .recvfrom(bufsize) -> (bytes, (host, port))
  .settimeout(value)           None = blockierend, 0 = nicht blockierend, float Sekunden
  .gettimeout() · .setblocking(flag) · .setsockopt(level, opt, value) (SO_REUSEADDR: ohne Wirkung)
  .getsockname() -> (ip, port) · .getpeername() -> (host, port) · .fileno() -> Handle
  .close() · __enter__/__exit__ (schliesst)
socket.getaddrinfo(host, port, family=0, type=0, proto=0, flags=0)
  -> [(AF_INET, type or SOCK_STREAM, 0, "", (ip, port))]     (genau ein Eintrag)
socket.gethostbyname(host) -> "a.b.c.d"
socket.timeout  = OSError    (Alias)
```

- **Fehler:** `OSError(errno)` mit **positivem POSIX-errno** über `ttos_err_to_errno` (§10.7), z. B. `ECONNREFUSED` 111, `ETIMEDOUT` 110, `EAGAIN` 11 (nicht blockierend), `ENETDOWN` 100, `EACCES` 13 (`BLOCKED` oder Popup abgelehnt). Das weicht bewusst von `ttos` ab (CPython-Kompatibilität).
- **Timeouts:** Standard blockierend. `connect` mit `None` nutzt 30 000 ms (`-1` ist dort unzulässig). `settimeout(t)` → `round(t·1000)` ms, mindestens 1. `0` → `NOWAIT`.
- **Daten:** Puffer-Protokoll (`bytes`, `bytearray`, `memoryview`). `str` → `TypeError`. `sendall` wiederholt `send`, bis alles geschrieben ist (bei Timeout: `OSError(ETIMEDOUT)`). `recv(n)`: `n` > 8192 wird auf 8192 begrenzt.
- **Namen:** `connect`, `sendto`, `getaddrinfo`, `gethostbyname` lösen Namen mit `ttos_net_resolve` (5000 ms) auf.
- Ein geschlossener Socket wirft bei jeder Operation `OSError(EBADF)`. Kein Finalizer: Offene Sockets schließt der Kernel beim Prozessende (E8).

### 7.13 JS-Modul `socket` (neu, normativ, Owner sched_abi)

Synchron (blockiert den Prozess). Namen in `snake_case`. Daten: `string` wird als UTF-8 gesendet, `ArrayBuffer`/`Uint8Array` roh.

```text
import * as socket from "socket"
socket.connect(host, port, timeout_ms=5000)        -> TcpSocket
socket.listen(port)                                 -> TcpServer
socket.udp(port=0)                                  -> UdpSocket
socket.resolve(name, timeout_ms=5000)               -> "a.b.c.d"
socket.ping(host, timeout_ms=2000)                  -> number (ms)
TcpSocket: send(data) -> number · send_all(data) · recv(max=4096, timeout_ms=-1) -> Uint8Array | null
           recv_text(max=4096, timeout_ms=-1) -> string | null · close()
           remote -> {host, port} · local_port -> number          (nur lesbar)
TcpServer: accept(timeout_ms=-1) -> TcpSocket | null · close() · port -> number
UdpSocket: send_to(host, port, data) -> number · recv_from(max=1472, timeout_ms=-1) -> {data: Uint8Array, host, port} | null
           close() · local_port -> number
```

- `null` = Timeout. Leeres `Uint8Array` bzw. `""` = EOF.
- Fehler → `ttos.OSError` (über `qjs_throw_oserror`, negativer Code). Falsche Argumenttypen → `TypeError`.
- Objekte nach `close()` werfen `ttos.OSError` mit `code === -14` (BADF). Ein Finalizer schließt nicht geschlossene Sockets bei der Garbage Collection.
- `recv_text` dekodiert UTF-8 (ungültige Folgen → U+FFFD).

### 7.14 TT-Sec – Security-Suite (neu, normativ, Owner shell_ui)

**Layout:** Fenster 780×500 (Registry). Links eine Seitenleiste (120 px) mit den sieben Einträgen `Sandbox`, `Verbindungen`, `Firewall`, `Scanner`, `Sniffer`, `Hex`, `Crypto`. Rechts der Inhalt. Tabellen zeichnet die App selbst mit den `ui::`-Primitiven (Kopfzeile, Zeilen 18 px, Auswahl per Klick, Scrollen per Mausrad und ↑/↓). Alle Texte ASCII.

| Bereich | Inhalt & Verhalten |
|---|---|
| **Sandbox** | wie bisher (Rev 5). `net` erscheint jetzt als fragbar. |
| **Verbindungen** | Tabelle aus `ttnet_conn_list(…, 32)`, Aktualisierung alle 500 ms: `PID`, `App`, `Proto`, `Lokal` (Port), `Entfernt` (`ip:port` oder `-`), `Status` (TCP-Zustand als Text, UDP `-`), `Gesendet`, `Empfangen`. Knöpfe: `[ Trennen ]` → `ttnet_conn_abort(id)`. `[ App blockieren ]` → Regel `OUT/BLOCK/any/port 0/app=<app>/pid 0` über `ttnet_fw_add` und `ttnet_conn_abort` für alle Verbindungen dieser App. Beide sind für `pid = 0` deaktiviert. Fußzeile: `<n> Verbindungen, Kill-Switch: AUS\|AN`. |
| **Firewall** | Kopf: `Kill-Switch`-Schalter (wie §6.8), Zeilen `Eingehend: alles blockiert ausser Regeln (Default-Deny)` und `Ausgehend: Apps mit Netz-Berechtigung, ausser Block-Regeln`. Regeltabelle aus `ttnet_fw_list`: `Nr`, `Richtung`, `Aktion`, `Proto`, `Port`, `App`, `PID`, `Treffer`, Knopf `[ Entfernen ]`. Formular: Richtung (`ein`/`aus`), Aktion (`erlauben`/`blockieren`), Proto (`tcp`/`udp`/`icmp`/`alle`), Port (leer = 0), App, PID (leer = 0), `[ Regel hinzufuegen ]`. Fehler (`INVAL`, `LIMIT`, `EXIST`) als Toast mit `Vfs::strerror`. Darunter die letzten Ereignisse aus `ttnet_fw_events` (neueste zuerst): `T+<s.s>s <ein\|aus> <proto> <ip>:<port> -> :<port> <Grund> [<app>]`. |
| **Scanner** | Eingaben `Ziel` (`a.b.c.d` oder `a.b.c.d/p` mit p 24–32), `Ports` (Liste aus Einzelports und Bereichen, höchstens 8 Einträge, z. B. `22,80,443` oder `1-1024`), Modus `TCP`/`Ping`, `Timeout ms` (Standard 300). `[ Start ]` baut `ttnet_scan_req_t` (parallel 8, Banner an) und ruft `ttnet_scan_start`. `[ Stopp ]` → `ttnet_scan_stop`. Fortschrittsbalken `probes_done/probes_total`, Ergebnistabelle `Host`, `Port`, `Status`, `RTT`, `Banner` (druckbare ASCII, sonst `.`). `[ Export ]` schreibt `/home/security_reports/scan-YYYYMMDD-HHMMSS.txt` (Ordner bei Bedarf anlegen, Zeit aus `Rtc::now`). TTFS gesperrt → Toast. Hinweiszeile: `Nur eigene oder freigegebene Netze scannen.` Parserfehler → Toast, kein Start. |
| **Sniffer** | Filter: Proto (`alle`/`tcp`/`udp`/`icmp`/`arp`), IP, Port. `[ Start ]` → `ttnet_cap_start(filter)`, `[ Stopp ]`, `[ Leeren ]` → `ttnet_cap_clear`. Paketliste aus `ttnet_cap_list(…, 64)`, Aktualisierung alle 250 ms, neueste unten, folgt dem Ende, solange nichts ausgewählt ist: `Nr`, `Zeit` (`T+s.sss`), `Richtung`, `Proto`, `Quelle`, `Ziel`, `Laenge`, `Verdikt` (`ok`/`verworfen`). Auswahl → untere Hälfte Hex-Dump aus `ttnet_cap_data`: `oooo  xx xx … xx  |ascii|` mit 16 Bytes pro Zeile. Hinweis: `Nur Pakete dieses Rechners (kein Promiscuous-Modus)`. Schließen der App → `ttnet_cap_stop`. |
| **Hex** | Hex-**Editor**: Pfad, `[ Oeffnen ]` (`Vfs::read_all`, ≤ 48 KiB), `[ Speichern ]`/`Ctrl+S` (`Vfs::write_all`, Fehler als Toast, z. B. `ROFS` für Initrd). Ansicht 16 Byte pro Zeile: Offset, Hex, ASCII. Cursor: Pfeile, PgUp/PgDn, Home/End, Klick. `Tab` wechselt zwischen Hex- und ASCII-Spalte. Hex-Ziffern überschreiben Nibbles, druckbare Zeichen überschreiben in der ASCII-Spalte. Geänderte Bytes in `ACCENT`. Kein Einfügen/Löschen. ELF-Kopf (die ersten 16 Bytes bei Magic `7F 45 4C 46`) in `WARN`. Ungespeicherte Änderungen: erstes Schließen wird verweigert mit Toast `Ungespeicherte Aenderungen - erneut schliessen zum Verwerfen`. |
| **Crypto** | Eingabe `Text` (bis 255 Byte) oder `Datei` (Pfad, ≤ 48 KiB). Knöpfe `SHA-256` (`ttcrypto_sha256`), `BLAKE3` (`ttcrypto_blake3`), Ausgabe als Hex. ChaCha20: Felder `Schluessel` (64 Hex), `Nonce` (24 Hex), `Zaehler` (Standard 1), `[ Zufall ]` (`ttcrypto_random` für Schlüssel und Nonce), `[ Verschluesseln ]` (Eingabe-Bytes → Hex), `[ Entschluesseln ]` (Eingabe als Hex → Bytes, angezeigt als ASCII mit `.` und als Hex). Ungültiges Hex oder Zählerüberlauf → Toast. |

### 7.15 TT-AI, Spotlight & Host-Bridge (neu, normativ)

#### 7.15.1 Bridge-Protokoll 1 über COM2 (Gast-Seite rust_drivers `ai_bridge`, Host-Seite kernel_core `scripts/ttai_host.py`)

- Bytestrom über COM2 (115200 8N1). Kopfzeilen sind ASCII, enden mit `\n` und sind inklusive `\n` höchstens 80 Byte lang. Eine Nutzlast folgt **direkt** auf ihre Kopfzeile, genau `<len>` Bytes, UTF-8, ohne Abschluss.
- **Gast → Host:**

| Nachricht | Wann |
|---|---|
| `HELLO TTOS/1.0 1\n` | alle 2000 ms, solange nicht verbunden |
| `PING\n` | alle 5000 ms, solange verbunden |
| `Q <id> <len>\n<prompt>` | neue Anfrage. `id` dezimal, aufsteigend ab 1. `len` 1–4096. |
| `C <id>\n` | Abbruch |

- **Host → Gast:**

| Nachricht | Bedeutung |
|---|---|
| `HELLO BRIDGE 1 <model>\n` | verbunden. `<model>` = `[A-Za-z0-9._:/-]{1,48}`. Log `TTOS_AI_BRIDGE state=connected model=<model>`. |
| `PONG\n` | Lebenszeichen |
| `T <id> <len>\n<bytes>` | Antwortstück, `len` 1–1024 |
| `E <id> OK\n` | Antwort fertig |
| `E <id> ERR <text>\n` | Fehler, `<text>` ASCII ≤ 60 Zeichen |

- **Regeln für den Gast:**
  - Kommt im Zustand „verbunden“ 15 000 ms lang kein gültiger Frame: Zustand „wartet“, Log `TTOS_AI_BRIDGE state=waiting`. Eine laufende Anfrage endet mit Fehler `Verbindung verloren`.
  - Kommt 120 000 ms lang nach dem letzten Stück keine Antwort: Fehler `Zeitueberschreitung`, `C <id>` senden.
  - Antworten > 16384 Byte werden abgeschnitten, der Rest bis `E` wird verworfen.
  - Frames mit fremder oder alter `id` werden ignoriert.
  - Ungültige Kopfzeilen (unbekanntes Schlüsselwort, ungültige Zahlen, > 80 Byte) werden bis zum nächsten `\n` übersprungen.
  - **Kill-Switch an:** Zustand „gesperrt“. Nichts senden, Empfangenes verwerfen, laufende Anfrage → Fehler `Kill-Switch aktiv`. Kill-Switch aus → „wartet“.

#### 7.15.2 Host-Skripte (kernel_core)

- **`scripts/ttai_host.py`:** Protokoll-Implementierung der Host-Seite (nur Standardbibliothek). Klasse `BridgeSession(sock, answer_fn, model)` mit einer Methode `serve_forever()` bzw. einem Schritt pro Aufruf, die `HELLO`/`PING`/`Q`/`C` beantwortet. `answer_fn(prompt: str, emit: Callable[[str], None], cancelled: Callable[[], bool]) -> None` liefert die Antwort in Stücken. Ausnahmen in `answer_fn` → `E <id> ERR <kurztext>`. Genutzt von `ai_bridge.py` und der Test-Harness (§11.2).
- **`scripts/ai_bridge.py`:** `python scripts/ai_bridge.py [--host 127.0.0.1] [--port 4555] [--ollama http://127.0.0.1:11434] [--model llama3.2] [--echo]`.
  - Verbindet sich als TCP-Client mit dem COM2-Server von QEMU (`--run`, §11.2) und verbindet sich alle 2 s neu.
  - Ollama-Modus: `POST <ollama>/api/generate` mit `{"model", "prompt", "system", "stream": true}`. Jedes `response`-Feld wird als `T`-Stücke (≤ 1024 Byte) weitergegeben. `system` = kurzer Text: TT-AI ist der Assistent von TTOS, antwortet auf Deutsch, Code in Markdown-Blöcken.
  - `--echo`: Antwort `ECHO: <prompt>`, Modellname `echo`.
  - Daten gehen nur an die angegebene Ollama-URL (Standard: lokaler Host).

#### 7.15.3 Ring-3-Zugriff

`AI_ASK` (§4.6) nutzt dieselbe Bridge. Es gibt höchstens eine Anfrage gleichzeitig: TT-AI-App, Spotlight und Ring-3-Prozesse teilen sie (`AGAIN` bei Belegung, Syscalls warten).

#### 7.15.4 TT-AI-App (shell_ui)

- **Zustandszeile:** `Host-KI: <model>` (`OK`) · `Host-Bridge wartet (COM2) - python scripts/ai_bridge.py starten` (`MUTED`) · `Kein COM2 - Offline-Modus` (`MUTED`) · `Bridge gesperrt (Kill-Switch)` (`DANGER`).
- **Ablauf beim Absenden (Enter oder Spotlight-Übergabe):**
  1. **Lokale Systemregeln zuerst** (deterministisch, nichts verlässt den Rechner): alle bisherigen Regeln (`starte <prog>`, `oeffne <app>`, Theme, …), dazu neu:
     - `scanne <ip>[/<p>] [ports]` → TT-Sec, Bereich Scanner, mit vorbelegten Feldern, startet sofort (shell_ui-interne Warteschlange).
     - `netz aus`, `kill-switch`, `offline` → `ttnet_set_killswitch(true, 0)`, Antwort `Kill-Switch aktiv.`
     - `netz an` → Antwort `Den Kill-Switch kann nur der Nutzer abschalten: Top-Bar, TT-Sec oder TT-Settings.` (bewusst ohne Wirkung)
     - `netz status`, `ip` → Kurzfassung aus `ttnet_get_info`.
     - `ping <ip>` → `enqueue_term_command("ping <ip>")` + `Wm::launch("term")`.
  2. Sonst, wenn die Bridge verbunden ist: `ttai_submit`. Die Antwort wird in `on_tick` (100 ms) über `ttai_read` stückweise angehängt. `[ Abbrechen ]` bzw. `Esc` → `ttai_cancel`. Ist die Bridge belegt (`AGAIN`): Meldung `Bridge belegt, bitte gleich nochmal`.
  3. Sonst: Antwort des Offline-Regelmodus plus Hinweis `Host-Bridge nicht verbunden.`
- **Anzeige:** UTF-8 → ASCII wie TT-UI (ä→ae …, andere Codepoints → `?`), Steuerzeichen außer `\n` entfallen.
- **Code-Übergabe:** Enthält die letzte Antwort einen Markdown-Block (```` ```lang ````), erscheint `[ In TT-Code oeffnen ]`. Der erste Block wird nach `/tmp/ai_snippet.<ext>` geschrieben (`py` für `python`/`py`, `js`, `ts`, sonst `txt`) und mit `Wm::launch("code", pfad)` geöffnet. TTFS gesperrt → Toast.

#### 7.15.5 Spotlight (Owner shell_ui für `launcher.cpp`, wm für die Leiste)

- `Alt+Space` und `[AI]` öffnen die Leiste wie bisher (wm).
- Die Zeile `ASSISTANT` heißt `TT-AI fragen`. Untertitel: `Host-KI: <model>`, wenn verbunden, sonst `Offline-Assistent`.
- Beginnt die Anfrage mit `?`, liefert `launcher_query` **nur** die Zeile `ASSISTANT` (Text ohne `?` und führende Leerzeichen).
- Aktivieren: unverändert (`util::enqueue_ai_query` + `Wm::launch("ai")`). TT-AI verarbeitet die Frage nach §7.15.4.

---

## 8. Grenze C++ ↔ Rust (`abi/kernel_rust.h` FROZEN, **erweitert in M6**)

### 8.1 Regeln

R1–R12 unverändert (Rev 5 §8.1). Präzisiert bzw. neu:
- **R4** gilt weiter: kein `alloc`. smoltcp läuft mit statischem Speicher (`ManagedSlice` über statische Arrays).
- **R7** (nur `vfs.cpp` ruft `ttfs_rust_*`) gilt weiter. `ttnet_*`/`ttai_*` dürfen aufrufen: `kernel/syscall` (sched_abi), `kernel/main.cpp` (Init, Poll), `kernel/gui` (wm: Info, Kill-Switch, `ttai_state`/`ttai_model`), `kernel/apps` (shell_ui). `kernel/proc` ruft `ttnet_proc_exited` und `ttai_cancel` (E8).
- **R13 (neu):** Paket- und Frame-Puffer, Socket-Puffer, Capture-Ring und Antwortpuffer sind **statisch**. Keine lokalen Arrays > 512 B auf dem Stack. Einzige Ausnahme ist der BLAKE3-Verkettungsstack (≤ 1,8 KiB), der nur in pid 0 läuft.
- **R14 (neu):** Vendorte Crates werden nie verändert. Konfiguration nur über Features (§2.8).
- **R15 (neu):** Jede Funktion aus A.5–A.7 prüft Null-Zeiger und Längen (R9) und liefert bei ungültigen Argumenten `TTOS_ERR_INVAL` (bzw. 0/keine Wirkung bei `void`/`size_t`).

### 8.2 Funktionstabelle

| Funktion(en) | Implementiert in | Aufgerufen von | Kontext |
|---|---|---|---|
| A.1–A.4 (`ttfs_rust_*`, `ttsb_*`, `ttcrypto_sha256`) | wie Rev 5 | wie Rev 5 | wie Rev 5 |
| `ttnet_init` | `rust_modules/net_sec` | `kmain` (8b) | Boot |
| `ttnet_poll` | `net_sec` | `kmain`-Schleife, `kernel/syscall` | pid 0 oder Syscall |
| `ttnet_socket … ttnet_close`, `ttnet_reset` | `net_sec` | `kernel/syscall` | Syscall |
| `ttnet_proc_exited` | `net_sec` | `kernel/proc` (E8) | pid 0 oder Syscall |
| `ttnet_get_info`, `ttnet_conn_list` | `net_sec` | `kernel/syscall`, wm, shell_ui | pid 0 oder Syscall |
| `ttnet_resolve`, `ttnet_ping`, `ttnet_cancel` | `net_sec` | `kernel/syscall` (Owner = pid), TT-Term, TT-Sec, TT-AI (`TTNET_OWNER_*`) | pid 0 oder Syscall |
| `ttnet_set_killswitch`, `ttnet_killswitch` | `net_sec` | `kernel/syscall` (nur `on = true`), wm, shell_ui, `ai_bridge` (intern) | pid 0 oder Syscall |
| `ttnet_conn_abort`, `ttnet_fw_*`, `ttnet_scan_*`, `ttnet_cap_*` | `net_sec` | TT-Sec (shell_ui) | pid 0 |
| `ttai_init` | `rust_modules/ai_bridge` | `kmain` (8c) | Boot |
| `ttai_poll` | `ai_bridge` | `kmain`-Schleife | pid 0 |
| `ttai_state`, `ttai_model` | `ai_bridge` | wm, shell_ui | pid 0 |
| `ttai_submit`, `ttai_read`, `ttai_cancel` | `ai_bridge` | `kernel/syscall` (`AI_ASK`), `kernel/proc` (E8: cancel), TT-AI | pid 0 oder Syscall |
| `ttcrypto_blake3`, `ttcrypto_chacha20`, `ttcrypto_random` | `rust_modules/crypto` | TT-Sec, TT-Shell | pid 0 |
| `ttcrypto_selftest` | `crypto` | `kmain` (7b) | Boot |
| `c_net_*` (B) | `kernel/drivers/e1000.cpp` | `net_sec` | – |
| `c_com2_*` (B) | `kernel/drivers/serial.cpp` | `ai_bridge` | – |
| `c_block_*`, `ttos_k_log`, `ttos_k_uptime_ms` (B) | wie Rev 5 | Rust | – |

### 8.3 `rust_modules/abi.rs` & Crate-Struktur

- `abi.rs` bleibt die einzige Quelle der ABI-Typen in Rust und spiegelt **alle** neuen Typen und Konstanten aus `abi/net.h`, `abi/types.h` und `kernel_rust.h` (§8.4) mit `#[repr(C)]` und `const`-Größenprüfungen.
- `lib.rs`: `#![no_std]`, Module `abi klog crypto sandbox ttfs net_sec ai_bridge`, Panic-Handler unverändert.
- Empfohlene Aufteilung (nicht verbindlich): `net_sec/{mod,device,firewall,sockets,dhcp,dns,ping,scan,capture,parse}.rs`, `ai_bridge/mod.rs`, `crypto/blake3.rs`.
- Build über Cargo (§2.8).

### 8.4 Erweiterung von `abi/kernel_rust.h` (FROZEN, ändert rust_drivers wörtlich)

Änderungen am Header:
1. Nach `#include "ttos/abi/types.h"` die Zeile `#include "ttos/abi/net.h"` einfügen.
2. Im Kopfkommentar `R4` ergänzen um den Satz: `Network/AI functions (A.5, A.6) are additionally never called from IRQ context (spec rev 6 E13).`
3. Vor `TTOS_EXTERN_C_BEGIN` die folgenden Typen und Konstanten einfügen:

```c
/* ---- Network stack & firewall types (rust_modules/net_sec, spec rev 6 §8.5, §9.7) ---- */
#define TTNET_DIR_IN             1
#define TTNET_DIR_OUT            2
#define TTNET_FW_ALLOW           1
#define TTNET_FW_BLOCK           2
#define TTNET_FW_RULES_MAX       32
#define TTNET_FW_EVENTS_MAX      32
#define TTNET_PROTO_ARP          4     /* capture only (TTOS_NET_TCP/UDP/ICMP = 1/2/3) */
#define TTNET_PROTO_OTHER        5     /* capture only */
#define TTNET_REASON_IN_DEFAULT  1     /* inbound connection without allow rule     */
#define TTNET_REASON_IN_NOSOCK   2     /* inbound packet for no socket / no flow    */
#define TTNET_REASON_ICMP_IN     3     /* inbound ICMP echo request / other ICMP    */
#define TTNET_REASON_OUT_RULE    4     /* outbound attempt blocked by a rule        */
#define TTNET_REASON_KILLSWITCH  5
#define TTNET_SCAN_TCP           1
#define TTNET_SCAN_PING          2
#define TTNET_SCAN_RESULTS_MAX   256
#define TTNET_SCAN_PROBES_MAX    16384
#define TTNET_PROBE_OPEN         1
#define TTNET_PROBE_CLOSED       2
#define TTNET_PROBE_FILTERED     3
#define TTNET_PROBE_UP           4
#define TTNET_CAP_RING           64
#define TTNET_CAP_SNAPLEN        1514
#define TTNET_OWNER_TERM         0x80000001u   /* ping/resolve owners of ring-0 apps */
#define TTNET_OWNER_SEC          0x80000002u
#define TTNET_OWNER_AI           0x80000003u

typedef struct ttnet_fw_rule {
    uint32_t id;            /* assigned by ttnet_fw_add (ignored on input)            */
    uint8_t  dir;           /* TTNET_DIR_*                                            */
    uint8_t  action;        /* TTNET_FW_*                                             */
    uint8_t  proto;         /* TTOS_NET_TCP/UDP/ICMP, 0 = any                         */
    uint8_t  _pad0;
    uint16_t port;          /* IN: local port, OUT: remote port, 0 = any              */
    uint16_t _pad1;
    uint32_t pid;           /* 0 = every process named `app`                          */
    char     app[32];       /* manifest name, NUL-terminated, "" = any (OUT only)     */
    uint64_t hits;          /* matches since the rule was added (output only)         */
} ttnet_fw_rule_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_fw_rule_t) == 56, "ttnet_fw_rule_t must be 56 bytes");

typedef struct ttnet_fw_event {
    uint64_t time_ms;       /* uptime                                                 */
    uint8_t  dir;           /* TTNET_DIR_*                                            */
    uint8_t  proto;         /* TTOS_NET_TCP/UDP/ICMP                                  */
    uint8_t  reason;        /* TTNET_REASON_*                                         */
    uint8_t  _pad;
    uint8_t  remote_addr[4];
    uint16_t remote_port;
    uint16_t local_port;
    uint32_t pid;           /* OUT: sender, IN: owner of the target socket or 0       */
    char     app[32];
} ttnet_fw_event_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_fw_event_t) == 56, "ttnet_fw_event_t must be 56 bytes");

typedef struct ttnet_scan_req {
    uint8_t  first_addr[4];
    uint16_t host_count;    /* 1..256 consecutive addresses                           */
    uint8_t  mode;          /* TTNET_SCAN_*                                           */
    uint8_t  parallel;      /* 1..8                                                   */
    uint16_t timeout_ms;    /* per probe, 50..5000                                    */
    uint8_t  range_count;   /* TCP: 1..8, PING: ignored                               */
    uint8_t  grab_banner;   /* 1 = read up to 64 bytes from open ports                */
    uint16_t port_lo[8];
    uint16_t port_hi[8];
} ttnet_scan_req_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_scan_req_t) == 44, "ttnet_scan_req_t must be 44 bytes");

typedef struct ttnet_scan_status {
    uint8_t  running;
    uint8_t  _pad[3];
    uint32_t probes_total;
    uint32_t probes_done;
    uint32_t open_count;    /* OPEN (TCP) or UP (PING) results, incl. not stored ones */
} ttnet_scan_status_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_scan_status_t) == 16, "ttnet_scan_status_t must be 16 bytes");

typedef struct ttnet_scan_result {
    uint8_t  addr[4];
    uint16_t port;          /* 0 for PING                                             */
    uint8_t  state;         /* TTNET_PROBE_OPEN or TTNET_PROBE_UP                     */
    uint8_t  banner_len;    /* 0..64                                                  */
    uint32_t rtt_ms;
    char     banner[64];    /* raw bytes, not NUL-terminated                          */
} ttnet_scan_result_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_scan_result_t) == 76, "ttnet_scan_result_t must be 76 bytes");

typedef struct ttnet_cap_filter {
    uint8_t  proto;         /* 0 = any, TTOS_NET_TCP/UDP/ICMP, TTNET_PROTO_ARP        */
    uint8_t  has_addr;      /* 1 = addr must be source or destination                 */
    uint16_t port;          /* 0 = any, else source or destination port               */
    uint8_t  addr[4];
} ttnet_cap_filter_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_cap_filter_t) == 8, "ttnet_cap_filter_t must be 8 bytes");

typedef struct ttnet_cap_meta {
    uint32_t seq;           /* 1.., increasing                                        */
    uint32_t len;           /* original frame length                                  */
    uint64_t time_ms;
    uint8_t  dir;           /* TTNET_DIR_*                                            */
    uint8_t  proto;         /* TTOS_NET_TCP/UDP/ICMP, TTNET_PROTO_ARP/OTHER           */
    uint8_t  verdict;       /* 0 = passed, 1 = dropped (firewall or kill switch)      */
    uint8_t  _pad;
    uint8_t  src_addr[4];
    uint8_t  dst_addr[4];
    uint16_t src_port;
    uint16_t dst_port;
} ttnet_cap_meta_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_cap_meta_t) == 32, "ttnet_cap_meta_t must be 32 bytes");

/* ---- AI host bridge (rust_modules/ai_bridge, spec rev 6 §7.15, §8.6) ---- */
#define TTAI_STATE_NONE       0   /* no COM2 UART                       */
#define TTAI_STATE_WAITING    1   /* COM2 present, host not answering   */
#define TTAI_STATE_CONNECTED  2
#define TTAI_STATE_BLOCKED    3   /* kill switch active                 */
#define TTAI_REQ_RUNNING      0
#define TTAI_REQ_DONE         1
#define TTAI_REQ_ERROR        2
```

4. In Section A nach A.4 einfügen:

```c
/* --- A.4b Crypto additions (rust_modules/crypto, spec rev 6 §8.7) --- */
void     ttcrypto_blake3(const uint8_t* data, size_t len, uint8_t out_digest[32]);
int32_t  ttcrypto_chacha20(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter,
                           const uint8_t* in, uint8_t* out, size_t len);
         /* RFC 8439 keystream XOR; in == out allowed. TTOS_ERR_INVAL if the 32-bit
          * block counter would overflow. Returns 0. */
void     ttcrypto_random(uint8_t* out, size_t len);   /* RDRAND, else internal DRBG */
bool     ttcrypto_selftest(void);
         /* Known-answer tests; logs "TTOS_CRYPTO_OK sha256=ok blake3=ok chacha20=ok"
          * or "TTOS_CRYPTO_FAIL alg=<name>". */

/* --- A.5 Network stack & firewall (rust_modules/net_sec, spec rev 6 §4.6, §8.5, §9.7) --- */
void     ttnet_init(bool nic_present, const uint8_t mac[6], bool killswitch);
void     ttnet_poll(void);
void     ttnet_get_info(ttos_net_info_t* out);
int32_t  ttnet_socket(uint32_t pid, uint32_t type);                       /* handle >= 1 */
int32_t  ttnet_bind(uint32_t pid, int32_t h, uint16_t port);
int32_t  ttnet_listen(uint32_t pid, int32_t h);
int32_t  ttnet_accept(uint32_t pid, int32_t h, ttos_sockaddr_t* peer);     /* new handle / AGAIN */
int32_t  ttnet_connect(uint32_t pid, int32_t h, const ttos_sockaddr_t* to); /* 0 / AGAIN / err */
int32_t  ttnet_reset(uint32_t pid, int32_t h);    /* abort connection, back to unbound state */
int64_t  ttnet_send(uint32_t pid, int32_t h, const uint8_t* buf, size_t len);
int64_t  ttnet_recv(uint32_t pid, int32_t h, uint8_t* buf, size_t cap);    /* 0 = EOF */
int64_t  ttnet_sendto(uint32_t pid, int32_t h, const uint8_t* buf, size_t len,
                      const ttos_sockaddr_t* to);
int64_t  ttnet_recvfrom(uint32_t pid, int32_t h, uint8_t* buf, size_t cap, ttos_sockaddr_t* from);
int32_t  ttnet_close(uint32_t pid, int32_t h);
void     ttnet_proc_exited(uint32_t pid);
size_t   ttnet_conn_list(ttos_net_conn_t* out, size_t max);
int32_t  ttnet_conn_abort(uint32_t conn_id);
int32_t  ttnet_resolve(uint32_t owner, const uint8_t* name_ptr, size_t name_len, bool first,
                       uint8_t out_addr[4]);                               /* 0 / AGAIN / err */
int32_t  ttnet_ping(uint32_t owner, const uint8_t addr[4], bool first);    /* rtt ms / AGAIN / err */
void     ttnet_cancel(uint32_t owner);                 /* drop pending ping/resolve of owner */
void     ttnet_set_killswitch(bool on, uint32_t by_pid);
bool     ttnet_killswitch(void);
int32_t  ttnet_fw_add(const ttnet_fw_rule_t* rule);                        /* rule id >= 1 */
int32_t  ttnet_fw_remove(uint32_t rule_id);
size_t   ttnet_fw_list(ttnet_fw_rule_t* out, size_t max);
size_t   ttnet_fw_events(ttnet_fw_event_t* out, size_t max);               /* newest first */
int32_t  ttnet_scan_start(const ttnet_scan_req_t* req);
void     ttnet_scan_stop(void);
void     ttnet_scan_status(ttnet_scan_status_t* out);
size_t   ttnet_scan_results(ttnet_scan_result_t* out, size_t start, size_t max);
void     ttnet_cap_start(const ttnet_cap_filter_t* filter);   /* clears the ring */
void     ttnet_cap_stop(void);
bool     ttnet_cap_running(void);
void     ttnet_cap_clear(void);                               /* zero-fills the ring */
size_t   ttnet_cap_list(ttnet_cap_meta_t* out, size_t max);   /* oldest first */
int32_t  ttnet_cap_data(uint32_t seq, uint8_t* out, size_t cap); /* bytes / NOENT */

/* --- A.6 AI host bridge (rust_modules/ai_bridge, spec rev 6 §7.15, §8.6) --- */
void     ttai_init(bool com2_present);
void     ttai_poll(void);
int32_t  ttai_state(void);                                         /* TTAI_STATE_* */
size_t   ttai_model(uint8_t* out, size_t cap);                     /* model name length */
int32_t  ttai_submit(const uint8_t* prompt, size_t len);           /* id >= 1 / AGAIN / err */
int64_t  ttai_read(int32_t id, size_t offset, uint8_t* out, size_t cap, int32_t* status);
         /* copies answer bytes [offset, offset+cap); *status = TTAI_REQ_*; on ERROR the
          * answer buffer holds the ASCII error text. TTOS_ERR_NOENT for unknown ids. */
void     ttai_cancel(int32_t id);
```

5. In Section B nach `ttos_k_uptime_ms` einfügen:

```c
/* NIC (kernel/drivers/e1000.cpp, spec rev 6 §5.8) */
bool     c_net_present(void);
bool     c_net_link_up(void);
int32_t  c_net_rx(uint8_t* buf, size_t cap);          /* frame length, 0 = none, TTOS_ERR_TOOBIG */
int32_t  c_net_tx(const uint8_t* frame, size_t len);  /* 0, TTOS_ERR_AGAIN, TTOS_ERR_INVAL */
/* COM2 UART (kernel/drivers/serial.cpp, spec rev 6 §5.9) */
bool     c_com2_present(void);
size_t   c_com2_read(uint8_t* buf, size_t cap);       /* bytes taken from the RX ring */
size_t   c_com2_write(const uint8_t* buf, size_t len);/* bytes queued in the TX ring */
```

### 8.5 `net_sec`-Verhalten (normativ, Owner rust_drivers)

**smoltcp-Konfiguration:**
- `Interface` mit `HardwareAddress::Ethernet(mac)`, `Config::random_seed` aus `ttcrypto_random`. Zeit: `Instant::from_millis(ttos_k_uptime_ms())`.
- Statischer `SocketSet` mit 40 `SocketStorage`-Plätzen: 16 User-Sockets, 2 Reserve für Listen-Neuaufbau, 8 Scanner-Proben, DHCP, DNS, 2 ICMP (Ping, Scanner-Ping) und Reserve.
- Puffer: User-TCP 8 KiB RX + 8 KiB TX. User-UDP 8 Metadaten-Einträge + 8 KiB Nutzlast je Richtung. Scanner-TCP 512 B RX + 64 B TX. ICMP 4 Pakete / 1 KiB. DNS 4 Anfragen.
- Ohne NIC (`nic_present = false`): Alle Socket-Funktionen außer `close`/`get_info`/`conn_list` liefern `NETDOWN`, `ttnet_poll` tut nichts.

**Device-Schicht (eigene `phy::Device`-Implementierung):**
- `receive`: holt mit `c_net_rx` einen Frame in einen statischen 1536-B-Puffer. Danach `parse` → Firewall-Entscheidung (§9.7) → Capture (§8.5 unten) → erst dann an smoltcp. Verworfene Frames sieht smoltcp nie.
- `transmit`: statischer 1536-B-Puffer. Bei Abschluss: Kill-Switch → verwerfen (`out_blocked`++). Sonst Capture, `c_net_tx`. Bei `AGAIN` wird der Frame verworfen (TCP überträgt neu).
- Zähler `rx/tx_packets`, `rx/tx_bytes` zählen Frames, die tatsächlich angenommen bzw. gesendet wurden. `rx_rate`/`tx_rate` werden in 1000-ms-Fenstern berechnet.

**DHCP:** smoltcp-`dhcpv4`-Socket (Besitzer pid 0, `app = "kernel"`). Bei `Configured`: Adresse, Default-Route, DNS-Server setzen, `dhcp_state = BOUND`, Log einmal pro neuem Lease: `TTOS_NET_DHCP ip=<ip>/<prefix> gw=<gw> dns=<dns>`. Bei `Deconfigured`: Adresse und Route entfernen, `dhcp_state = RUNNING`, Log `TTOS_NET_DHCP state=lost`.

**Sockets:**
- Slot-Tabelle: Handle, smoltcp-`SocketHandle`, Besitzer-pid, App-Name (bei Erzeugung aus dem Sandbox-Modul kopiert; crate-intern `sandbox::app_name(pid)`, pid 0 → `kernel` bzw. `tt-sec` für Scanner), Typ, Zustand, Zähler, Liste „kürzliche Gegenstellen“ (UDP, ≤ 4 Einträge, je 120 s gültig, aktualisiert bei `sendto`/`connect`).
- `connect`: Vorprüfungen §4.6. Danach smoltcp-`connect`. Wechselt ein Socket aus `SynSent` nach `Closed`, ohne je `Established` gewesen zu sein → `CONNREFUSED` (einmal gemeldet, danach Zustand ungebunden).
- `send`/`recv`: nach §4.6. Ein nach `Established` per RST geschlossener Socket meldet `CONNRESET`. Ist der Kill-Switch aktiv → `NETDOWN`.
- `close`: TCP → smoltcp-`close()`. Der Slot geht an den Kernel über („schließend“) und wird frei, sobald der Zustand `Closed` oder `TimeWait` erreicht ist, spätestens nach 5000 ms (dann `abort`). UDP → sofort frei.
- **Listen/Accept:** Der Listen-Socket ist ein smoltcp-TCP-Socket in `Listen`. Wird er `Established`, verschiebt `net_sec` ihn in einen „wartend angenommen“-Slot des Listeners und legt sofort einen neuen Listen-Socket auf demselben Port an (Reserveplätze). `accept` gibt den wartenden Slot als neues Handle heraus. Höchstens eine wartende Verbindung pro Listener. Weitere SYNs werden in dieser Zeit verworfen (`IN_NOSOCK`).
- `conn_abort(id)`: TCP → `abort()`. Ist der Socket ein User-Socket, meldet er danach `CONNRESET`. UDP → Socket auf Fehlerzustand, nächste Operation `CONNRESET`.
- `proc_exited(pid)`: alle Sockets des pid sofort `abort` und frei, Ping/DNS des pid verwerfen.

**Ping:** ICMP-Socket (Identifier `0x5454`). Pro Owner ein Eintrag `{addr, seq, sent_ms}` (höchstens 8 Owner, sonst `LIMIT`). `first = true`: ggf. alten Eintrag verwerfen, Echo senden (Sequenz global aufsteigend), `AGAIN`. `first = false`: `AGAIN`, bis die passende Antwort da ist → Laufzeit in ms, Eintrag frei. Keine Adresse/Link oder Kill-Switch → `NETDOWN`. Ziel außerhalb ohne Gateway → `UNREACH`.

**DNS:** smoltcp-`dns`-Socket mit dem Server aus DHCP. Pro Owner eine Anfrage (höchstens 4, sonst `AGAIN`). `first = true` startet, `first = false` fragt ab. Erstes A-Ergebnis → 0. Fehler/NXDOMAIN → `NOENT`. Punktnotation → sofort 0.

**Scanner** (nur pid 0):
- Prüfung von `req`: Werte nach den Kommentaren in §8.4. `probes_total = host_count × Anzahl Ports` (TCP) bzw. `host_count` (PING), höchstens `TTNET_SCAN_PROBES_MAX`. Sonst `INVAL`. Läuft schon ein Scan → `AGAIN`. Kill-Switch oder nicht konfiguriert → `NETDOWN`.
- `ttnet_poll` startet bis zu `parallel` gleichzeitige Proben (≤ 8 neue pro Aufruf).
- TCP-Probe: `Established` → `OPEN`. Mit `grab_banner` bis zu `min(timeout, 500)` ms auf ≤ 64 Byte warten, dann `abort`. RST → `CLOSED` (nur gezählt). Timeout → `FILTERED` (nur gezählt).
- PING-Probe: eigener ICMP-Socket (Identifier `0x5455`). Antwort → `UP` mit Laufzeit.
- Gespeichert werden höchstens 256 `OPEN`/`UP`-Ergebnisse (weitere nur gezählt). Scanner-Verkehr unterliegt dem Kill-Switch, nicht den Regeln.

**Capture:** Ring mit `TTNET_CAP_RING` Einträgen (Metadaten + bis zu 1514 Byte). Nur während `cap_running` wird jeder Frame (ein- und ausgehend, auch verworfene mit `verdict = 1`), der zum Filter passt, kopiert. `seq` steigt monoton. `cap_data` liefert `NOENT`, wenn der Eintrag überschrieben ist. `cap_start` leert den Ring, `cap_clear` nullt ihn. Beim Stopp bleibt der Inhalt zur Ansicht erhalten.

**Logs (alle über `ttos_k_log`):** `TTOS_NET_DHCP …`, `TTOS_FW_BLOCK …` (§9.7), `TTOS_NET_KILLSWITCH on=<0|1> by=<pid>`.

### 8.6 `ai_bridge`-Verhalten (normativ, Owner rust_drivers)

- Zustandsmaschine nach §7.15.1. `ttai_init(false)` → dauerhaft `NONE`.
- `ttai_poll`: liest ≤ 4096 Byte über `c_com2_read`, parst Kopfzeilen (Puffer 80 Byte) und Nutzlasten, sendet fällige `HELLO`/`PING`, schiebt den Sende-Staging-Puffer (4,2 KiB, statisch) über `c_com2_write` hinaus, prüft Timeouts, prüft `ttnet_killswitch()` (crate-intern) → `BLOCKED`.
- `ttai_submit`: nur in `CONNECTED` (sonst `NETDOWN`), eine laufende Anfrage → `AGAIN`, `len = 0` → `INVAL`, `len > 4096` → `TOOBIG`. Legt `Q` in den Staging-Puffer. Liefert die neue `id`.
- `ttai_read`: nur die aktuelle `id` (sonst `NOENT`). Kopiert ab `offset`. Status nach §8.4. Das Ergebnis bleibt bis zum nächsten `submit` lesbar.
- `ttai_cancel`: läuft die Anfrage noch → `C <id>` senden, Status `ERROR` mit Text `abgebrochen`.
- Antwortpuffer 16384 Byte, statisch. Logs: `TTOS_AI_BRIDGE state=connected model=<m>`, `TTOS_AI_BRIDGE state=waiting`, `TTOS_AI_BRIDGE state=blocked`.

### 8.7 Krypto-Erweiterungen (normativ, Owner rust_drivers)

- **BLAKE3:** Hash-Modus nach der offiziellen Spezifikation (Chunks à 1024 B, Blöcke à 64 B, 7 Runden, Flags `CHUNK_START/END`, `PARENT`, `ROOT`), 32-Byte-Ausgabe, kein Keyed-/Derive-Modus. Nur `u32`-Arithmetik, keine SIMD, FPU-frei (R12). Beliebige Eingabelänge mit Verkettungsstack (≤ 54 Einträge).
- **ChaCha20:** RFC 8439 (32-Bit-Zähler, 96-Bit-Nonce). Nutzt die vorhandene interne Implementierung.
- **Zufall:** `RDRAND` mit Wiederholung, sonst der vorhandene interne Generator aus `ttfs` (gemeinsam genutzt, crate-intern). Ohne `RDRAND` ist die Qualität nicht garantiert (§9.6).
- **`ttcrypto_selftest` – Prüfvektoren:**

| Algorithmus | Eingabe | Erwartet (Hex) |
|---|---|---|
| SHA-256 | `"abc"` | `ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad` |
| BLAKE3 | `""` | `af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262` |
| BLAKE3 | `"abc"` | `6437b3ac38465133ffb63b75273a8db548c558465d79db03fd359c6cd5bd9d85` |
| BLAKE3 | 4100 Byte `i mod 251`: Hash in einem Stück == Hash bei Zufuhr in Stücken von 1, 63, 64, 1023, 1024, 1925 Byte | Konsistenz (interner Inkrement-Zustand) |
| ChaCha20 | RFC 8439 §2.4.2: Schlüssel `00 01 … 1f`, Nonce `00 00 00 00 00 00 00 4a 00 00 00 00`, Zähler 1, Klartext „Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.“ | erste 16 Byte `6e2e359a2568f98041ba0728dd0d6981` |

  Liegt rust_drivers die offizielle BLAKE3-Datei `test_vectors.json` vor, sollen zusätzlich die Längen 1024 und 1025 geprüft werden (Bericht).

---

## 9. Sandbox & Security

### 9.1 Policy von `ttsb_check(pid, cap)` (**geändert**)

| # | Bedingung | Ergebnis |
|---|---|---|
| 1 | `pid == 0` | ALLOW |
| 2 | nicht genau ein Bit aus `TTOS_CAP_ALL_DEFINED` | DENY |
| 3 | pid unbekannt | DENY |
| 4 | **`cap == FS_SYSTEM`** (NET ist **nicht** mehr hart verweigert) | DENY |
| 5 | nicht deklariert | DENY |
| 6 | erteilt | ALLOW |
| 7 | abgelehnt | DENY |
| 8 | sonst | ASK |

AUTO_GRANT bleibt `CONSOLE|GUI|SYSINFO`. `ttsb_cap_describe(NET)` = `Netzwerk und KI-Host-Bridge nutzen`. Sonst wie Rev 5 §9.1.

### 9.2 Manifest-Grammatik, 9.3 Pfad → Capability

unverändert (Rev 5 §9.2, §9.3).

### 9.4 Ablauf bei Syscalls mit Prompt

Wie Rev 5 §9.4. Geändert: Die **Vorab-Freigabe im Selftest-Modus** nimmt nur noch `FS_SYSTEM` aus, schließt also `NET` ein (für `nettest`, `python`, `qjs` im Selftest-Baum). Der Selftest selbst deklariert `net` nicht und bekommt es daher nicht (Prüfung 9 bleibt gültig).

### 9.5 Invarianten (alle Worker)

Wie Rev 5 §9.5. Neu:
- **Netz nur mit Berechtigung:** Jeder Ring-3-Zugriff auf Netz oder KI-Bridge braucht `net` (Popup). Ausnahmen: `NET_INFO`, `NET_CONNS` (`sysinfo`), `NET_CLOSE`.
- **Eingehend Default-Deny** (§9.7). Unbeantwortete Pakete lösen keine RSTs und keine ICMP-Antworten aus (Stealth).
- **Kill-Switch** wirkt auf Frame-Ebene in beide Richtungen und auf die KI-Bridge. Ring 3 kann ihn nicht ausschalten (§9.8).
- **Parser in Rust:** Ethernet-, ARP-, IPv4-, TCP-, UDP-, ICMP-, DHCP- und DNS-Daten sowie das COM2-Protokoll werden ausschließlich in Rust geparst. Der C++-Treiber kopiert nur Bytes.
- **DMA-Sicherheit:** Der NIC schreibt nur in kernel-eigene PMM-Puffer. Kein Puffer wird an Ring 3 gemappt.
- **Capture-Daten** verlassen den Kernel nur in TT-Sec (pid 0) und werden bei `cap_clear` genullt.

### 9.6 Bekannte Einschränkungen (bewusst)

Wie Rev 5 §9.6. Neu: Regeln und Netz-Freigaben nur pro Sitzung. Keine Raw-Sockets für Ring 3. Kein TLS: Verkehr ist im Klartext (auch die KI-Bridge über COM2, die nur den lokalen Host erreicht). Ohne `RDRAND` sind TCP-ISN und DHCP-XID schwächer zufällig. Die Vendor-Integrität beruht auf TOFU-Hashes (`runtimes.lock`) plus Cargo-Prüfsummen.

### 9.7 Firewall-Policy (neu, normativ, Owner rust_drivers)

**Eingehend** (jeder empfangene Frame, in dieser Reihenfolge, erste zutreffende Zeile gilt):

| # | Frame | Entscheidung |
|---|---|---|
| 1 | Kill-Switch aktiv | verwerfen (`in_blocked`++, Grund `KILLSWITCH`, nur ein Ereignis pro Aktivierung, kein Log pro Frame) |
| 2 | ARP | durchlassen |
| 3 | weder IPv4 noch ARP, oder fehlerhaftes IPv4, oder IP-Fragment | still verwerfen (nicht gezählt, außer Fragmenten: `IN_NOSOCK`) |
| 4 | ICMP Typ 0 (Echo-Antwort), 3, 11 | durchlassen |
| 5 | übriges ICMP (insbesondere Typ 8 Echo-Anfrage) | verwerfen, `ICMP_IN` |
| 6 | TCP, passt zu einem bestehenden Socket (4-Tupel, Zustand ≠ `Listen`) | durchlassen |
| 7 | TCP-SYN (ohne ACK) an einen Port mit Listen-Socket | durchlassen **nur**, wenn eine `IN/ALLOW`-Regel passt: `proto ∈ {tcp, any}`, `port` = lokaler Port, `app` = App des Listeners, `pid ∈ {0, pid des Listeners}`. Sonst verwerfen, `IN_DEFAULT`. |
| 8 | übriges TCP | verwerfen, `IN_NOSOCK` (kein RST) |
| 9 | UDP an einen gebundenen Port, Besitzer pid 0 (DHCP, DNS) | durchlassen |
| 10 | UDP an einen gebundenen Port, Absender in den „kürzlichen Gegenstellen“ des Sockets oder gleich dessen Standard-Gegenstelle | durchlassen |
| 11 | UDP an einen gebundenen Port mit passender `IN/ALLOW`-Regel (`udp`/any, Port, App, pid) | durchlassen |
| 12 | UDP an einen gebundenen Port sonst | verwerfen, `IN_DEFAULT` |
| 13 | UDP an einen ungebundenen Port | verwerfen, `IN_NOSOCK` (keine ICMP-Antwort) |

Smoltcp antwortet nie selbst auf Echo-Anfragen (Zeile 5 verwirft sie vorher).

**Ausgehend** (geprüft bei `connect` und `sendto` von Ring 3, also pid ≠ 0):
- Regeln `dir = OUT` in Einfügereihenfolge, die erste passende entscheidet: `proto` passt (oder 0), `port` = Zielport (oder 0), `app` = App des Prozesses (oder `""`), `pid` = pid (oder 0). `BLOCK` → `TTOS_ERR_BLOCKED`, `out_blocked`++, Ereignis `OUT_RULE`. `ALLOW` oder keine Regel → erlaubt.
- Voraussetzung ist immer die Capability `net` (§9.1). Ohne sie kommt der Aufruf gar nicht bis zur Firewall.
- Kernel-Verkehr (DHCP, DNS, Ping/Scanner von TT-Sec/TT-Term/TT-AI) unterliegt keinen Regeln, aber dem Kill-Switch.

**Regeln (`ttnet_fw_add`):**
- `dir = IN`: nur `action = ALLOW`, `proto ∈ {tcp, udp}`, `port ≠ 0`, `app` nicht leer. Sonst `INVAL`.
- `dir = OUT`: `ALLOW` oder `BLOCK`, beliebige Felder.
- `app` ≤ 31 Zeichen `[a-z0-9_-]`, sonst `INVAL`. Eine identische Regel existiert schon → `EXIST`. Mehr als 32 → `LIMIT`. `hits` zählt Treffer.
- Beim Boot gibt es keine Regeln. Sie gelten bis zum Neustart.

**Ereignisse & Logs:** Jede Verwerfung mit Grund (außer Zeile 3 ungezählt) erhöht `in_blocked`/`out_blocked`, setzt `last_block_ms` und schreibt ein Ereignis in den Ring (32, älteste fallen weg). Serial-Log höchstens eine Zeile pro 500 ms:
- `TTOS_FW_BLOCK dir=in proto=<tcp|udp|icmp> dport=<p> src=<ip>:<port> reason=<default_deny|no_socket|icmp>`
- `TTOS_FW_BLOCK dir=out proto=<p> dst=<ip>:<port> pid=<n> app=<a> reason=rule`

### 9.8 Kill-Switch (neu, normativ)

- **Einschalten** (`ttnet_set_killswitch(true, by)`): alle TCP-Sockets `abort` (User-Sockets melden danach `NETDOWN`), Ping/DNS verwerfen (`NETDOWN`), Scanner stoppen, `ai_bridge` → `BLOCKED`. Danach verwirft die Device-Schicht jeden Frame in beide Richtungen. DHCP-Zustand und Adresse bleiben erhalten. Log `TTOS_NET_KILLSWITCH on=1 by=<pid>`.
- **Ausschalten** (`ttnet_set_killswitch(false, 0)`): nur pid 0 durch eine Nutzeraktion (Netz-Menü, TT-Sec, TT-Settings). Die Syscall-Schicht lehnt `on = 0` mit `PERM` ab, TT-AI-Texte schalten nicht aus. Log `TTOS_NET_KILLSWITCH on=0 by=0`.
- `Ctrl+Alt+K`, TT-AI-Regel `netz aus`, `NET_KILLSWITCH(1)` und `ttos.killswitch()` schalten nur **ein**.
- Cmdline `net=off` startet mit aktivem Kill-Switch (Log `on=1 by=0`).

---

## 10. Userspace-ABI (libttos, `ttos.h` FROZEN; Implementierung kernel_core, libm rust_drivers)

### 10.1 Startzustand, 10.2 `user.ld`, 10.3 Verhalten, 10.4 Exit-Codes, 10.6 libm

unverändert (Rev 5 §10.1–§10.4, §10.6).

### 10.5 Standard-C-Header (Owner kernel_core, außer `math.h`)

Wie Rev 5 §10.5. `errno.h` zusätzlich: `EADDRINUSE 98`, `EADDRNOTAVAIL 99`, `ENETDOWN 100`, `ENETUNREACH 101`, `ECONNABORTED 103`, `ECONNRESET 104`, `ENOTCONN 107`, `ECONNREFUSED 111`, `EHOSTUNREACH 113`, `EAFNOSUPPORT 97`. `strerror` kennt sie (Texte über die Rückabbildung §10.7, sonst `"Unbekannter Fehler"`).

### 10.7 Datei-Streams & errno-Abbildung (Owner kernel_core)

Wie Rev 5 §10.7. Die Tabelle `TTOS_ERR_*` → `errno` wird ergänzt:

| TTOS | errno | Wert |
|---|---|---|
| `NETDOWN` | `ENETDOWN` | 100 |
| `CONNREFUSED` | `ECONNREFUSED` | 111 |
| `CONNRESET` | `ECONNRESET` | 104 |
| `NOTCONN` | `ENOTCONN` | 107 |
| `ADDRINUSE` | `EADDRINUSE` | 98 |
| `UNREACH` | `EHOSTUNREACH` | 113 |
| `BLOCKED` | `EACCES` | 13 |

Die Abbildung ist jetzt öffentlich als `ttos_err_to_errno` (§10.8). Rückrichtung bei Mehrdeutigkeit (`EACCES`) weiterhin `PERM`.

### 10.8 Netz-API von libttos (neu; `ttos.h` FROZEN, ändert kernel_core wörtlich)

Änderungen an `userspace/libttos/include/ttos.h`:
1. Im Kopfkommentar `spec rev 4 §10` → `spec rev 6 §10`.
2. Nach `#include "ttos/abi/caps.h"` die Zeile `#include "ttos/abi/net.h"` einfügen.
3. Nach dem Block `/* ---- process --- */`-Abschnitt (vor `const char* ttos_strerror`) einfügen:

```c
/* ---- network & AI bridge (spec rev 6 §4.6, §10.8) --------------------------- */
int64_t ttos_net_socket(uint32_t type);
int64_t ttos_net_bind(int64_t h, uint16_t port);
int64_t ttos_net_listen(int64_t h);
int64_t ttos_net_accept(int64_t h, ttos_sockaddr_t* peer_or_null, int64_t timeout_ms);
int64_t ttos_net_connect(int64_t h, const ttos_sockaddr_t* to, int64_t timeout_ms);
int64_t ttos_net_send(int64_t h, const void* buf, size_t len, int64_t timeout_ms);
int64_t ttos_net_recv(int64_t h, void* buf, size_t len, int64_t timeout_ms);
int64_t ttos_net_sendto(int64_t h, const void* buf, size_t len, const ttos_sockaddr_t* to);
int64_t ttos_net_recvfrom(int64_t h, void* buf, size_t len, ttos_sockaddr_t* from_or_null,
                          int64_t timeout_ms);
int64_t ttos_net_close(int64_t h);
int64_t ttos_net_info(ttos_net_info_t* out);
int64_t ttos_net_conns(ttos_net_conn_t* out, size_t max);
int64_t ttos_net_resolve(const char* name, ttos_sockaddr_t* out, int64_t timeout_ms); /* NUL-terminated */
int64_t ttos_net_ping(const ttos_sockaddr_t* to, int64_t timeout_ms);   /* rtt ms */
int64_t ttos_net_killswitch(uint32_t on);                              /* TTOS_NET_KILL_ON */
int64_t ttos_ai_ask(const char* prompt, size_t len, char* out, size_t cap, int64_t timeout_ms);

/* pure user-space helpers (no syscall) */
int64_t ttos_net_parse_ipv4(const char* s, uint8_t out[4]);  /* "a.b.c.d" -> 0, else TTOS_ERR_INVAL */
size_t  ttos_net_format_ipv4(const uint8_t addr[4], char* out, size_t cap);
        /* writes "a.b.c.d" + NUL if cap allows, returns the length without NUL */
int     ttos_err_to_errno(int64_t err);  /* spec §10.7 table; 0 for err >= 0, EIO for unknown */
```

- Die Wrapper rufen die Syscalls roh auf (`ttos_syscall1…5`). `ttos_net_resolve` übergibt `(name, strlen(name))`. `ttos_ai_ask` terminiert `out` **nicht**.
- `ttos_net_parse_ipv4`: genau vier Dezimalzahlen 0–255 ohne führende Zeichen, Punkte dazwischen, keine Leerzeichen.

`abi/net.h` (neu, FROZEN, legt sched_abi wörtlich an):

```c
/*
 * TTOS 1.0 - Shared ABI: IPv4 networking (sockets, interface info, connections)
 *
 * FROZEN INTERFACE (owner: architect, spec rev 6 §4.6). Kernel side: sched_abi
 * (kernel/syscall/) on top of rust_modules/net_sec (ttnet_*, abi/kernel_rust.h).
 * User side: userspace/libttos (ttos_net_* in ttos.h). Mirrored in rust_modules/abi.rs.
 */
#pragma once

#include "ttos/abi/types.h"

/* Socket types (TTOS_SYS_NET_SOCKET) and protocol ids (connections, rules). */
#define TTOS_NET_TCP            1u
#define TTOS_NET_UDP            2u
#define TTOS_NET_ICMP           3u      /* protocol id only, not a socket type    */

/* Limits */
#define TTOS_NET_SOCK_MAX_PROC  8u      /* open sockets per process                */
#define TTOS_NET_SOCK_MAX       16u     /* open user sockets system-wide           */
#define TTOS_NET_IO_MAX         8192u   /* max bytes per SEND/RECV/SENDTO/RECVFROM */
#define TTOS_NET_UDP_MAX        1472u   /* max UDP payload (no IP fragmentation)   */
#define TTOS_NET_CONN_MAX       32u     /* max entries returned by NET_CONNS       */
#define TTOS_NET_NAME_MAX       253u    /* max DNS name length (NET_RESOLVE)       */
#define TTOS_NET_EPHEMERAL_LO   49152u  /* ephemeral ports 49152..65535            */
#define TTOS_AI_PROMPT_MAX      4096u   /* max prompt bytes (AI_ASK)               */
#define TTOS_AI_ANSWER_MAX      16384u  /* max answer bytes kept per request       */

/* Timeouts of blocking network syscalls (int64 timeout_ms). */
#define TTOS_NET_NOWAIT         0       /* never block, TTOS_ERR_AGAIN instead      */
#define TTOS_NET_FOREVER        (-1)    /* no limit: ACCEPT, SEND, RECV, RECVFROM   */
#define TTOS_NET_TIMEOUT_MAX    600000  /* largest positive timeout                 */

/* TTOS_SYS_NET_KILLSWITCH argument: ring 3 may only switch the kill switch on. */
#define TTOS_NET_KILL_ON        1u

/* TCP states (ttos_net_conn_t.state, 0 for UDP sockets). */
#define TTOS_TCP_CLOSED         0
#define TTOS_TCP_LISTEN         1
#define TTOS_TCP_SYN_SENT       2
#define TTOS_TCP_SYN_RECEIVED   3
#define TTOS_TCP_ESTABLISHED    4
#define TTOS_TCP_FIN_WAIT_1     5
#define TTOS_TCP_FIN_WAIT_2     6
#define TTOS_TCP_CLOSE_WAIT     7
#define TTOS_TCP_CLOSING        8
#define TTOS_TCP_LAST_ACK       9
#define TTOS_TCP_TIME_WAIT      10

/* ttos_net_info_t.dhcp_state */
#define TTOS_NET_DHCP_OFF       0       /* no NIC                                  */
#define TTOS_NET_DHCP_RUNNING   1       /* no lease yet / lease lost               */
#define TTOS_NET_DHCP_BOUND     2       /* lease active, interface configured      */

/* IPv4 socket address: addr in dotted order (10.0.2.2 = {10,0,2,2}), port in host order. */
typedef struct ttos_sockaddr {
    uint8_t  addr[4];
    uint16_t port;
    uint16_t _pad;                      /* must be 0                               */
} ttos_sockaddr_t;
TTOS_STATIC_ASSERT(sizeof(ttos_sockaddr_t) == 8, "ttos_sockaddr_t must be 8 bytes");

/* TTOS_SYS_NET_INFO (cap SYSINFO) */
typedef struct ttos_net_info {
    uint8_t  present;                   /* 1 = NIC found and driver ready          */
    uint8_t  link_up;
    uint8_t  configured;                /* 1 = IPv4 address active                 */
    uint8_t  killswitch;                /* 1 = kill switch engaged                 */
    uint8_t  mac[6];
    uint8_t  prefix_len;
    uint8_t  dhcp_state;                /* TTOS_NET_DHCP_*                         */
    uint8_t  ip[4];
    uint8_t  gateway[4];
    uint8_t  dns[4];                    /* 0.0.0.0 = none                          */
    uint32_t active_conns;              /* sockets not CLOSED (user + kernel)      */
    uint32_t _pad0;
    uint64_t rx_packets;
    uint64_t tx_packets;
    uint64_t rx_bytes;                  /* Ethernet frame bytes                    */
    uint64_t tx_bytes;
    uint64_t in_blocked;                /* inbound frames dropped (firewall, kill switch) */
    uint64_t out_blocked;               /* outbound attempts/frames blocked        */
    uint32_t rx_rate;                   /* bytes/s over the last full second       */
    uint32_t tx_rate;
    uint64_t last_block_ms;             /* uptime of the last block, 0 = never     */
    char     nic[16];                   /* "e1000" or "", NUL-terminated           */
} ttos_net_info_t;
TTOS_STATIC_ASSERT(sizeof(ttos_net_info_t) == 112, "ttos_net_info_t must be 112 bytes");

/* TTOS_SYS_NET_CONNS (cap SYSINFO) */
typedef struct ttos_net_conn {
    uint32_t id;                        /* unique while the socket exists          */
    uint32_t pid;                       /* owner, 0 = kernel (DHCP, DNS, TT-Sec)   */
    uint8_t  proto;                     /* TTOS_NET_TCP / TTOS_NET_UDP             */
    uint8_t  state;                     /* TTOS_TCP_* (0 for UDP)                  */
    uint16_t local_port;
    uint8_t  remote_addr[4];            /* 0.0.0.0 = none                          */
    uint16_t remote_port;
    uint16_t _pad0;
    uint32_t _pad1;
    uint64_t rx_bytes;                  /* payload bytes                           */
    uint64_t tx_bytes;
    char     app[32];                   /* manifest name of the owner, "kernel" for pid 0 */
} ttos_net_conn_t;
TTOS_STATIC_ASSERT(sizeof(ttos_net_conn_t) == 72, "ttos_net_conn_t must be 72 bytes");
```

**Änderungen an `abi/types.h`** (sched_abi, wörtlich, nach `TTOS_ERR_NAMETOOLONG`):

```c
#define TTOS_ERR_NETDOWN     (-23) /* no NIC/link/address, or kill switch active */
#define TTOS_ERR_CONNREFUSED (-24) /* connection attempt reset by the peer      */
#define TTOS_ERR_CONNRESET   (-25) /* established connection reset / aborted    */
#define TTOS_ERR_NOTCONN     (-26) /* socket is not connected                   */
#define TTOS_ERR_ADDRINUSE   (-27) /* local port already in use                 */
#define TTOS_ERR_UNREACH     (-28) /* no route to the destination               */
#define TTOS_ERR_BLOCKED     (-29) /* blocked by a firewall rule                */
```

**Änderungen an `abi/syscall.h`** (sched_abi, wörtlich): Kopfkommentar `spec rev 4 §4.4` → `spec rev 6 §4.4, §4.6`, in der Liste der blockierenden Aufrufe `NET_ACCEPT/CONNECT/SEND/RECV/RECVFROM/RESOLVE/PING, AI_ASK` ergänzen. Nach `TTOS_SYS_TIME` (statt `#define TTOS_SYS_COUNT 28`):

```c
/*      28 reserved: CLIPBOARD (M7) -> TTOS_ERR_NOSYS                                                         */
#define TTOS_SYS_NET_SOCKET   29  /* (uint32 type)                                             handle (>= 1)   */
#define TTOS_SYS_NET_BIND     30  /* (int64 h, uint16 port)                                    0               */
#define TTOS_SYS_NET_LISTEN   31  /* (int64 h)                                                 0               */
#define TTOS_SYS_NET_ACCEPT   32  /* (int64 h, ttos_sockaddr_t* peer_or_null, int64 timeout_ms) handle         */
#define TTOS_SYS_NET_CONNECT  33  /* (int64 h, const ttos_sockaddr_t* to, int64 timeout_ms)    0               */
#define TTOS_SYS_NET_SEND     34  /* (int64 h, const void* buf, size_t len, int64 timeout_ms)  bytes           */
#define TTOS_SYS_NET_RECV     35  /* (int64 h, void* buf, size_t len, int64 timeout_ms)        bytes, 0 = EOF  */
#define TTOS_SYS_NET_SENDTO   36  /* (int64 h, const void* buf, size_t len, const ttos_sockaddr_t* to) bytes   */
#define TTOS_SYS_NET_RECVFROM 37  /* (int64 h, void* buf, size_t len, ttos_sockaddr_t* from, int64 timeout_ms) bytes */
#define TTOS_SYS_NET_CLOSE    38  /* (int64 h)                                                 0               */
#define TTOS_SYS_NET_INFO     39  /* (ttos_net_info_t* out)                                    0               */
#define TTOS_SYS_NET_CONNS    40  /* (ttos_net_conn_t* out, size_t max)                        count           */
#define TTOS_SYS_NET_RESOLVE  41  /* (const char* name, size_t len, ttos_sockaddr_t* out, int64 timeout_ms) 0  */
#define TTOS_SYS_NET_PING     42  /* (const ttos_sockaddr_t* to, int64 timeout_ms)             rtt ms          */
#define TTOS_SYS_NET_KILLSWITCH 43 /* (uint32 on)  only TTOS_NET_KILL_ON allowed from ring 3   0               */
#define TTOS_SYS_AI_ASK       44  /* (const char* prompt, size_t len, char* out, size_t cap, int64 timeout_ms) bytes */
#define TTOS_SYS_COUNT        45
```

**Änderungen an `abi/caps.h`** (sched_abi, wörtlich): Policy-Kommentarzeile `TTOS_CAP_NET -> DENY (no network stack yet)` ersetzen durch `TTOS_CAP_NET -> ASK like other non-auto caps (spec rev 6 §9.1)`. Die Definition wird:

```c
#define TTOS_CAP_NET        (1ull << 7)  /* sockets, ping, DNS, AI host bridge (ASK) */
```

**Änderung an `kernel/proc/proc.hpp`** (sched_abi, wörtlich): Die Deklaration `void boot_selftest();` und ihr Kommentar werden ersetzt durch:

```cpp
// Spawns /bin/selftest.elf (no console) with the argument string `args`
// (may be nullptr; built by kmain from the cmdline tokens nettest=<port> and
// aitest=1, spec rev 6 §3.4). On its exit logs "TTOS_USER_OK" (code 0) or
// "TTOS_USER_FAIL code=<c>".
void boot_selftest(const char* args);
```

---

## 11. Integration, Test & Abnahme

### 11.1 Ablauf nach der Welle

1. (einmalig, rust_drivers in der Welle) `python scripts/vendor_crates.py` – danach eingecheckt.
2. `python scripts/build_iso.py --test`
3. `python scripts/build_iso.py --test --stealth`

Link-Fehler → Owner des fehlenden Symbols (§12.2). Fehlender Marker oder Pflichtzeile → Owner aus §11.3/§11.4. Host-Prüfung fehlgeschlagen → kernel_core (Harness) und der Owner der jeweiligen Gegenstelle.

### 11.2 QEMU & Host-Harness (Owner kernel_core in `build_iso.py`)

**Interaktiv (`--run`):**

```text
qemu-system-x86_64 -M pc -m 512M -cdrom ttos-1.0.iso \
  -drive file=build/ttfs.img,format=raw,if=ide,index=0 \
  -serial stdio -serial tcp:127.0.0.1:4555,server=on,wait=off \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:8000-:8000 \
  -device e1000,netdev=net0,mac=52:54:00:12:34:56 \
  -rtc base=localtime -vga std
```

Vor dem Start gibt `build_iso.py` den Hinweis aus: `[TTOS] KI-Bridge: python scripts/ai_bridge.py (--echo ohne Ollama)`.

**Test (`--test`):**
1. **Ports wählen:** `echo_port` (TCP- **und** UDP-Bind auf `127.0.0.1` mit derselben Nummer, bei Konflikt neu wählen, höchstens 10 Versuche), `ai_port`, `in_port` (frei per Bind auf Port 0, dann schließen).
2. **Host-Dienste** (Threads, nur `127.0.0.1`, vor dem QEMU-Start bereit):
   - **TCP-Echo** auf `echo_port`: sendet nach dem Accept `TTOS-ECHO 1\n` und spiegelt danach jedes Byte. Schließt nach 10 s Leerlauf. Mehrere Verbindungen parallel. Zählt Verbindungen.
   - **UDP-Echo** auf `echo_port`: schickt jedes Datagramm unverändert zurück. Zählt.
   - **KI-Bridge-Attrappe:** TCP-Server auf `ai_port`, nimmt die COM2-Verbindung von QEMU an und bedient sie mit `ttai_host.BridgeSession` im Echo-Modus, Modell `ttos-test` (Antwort `ECHO: <prompt>`). Zählt `Q`-Anfragen.
3. Test-`limine.conf`: `timeout: 0`, `default_entry` 1/2, an jede `cmdline` ` selftest=1 nettest=<echo_port> aitest=1`.
4. QEMU:

```text
qemu-system-x86_64 -M pc -m 512M -cdrom build/ttos-test.iso \
  -drive file=build/ttfs-test.img,format=raw,if=ide,index=0 \
  -serial file:build/serial-test.log -serial tcp:127.0.0.1:<ai_port> \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:<in_port>-:7777 \
  -device e1000,netdev=net0,mac=52:54:00:12:34:56 \
  -rtc base=localtime -vga std -display none -no-reboot
```

5. **Inbound-Sonde:** Die Log-Schleife (alle 250 ms) erkennt die Zeile `TTOS_NET_PROBE_IN port=7777` und startet dann **einmal** einen Thread: bis zu 3 Versuche im Abstand von 1 s, je TCP-Connect auf `127.0.0.1:<in_port>` mit 1 s Timeout, `probe\n` senden, schließen. Fehler sind erlaubt (die Firewall soll blockieren). Merkt sich „Sonde ausgeführt“.
6. Timeout **300 s** (bisher 240). Abbruch bei `TTOS_USER_OK`, `TTOS_USER_FAIL`, `TTOS_PANIC`.
7. Danach Marker-Prüfung (§11.3) und **Host-Prüfung**: TCP-Echo-Verbindungen ≥ 3, UDP-Datagramme ≥ 3, KI-Anfragen ≥ 1, Sonde ausgeführt. Ausgabe `[TTOS][PASS] host checks: tcp=<n> udp=<n> ai=<n> probe=1`, sonst `[TTOS][FAIL] host check: <was>` und Exit 1.
8. Alle Host-Dienste werden am Ende geschlossen (auch bei Fehlern).

### 11.3 Erwartete Marker & Pflichtzeilen (Owner der Prüfung: kernel_core)

**Marker (Reihenfolge verbindlich):**

| # | Marker | Normal | Stealth |
|---|---|---|---|
| 1 | `TTOS_INITRD_OK files=` | ✓ | ✓ |
| 2 | `TTOS_TTFS_FORMAT reason=empty` | ✓ | – |
| 3 | `TTOS_TTFS_OK mode=` | `mode=normal disk=1 unlocked=0` | `mode=stealth disk=0 unlocked=1` |
| 4 | `TTOS_SANDBOX_OK` | ✓ | ✓ |
| 5 | **`TTOS_CRYPTO_OK sha256=ok blake3=ok chacha20=ok`** | ✓ | ✓ |
| 6 | **`TTOS_NET_OK nic=e1000 mac=52:54:00:12:34:56`** | ✓ | ✓ |
| 7 | **`TTOS_COM2_OK`** | ✓ | ✓ |
| 8 | `TTOS_FPU_OK mode=fxsave` | ✓ | ✓ |
| 9 | `TTOS_SCHED_OK` | ✓ | ✓ |
| 10 | `TTOS_WM_OK` | ✓ | ✓ |
| 11 | `TTOS_BOOT_OK` | ✓ | ✓ |
| 12 | `TTOS_PROC_SPAWN pid=1 name=selftest` | ✓ | ✓ |
| 13 | `TTOS_USER_OK` | ✓ | ✓ |

**Pflichtzeilen (beliebige Reihenfolge, vor `TTOS_USER_OK`):**
- aus M5b/M5c unverändert: `[selftest] 16 fpu_basic ok`, `[selftest] 17 fpu_isolation ok`, `[selftest] 19 tt_ui ok`, `[selftest] 20 libm ok`, `[selftest] 21 python ok`, `PY_SELFTEST OK`, `[py] 14 json ok`, `[py] 15 re ok`, `[selftest] 22 stdio_file ok`, `[selftest] 23 js ok`, `[selftest] 24 ts ok`, `[selftest] 25 ts_strip ok`, `JS_SELFTEST OK`, `TS_SELFTEST OK`
- **neu:** `TTOS_NET_DHCP ip=10.0.2.15/24 gw=10.0.2.2`, `TTOS_AI_BRIDGE state=connected model=ttos-test`, `TTOS_FW_BLOCK dir=in proto=tcp dport=7777`, `TTOS_NET_KILLSWITCH on=1`
- **neu:** `[selftest] 26 net_up ok`, `[selftest] 27 net_ping ok`, `[selftest] 28 net_tcp ok`, `[selftest] 29 net_udp ok`, `[selftest] 30 fw_inbound ok`, `[selftest] 31 py_socket ok`, `[selftest] 32 js_socket ok`, `[selftest] 33 ai_bridge ok`, `[selftest] 34 killswitch ok`
- **neu:** `PY_NET_OK`, `JS_NET_OK`

**Verboten** in beiden Läufen (zusätzlich zu Rev 5): `TTOS_CRYPTO_FAIL`, `TTOS_NET_NONE`, `TTOS_COM2_NONE`, `PY_NET_FAIL`, `JS_NET_FAIL`, `[nettest] FAIL`.

### 11.4 Prüfumfang von `selftest` (Owner shell_ui)

Format und Prüfungen **1–25 unverändert** (Rev 5 §11.4). Das Selftest-Manifest bleibt **ohne `net`**. `main` wertet neu `argv` aus: `nettest=<port>` → `echo_port`, `aitest=1` → `ai`. Fehlt `nettest=`, melden 26–32 und 34 `skip`. Fehlt `aitest=1`, meldet 33 `skip`.

Neue Prüfungen. Jede startet ein Kindprogramm über den bestehenden Helfer `spawn_wait_timeout` und verlangt Status 0:

| Nr | Name | Aufruf (Timeout) |
|---|---|---|
| 26 | `net_up` | `/bin/nettest.elf up` (20 s) |
| 27 | `net_ping` | `/bin/nettest.elf ping` (15 s) |
| 28 | `net_tcp` | `/bin/nettest.elf tcp <echo_port>` (20 s) |
| 29 | `net_udp` | `/bin/nettest.elf udp <echo_port>` (15 s) |
| 30 | `fw_inbound` | `/bin/nettest.elf inbound` (20 s) |
| 31 | `py_socket` | `/bin/python.elf /share/python/net_selftest.py <echo_port>` (60 s) |
| 32 | `js_socket` | `/bin/qjs.elf /share/js/net_selftest.js <echo_port>` (60 s) |
| 33 | `ai_bridge` | `/bin/nettest.elf ai` (20 s) |
| 34 | `killswitch` | `/bin/nettest.elf kill` bzw. `kill ai` mit `aitest=1` (15 s) — **immer als letzte Prüfung** |

**`/bin/nettest`** (shell_ui, `userspace/apps/nettest/`, Manifest `name=nettest`, `caps=console,sysinfo,net`, `description=TTOS network self-test`). Aufruf `nettest <unterprüfung> [args]`. Ausgabe pro Lauf `[nettest] <name> ok` (Exit 0) bzw. `[nettest] FAIL <name>: <detail>` (Exit 1). Unbekannte Unterprüfung → Exit 2.

| Unterprüfung | Ablauf |
|---|---|
| `up` | `ttos_net_info`: `present == 1`, `nic == "e1000"`, `mac == 52:54:00:12:34:56`, `killswitch == 0`. Alle 100 ms erneut, bis `configured == 1` (höchstens 15 s). Dann `ip == 10.0.2.15`, `prefix_len == 24`, `gateway == 10.0.2.2`. |
| `ping` | bis zu 3 Versuche `ttos_net_ping(10.0.2.2, 2000)` ≥ 0 |
| `tcp <p>` | `socket(TCP)`, `connect(10.0.2.2:<p>, 5000) == 0`. Bis `\n` lesen (≤ 2 s) == `TTOS-ECHO 1\n`. `send("nettest-tcp 42\n")` == 15. Dieselben 15 Byte zurücklesen (≤ 2 s). `ttos_net_conns` enthält einen Eintrag mit `pid == getpid()`, `app == "nettest"`, `proto == TCP`, `state == ESTABLISHED`, Gegenstelle `10.0.2.2:<p>`, `tx_bytes ≥ 15` (**Prozessbindung**). `close == 0`. |
| `udp <p>` | `socket(UDP)`, `sendto(10.0.2.2:<p>, "nettest-udp") == 11`, `recvfrom(…, 3000) == 11`, gleicher Inhalt, Absender `10.0.2.2:<p>`. `close`. |
| `inbound` | `socket(TCP)`, `bind(7777)`, `listen`. `before = in_blocked`. `ttos_log("TTOS_NET_PROBE_IN port=7777")`. Danach alle 100 ms, höchstens 10 s: `accept(h, NULL, 0)` muss `AGAIN` liefern (jedes andere Ergebnis, insbesondere ein Handle → FAIL „Firewall liess Verbindung durch“). Sobald `in_blocked > before` → ok. `close`. |
| `ai` | `ttos_ai_ask("ping", 4, buf, 256, 10000) == 10` und `buf` beginnt mit `ECHO: ping` |
| `kill [ai]` | `ttos_net_killswitch(1) == 0`, `info.killswitch == 1`. `socket(TCP)`, `connect(10.0.2.2:9, 2000) == NETDOWN`. `ttos_net_ping(10.0.2.2, 1000) == NETDOWN`. Mit `ai`: `ttos_ai_ask("x", 1, buf, 16, 2000) == NETDOWN`. `ttos_net_killswitch(0) == PERM`. `info.killswitch == 1`. |

**`/share/python/net_selftest.py`** (shell_ui). `sys.argv[1]` = Port. Ausgabe `[pynet] <n> <name> ok`, Abschluss `PY_NET_OK` bzw. `PY_NET_FAIL <n>` mit Exit n.

| n | Name | Prüfung |
|---|---|---|
| 1 | `info` | `ttos.net_info()["configured"]` (warten bis 15 s), `ip == "10.0.2.15"` |
| 2 | `tcp` | `with socket.socket() as s:` `settimeout(5)`, `connect(("10.0.2.2", port))`, `recv(64) == b"TTOS-ECHO 1\n"`, `sendall(b"py-hello\n")`, Echo zurück (Schleife bis 9 Bytes) |
| 3 | `udp` | `SOCK_DGRAM`, `sendto(b"py-udp", ("10.0.2.2", port))`, `recvfrom(64)` mit `settimeout(3)` liefert `(b"py-udp", ("10.0.2.2", port))` |
| 4 | `getaddrinfo` | `socket.getaddrinfo("10.0.2.2", 80)[0][4] == ("10.0.2.2", 80)` |
| 5 | `errors` | `connect(("10.0.2.2", 1))` mit `settimeout(6)` wirft `OSError` mit `errno` ∈ {111, 110} |
| 6 | `ping` | `ttos.ping("10.0.2.2") >= 0` |
| 7 | `conns` | Während eine TCP-Verbindung offen ist, enthält `ttos.connections()` einen Eintrag mit `pid == ttos.getpid()` und `app == "python"` |

**`/share/js/net_selftest.js`** (shell_ui, ES-Modul). `scriptArgs[1]` = Port. Ausgabe `[jsnet] <n> <name> ok`, Abschluss `JS_NET_OK` bzw. `JS_NET_FAIL <n>` (`ttos.exit(n)`).

| n | Name | Prüfung |
|---|---|---|
| 1 | `info` | wie Python 1 über `ttos.net_info()` |
| 2 | `tcp` | `const s = socket.connect("10.0.2.2", port, 5000)`, `recv_text(64, 2000) === "TTOS-ECHO 1\n"`, `send_all("js-hello\n")`, Echo zurück, `s.close()` |
| 3 | `udp` | `const u = socket.udp()`, `send_to("10.0.2.2", port, "js-udp")`, `recv_from(64, 3000)` liefert Daten `js-udp` und `host === "10.0.2.2"` |
| 4 | `resolve` | `socket.resolve("10.0.2.2") === "10.0.2.2"` |
| 5 | `errors` | `socket.connect("10.0.2.2", 1, 6000)` wirft `ttos.OSError` mit `code` ∈ {−24, −20} |
| 6 | `closed` | nach `close()` wirft `s.send("x")` `ttos.OSError` mit `code === -14` |

### 11.5 `fpustress`

unverändert (Rev 5 §11.5).

### 11.6 Manuelle Checkliste (nach bestandenem `--test`)

Offene Punkte aus M5a–M5c (Rev 5 §11.6) bleiben. **Neu in M6** (mit `--run`):
- [ ] Top-Bar: Netz-Widget grün mit Raten. Klick öffnet das Menü mit IP `10.0.2.15/24`.
- [ ] TT-Term: `net` zeigt die Daten. `ping 10.0.2.2` antwortet.
- [ ] `python /share/python/examples/portscan.py 10.0.2.2 1-100`: Popup `net` erscheint. Nach „Erlauben“ läuft der Scan, bei „Ablehnen“ kommt `PermissionError`/`OSError 13`.
- [ ] Kill-Switch im Menü an: Widget rot `OFFLINE`, `ping` → `Netzwerk nicht verfuegbar`, TT-AI `Bridge gesperrt`. Aus: alles läuft wieder. `Ctrl+Alt+K` schaltet nur ein.
- [ ] TT-Sec Verbindungen zeigt `python` während `http_get.py`. „App blockieren“ → nächster Start meldet `Von der Firewall blockiert`. Regel entfernen hebt das auf.
- [ ] TT-Sec Firewall: Regel `ein/erlauben/tcp/8000/app=python`, dann `python /share/python/examples/tcp_server.py`, auf dem Host `telnet 127.0.0.1 8000` (oder ein Python-Socket) bekommt `Hallo von TTOS`. Ohne Regel: keine Antwort, Ereignis `Default-Deny`.
- [ ] TT-Sec Scanner `10.0.2.2`, Ports `1-1024`: findet die offenen Loopback-Ports des Hosts, Export nach `/home/security_reports/` (entsperrt).
- [ ] TT-Sec Sniffer zeigt ARP/ICMP/TCP mit Hex-Dump. Hex-Editor ändert eine Datei in `/tmp` und speichert.
- [ ] Crypto: SHA-256(`abc`) = `ba7816bf…15ad`, BLAKE3(`abc`) = `6437b3ac…9d85`, ChaCha20 mit dem RFC-Vektor ergibt `6e2e359a…`.
- [ ] Host: `python scripts/ai_bridge.py --echo` → TT-AI zeigt `Host-KI: echo`, Antworten `ECHO: …`. Mit Ollama (`--model <name>`) echte Antworten, Code-Block → „In TT-Code oeffnen“.
- [ ] `Alt+Space`, `? was ist ein port` → TT-AI beantwortet über die Bridge. `scanne 10.0.2.2 80` startet den Scanner lokal.
- [ ] Stealth-Boot: Netz funktioniert identisch. Boot mit angehängtem `net=off` (Limine-Editor): Widget `OFFLINE` ab Start.

---

## 12. Ownership

### 12.1 FROZEN (nur der Architekt ändert)

| Datei | Umfang | M6 |
|---|---|---|
| `kernel/include/ttos/abi/types.h` | komplett | **ändert sched_abi wörtlich** (§10.8: 7 Fehlercodes) |
| `kernel/include/ttos/abi/syscall.h` | komplett | **ändert sched_abi wörtlich** (§10.8: Nr. 29–44, `COUNT` 45) |
| `kernel/include/ttos/abi/caps.h` | komplett | **ändert sched_abi wörtlich** (§10.8: NET-Kommentar) |
| **`kernel/include/ttos/abi/net.h`** | komplett | **neu, legt sched_abi wörtlich an** (§10.8) |
| `kernel/include/ttos/abi/kernel_rust.h` | komplett | **ändert rust_drivers wörtlich** (§8.4) |
| `kernel/include/ttos/abi/{fs,proc,win}.h` | komplett | unverändert |
| `kernel/proc/proc.hpp` | komplett | **ändert sched_abi wörtlich** (§10.8: `boot_selftest(const char*)`) |
| `kernel/mm/address_space.hpp`, `kernel/fs/initrd.hpp`, `kernel/fs/vfs.hpp` | komplett | unverändert |
| `kernel/gui/wm.hpp`, `kernel/gui/ui.hpp`, `kernel/apps/registry.hpp`, `kernel/drivers/rtc.hpp` | komplett | unverändert |
| `userspace/libttos/include/ttos.h` | komplett | **ändert kernel_core wörtlich** (§10.8) |
| `userspace/tt_ui/include/tt_ui.h` | komplett | unverändert |
| `userspace/runtimes/quickjs/port/qjs_port.h`, `…/ts_strip.h` | komplett | unverändert |
| `kernel/drivers/keyboard.hpp` | `KeySpecial`, `KeyEvent`, öffentliche Methoden | unverändert |
| `kernel/arch/x86_64/idt.hpp` | `InterruptFrame`, `IrqHandlerFn`, öffentliche `Idt`-Methoden | Signaturen unverändert (Semantik §4.2) |
| `scripts/build_micropython.py`, `scripts/build_quickjs.py` | Signatur `build_objects` | unverändert |
| **`scripts/vendor_crates.py`** | **Signatur `verify_offline`** (§2.8) | **neu** |
| **`rust_modules/Cargo.toml`, `rust_modules/.cargo/config.toml`** | **Inhalt nach §2.8** | **neu, legt rust_drivers wörtlich an** |
| `docs/**`, `PLAN.md`, diese Datei, `.agents/state/architecture_spec_rev5.md` | komplett | – |

### 12.2 Schreibrechte pro Worker (exklusiv)

**kernel_core**
- `boot/**`, `Makefile`, `scripts/**` (außer `fetch_runtimes.py`, `build_micropython.py`, `build_quickjs.py`, `vendor_crates.py`), inklusive der neuen **`scripts/ttai_host.py`** und **`scripts/ai_bridge.py`**
- `kernel/main.cpp`, `kernel/linker.ld`, `kernel/include/limine.h`, `kernel/rust_glue.cpp`, `kernel/cxxrt.cpp`
- `kernel/arch/x86_64/{boot.asm,gdt.hpp,gdt.cpp,io.hpp}`
- `kernel/mm/**` (außer `address_space.hpp`)
- `kernel/drivers/{serial,timer,keyboard,rtc,ata}.{hpp,cpp}` (FROZEN-Teile ausgenommen), **neu `kernel/drivers/{pci,e1000}.{hpp,cpp}`**
- `userspace/libttos/**` (außer `include/math.h` und `src/math/**`), inklusive `include/ttos.h` **nur** für die Änderung §10.8

**sched_abi**
- `kernel/arch/x86_64/{idt.hpp,idt.cpp,interrupts.asm}` (`idt.hpp` nur nicht-FROZEN-Teile)
- `kernel/proc/**` (`proc.hpp` nur §10.8), `kernel/syscall/**` (neu u. a. `sys_net.cpp`), `kernel/fs/initrd.cpp`
- `kernel/include/ttos/abi/{types,syscall,caps,net}.h` **nur** für die Änderungen §10.8
- `userspace/runtimes/**` (außer `quickjs/port/mod_tt_ui.c` und `quickjs/port/ts_strip.{h,c}`), `userspace/runtimes/runtimes.lock` (außer `crate:`-Zeilen)
- `scripts/fetch_runtimes.py`, `scripts/build_micropython.py`, `scripts/build_quickjs.py`

**rust_drivers**
- `rust_modules/**` (inklusive `Cargo.toml`, `Cargo.lock`, `.cargo/config.toml`, `vendor/`, `net_sec/`, `ai_bridge/`), `kernel/fs/vfs.cpp`
- `kernel/include/ttos/abi/kernel_rust.h` **nur** für die Änderung §8.4
- **`scripts/vendor_crates.py`**, in `userspace/runtimes/runtimes.lock` **nur** das Anhängen von `crate:`-Zeilen
- `userspace/libttos/include/math.h`, `userspace/libttos/src/math/**`, `userspace/apps/mathtest/**`
- `userspace/runtimes/quickjs/port/ts_strip.{h,c}`, `userspace/share/js/tests/**`

**wm**
- `kernel/gui/**` (außer `wm.hpp`, `ui.hpp`), `kernel/drivers/framebuffer.{hpp,cpp}`
- `userspace/tt_ui/**` (außer `include/tt_ui.h`), `userspace/apps/uidemo/**`, `userspace/runtimes/quickjs/port/mod_tt_ui.c`

**shell_ui**
- `kernel/apps/**` (außer `registry.hpp`)
- `userspace/apps/**` (außer `mathtest/` und `uidemo/`), **neu `userspace/apps/nettest/**`**
- `userspace/share/**` (außer `share/js/tests/**`)

Niemand schreibt in M6 in `userspace/tt_ai/`, `docs/`, `.agents/prompts/` oder `agent_pipeline.py`. Neue interne Header sind erlaubt, wenn sie im eigenen Bereich liegen und nur dort eingebunden werden.

### 12.3 Abhängigkeiten zur Link-Zeit

| Konsument | benötigt von |
|---|---|
| kernel_core (`main.cpp`) | sched_abi (`Initrd`, `proc::init/idle/boot_selftest(args)`), rust_drivers (`Vfs::init`, `ttsb_init`, `ttcrypto_selftest`, `ttnet_init/poll`, `ttai_init/poll`), wm (`Compositor`, `Cursor`, `Framebuffer`) |
| kernel_core (`e1000.cpp`, `serial.cpp`) | sched_abi (`Idt::register_irq_handler` mit Demaskierung) |
| kernel_core (`build_iso.py`) | sched_abi (`build_*.build_objects`), rust_drivers (`vendor_crates.verify_offline`, Cargo-Workspace), alle Userspace-Quellen |
| sched_abi (Kernel) | kernel_core (`as_*`, `Gdt`, `Timer`, `Pmm`, `Heap`, `Rtc`), rust_drivers (`ttsb_*`, `Vfs`, `ttnet_*`, `ttai_*`), wm (`Wm::*`) |
| sched_abi (`python.elf`, `qjs.elf`) | kernel_core (libttos inkl. `ttos_net_*`, `ttos_ai_ask`, `ttos_err_to_errno`), rust_drivers (libm, `ts_strip`), wm (TT-UI, `mod_tt_ui.c`) |
| rust_drivers | kernel_core (`ttos_k_log`, `ttos_k_uptime_ms`, `c_block_*`, `c_net_*`, `c_com2_*`, libttos für `mathtest`), sched_abi (`Initrd`, `abi/net.h`) |
| wm | shell_ui (`apps::*`), sched_abi (`proc::*`), rust_drivers (`ttsb_cap_*`, `Vfs`, `ttnet_get_info/killswitch/set_killswitch`, `ttai_state/model`), kernel_core (`Rtc`, `Keyboard`, `Timer`) |
| shell_ui | wm (`ui::*`, `Wm::*`), sched_abi (`proc::*`, Console, Runtimes), rust_drivers (`Vfs`, `ttsb_*`, `ttcrypto_*`, `ttnet_*`, `ttai_*`, libm), kernel_core (libttos inkl. Netz-API, `Rtc`, `Keyboard`, `Pmm`, `Heap`, `Timer`) |

---

## 13. Arbeitspakete M6

### 13.0 Definition of Done (für alle Pakete)

1. Alle Symbole der Checkliste sind implementiert und signaturgleich mit den FROZEN-Headern.
2. Selbstprüfung (§2.5) für **jede** geänderte oder neue Datei grün, ohne Warnungen aus `-Wall -Wextra` in eigenem Code (Upstream/Vendor ausgenommen).
3. Keine Datei außerhalb der eigenen Ownership verändert, außer den wörtlichen FROZEN-Änderungen aus §12.1. Keine weak-Symbole, keine Platzhalter.
4. Die eigenen Marker und Pflichtzeilen aus §3.4, §8.5–§8.7, §9.7 und §11.3 werden exakt so geloggt.
5. Kein Regress gegenüber M5c (§0.4.8).
6. Abschlussbericht nach §0.4.7.

M5a–M5c (Rev 5 §13) sind abgeschlossen. Die dort genannten Symbole bestehen und behalten ihre Signaturen.

### 13.1 `kernel_core`: E1000, PCI, COM2, MMIO, libttos-Netz-API, Build & Harness

1. **Zuerst:** `ttos.h` wörtlich nach §10.8 ändern.
2. **Treiber:** `pci.{hpp,cpp}`, `e1000.{hpp,cpp}` nach §5.8 (inkl. `c_net_*`), `Vmm::map_mmio` nach §5.1, COM2 in `serial.{hpp,cpp}` nach §5.9 (inkl. `c_com2_*`).
3. **`main.cpp`:** Cmdline-Tokens `net=off`, `nettest=`, `aitest=` (§3.3), Boot-Schritte 7b, 8b, 8c, 12 (§3.4), Hauptschleife (§3.5). Optional die Boot-Zeile auf „M6“.
4. **libttos:** Wrapper und Hilfsfunktionen §10.8, `errno.h`-Werte und -Abbildung §10.5/§10.7, `ttos_strerror`-Texte §5.4.
5. **`build_iso.py`:** Cargo-Build und `verify_offline` (§2.8), `nettest.elf`, neue Share-Dateien, `--run`-Zeile mit NIC/COM2/hostfwd und Hinweis, Test-Harness §11.2 (Ports, Echo TCP/UDP, KI-Attrappe, Sonde, Host-Prüfung, Timeout 300 s), Marker/Pflichtzeilen/Verbote §11.3, `make_test_limine_conf` mit den Zusatz-Tokens.
6. **`scripts/ttai_host.py`, `scripts/ai_bridge.py`** nach §7.15.2 (nur Standardbibliothek).
7. **Eigene Prüfung:** C++-Syntaxprüfung aller geänderten Kernel-Dateien. Testprogramm in `<TEMP>`, das alle neuen libttos-Funktionen referenziert, kompilieren und linken. `python -m py_compile` für alle geänderten Skripte. Ein Host-Selbsttest von `ttai_host.py`: zwei verbundene Sockets (`socket.socketpair`), Gast-Seite per Hand (`HELLO`, `Q 1 4\nping`) → Antwort `T`/`E` prüfen.

**Symbole:** `Pci::*` (intern), `E1000::init`, `Vmm::map_mmio`, `Serial::init_com2`, `c_net_present c_net_link_up c_net_rx c_net_tx c_com2_present c_com2_read c_com2_write`, alle `ttos_net_*`, `ttos_ai_ask`, `ttos_err_to_errno`, `BridgeSession` (Python), `main` in `ai_bridge.py`.

### 13.2 `sched_abi`: ABI-Header, Netz-Syscalls, Scheduler, Runtimes

1. **Zuerst:** `abi/types.h`, `abi/syscall.h`, `abi/caps.h`, neues `abi/net.h`, `proc.hpp` wörtlich nach §10.8.
2. **IDT:** Demaskierung und EOI nach §4.2.
3. **Scheduler/Proc:** E6 (jeder IRQ außer 0), E7 (Neustart-Kontext), E8 (neue Schritte 7 und 8), `boot_selftest(const char* args)`, Vorab-Freigabe nach §9.4 (schließt `NET` ein; die Policy selbst liegt in Rust).
4. **Syscalls 29–44** in `kernel/syscall/sys_net.cpp` nach §4.4/§4.6, inklusive Timeout-Regeln, `ttnet_poll` vor jeder Operation, Kopierregeln, `NET_KILLSWITCH(0)` → `PERM`.
5. **MicroPython:** `port/modsocket.c` (§7.12), `ttos`-Erweiterungen (§7.7), Manifest mit `net`.
6. **QuickJS:** `port/mod_socket.c` (§7.13), Registrierung in `loader.c`, `ttos`-Erweiterungen (§7.9), Manifest mit `net`. `qjs_port.h` bleibt unverändert.
7. **Eigene Prüfung:** Header einzeln (C11 und C++), Kernel-C++-Syntaxprüfung, `build_micropython.py` und `build_quickjs.py` nach `<TEMP>`, Testlink `python.elf`/`qjs.elf` in `<TEMP>` (fehlende fremde Symbole im Bericht).

**Symbole:** Dispatcher-Einträge 29–44, `proc::boot_selftest(const char*)`, `Idt::register_irq_handler` (neue Semantik), MicroPython-Modul `socket` (alle Methoden aus §7.12), `ttos.net_info/connections/ping/killswitch/ai_ask` (Python und JS), JS-Modul `socket` (alle Funktionen/Klassen aus §7.13).

### 13.3 `rust_drivers`: Cargo, smoltcp, net_sec, ai_bridge, Krypto, Sandbox

1. **Zuerst:** `kernel_rust.h` wörtlich nach §8.4. `Cargo.toml` und `.cargo/config.toml` wörtlich nach §2.8.
2. **Vendoring:** `scripts/vendor_crates.py` (§2.8), einmal mit Internet ausführen, `Cargo.lock`, `vendor/` und die `crate:`-Zeilen einchecken. Ohne Netz: CR, alle übrigen Punkte trotzdem fertigstellen (Code muss dann gegen die API von smoltcp 0.12.0 geschrieben sein).
3. **`abi.rs`** spiegelt alle neuen Typen/Konstanten (§8.3). **`lib.rs`** bindet `net_sec` und `ai_bridge` ein.
4. **`net_sec`** nach §8.5, Firewall §9.7, Kill-Switch §9.8, Logs.
5. **`ai_bridge`** nach §7.15.1 und §8.6.
6. **Krypto** nach §8.7 (`ttcrypto_blake3`, `ttcrypto_chacha20`, `ttcrypto_random`, `ttcrypto_selftest`).
7. **Sandbox:** Regel 4 nur noch `FS_SYSTEM`, Vorab-Freigabe-Maske ohne NET-Ausschluss, `ttsb_cap_describe(NET)` = `Netzwerk und KI-Host-Bridge nutzen`, crate-interne Funktion für App-Namen.
8. **`vfs.cpp`:** `strerror`-Texte §5.4.
9. **Eigene Prüfung:** `cargo check` nach §2.5, `vendor_crates.py --verify`, `vfs.cpp`-Syntaxprüfung. Zusätzlich ein Host-Test der reinen Logik (BLAKE3-Vektoren, Firewall-Klassifikation mit handgebauten Frames, Bridge-Parser) in `<TEMP>` mit `rustc --test` auf einer Kopie bzw. per `#[cfg(test)]`-Modulen, die den Kernel-Build nicht beeinflussen.

**Symbole:** alle Funktionen aus §8.4 A.4b, A.5, A.6 sowie `verify_offline`.

### 13.4 `wm`: Top-Bar-Widget, Kill-Switch-Menü, Shortcut

1. Netz-Widget und Netz-Menü nach §6.8, `[AI]`-Farbe nach §6.7, `Ctrl+Alt+K` und `Esc` nach §6.4.
2. Erkennung „offener Prompt mit Cap NET“ für die gelbe Anzeige (wm-intern aus der Prompt-Warteschlange).
3. **Eigene Prüfung:** C++-Syntaxprüfung von `kernel/gui/**`.

**Symbole:** geänderte `Compositor`-Interna (Layout, Zeichnen, Klick-Behandlung, Shortcut).

### 13.5 `shell_ui`: TT-Sec, TT-AI, Spotlight, Apps, Selftest, nettest, Beispiele

1. **TT-Sec** nach §7.14 (sieben Bereiche).
2. **TT-AI** nach §7.15.4, **Spotlight-Launcher** nach §7.15.5.
3. **TT-Term** `net`, `ping` (§7.3), **TT-Monitor**, **TT-Settings** (§7.2).
4. **`userspace/apps/nettest/`** (`main.c`, `app.manifest`) nach §11.4.
5. **Selftest:** `argv`-Auswertung und Prüfungen 26–34 (§11.4). Prüfungen 1–25 und das Manifest bleiben unverändert.
6. **Share:** `python/net_selftest.py`, `js/net_selftest.js`, Beispiele und `README.txt` nach §7.4.
7. **Eigene Prüfung:** C++-Syntaxprüfung der Apps, User-C kompilieren (`selftest`, `nettest`), `python -m py_compile` für die neuen `.py`-Dateien, JS-Dateien in ASCII ohne Konstrukte aus Rev 5 §7.10.5.

**Symbole:** `main` in `selftest` und `nettest`, geänderte `App`-Methoden von TT-Sec, TT-AI, TT-Term, TT-Monitor, TT-Settings, `launcher_query`/`launcher_activate` (Verhalten).

### 13.6 Integrationsreihenfolge

Alle Pakete laufen parallel. Innerhalb der Welle gilt: sched_abi legt **zuerst** die ABI-Header und `proc.hpp` an, rust_drivers **zuerst** `kernel_rust.h` und den Cargo-Rahmen, kernel_core **zuerst** `ttos.h`. Danach vendort rust_drivers smoltcp. Nach der Welle gilt §11.1. Bei Fehlern startet eine **Reparaturwelle** nur mit den betroffenen Ownern und dem Build- bzw. Serial-Log.

### 13.7 Folge-Meilensteine (Vorschau, **nicht** eingefroren, in M6 nicht implementieren)

| Meilenstein | Inhalt | Geplante Schnittstellen |
|---|---|---|
| **M6b TT-AI lokal** | **verschoben aus M6** (siehe §0.2): lokale Mini-LLM-Engine (llama2.c-Port, Ring 3, `/bin/llm.elf`), Modell als zweites Limine-Modul `models.tar` (nur lesend unter `/models`), Integer- oder SSE2-Inferenz, Streaming-Antworten in TT-AI und Spotlight, Auswahl „lokal / Host“ in TT-Settings. Im Stealth-Modus ist lokal der Standard. | Syscall **`READ_AT(fd, off, buf, len)`** oder `MAP_FILE` für Dateien > 48 KiB, Initrd-Modul-Erweiterung in `initrd.hpp`, `AI_ASK`-Routing (lokal vs. Bridge) in `ai_bridge`, Cap `fs_system` für `/models` oder eigene Lese-Ausnahme |
| **M7 Release** | dauerhafte Berechtigungen und Firewall-Regeln (`/system/sandbox.db`), Tresor-Passwort, SMAP, ACPI-Shutdown mit Zero-Trace, UTF-8-Font, Built-in-Apps nach Ring 3, **Zwischenablage**, VirtIO-Net, statische IP, Raw-Capture-Cap für Ring 3, Promise-basierte JS-Sockets, 60-FPS-Feinschliff, Release-ISO | Section B `ttos_k_unix_time`, `power.hpp`, **Syscall 28 `CLIPBOARD`** (+ `tt_ui.h` Copy/Paste), `TTOS_CAP_NET_RAW`, `qjs_port.h`-Erweiterung für Event-Quellen |

---

## 14. Änderungen & Klarstellungen gegenüber Headern und Docs

| ID | Betrifft | Festlegung |
|---|---|---|
| A1–A34 | wie Rev 3–5 | gelten weiter (Archiv Rev 5 §14) |
| A35 | `caps.h`, Rev 5 §9.1 Regel 4 (`NET` hart verweigert) | aufgehoben: `NET` ist ASK (§9.1). Vorab-Freigabe schließt `NET` ein. |
| A36 | `syscall.h` (`TTOS_SYS_COUNT` 28), Rev 5 §4.4 Zeile „≥ 29 NOSYS“ | Nr. 29–44 belegt, `COUNT` = 45, Nr. 28 bleibt reserviert |
| A37 | Rev 5 §13.7 (JS-Netz als `ttos.net`) | ersetzt: eigenes ES-Modul `"socket"` (§7.13) plus `ttos.net_info/connections/ping/killswitch/ai_ask` |
| A38 | Rev 5 §13.7 (Section B `c_net_tx`, `ttnet_*`) | konkretisiert in §8.4 (`c_net_rx/tx/present/link_up`, `c_com2_*`, A.4b–A.6) |
| A39 | Rev 5 §2.2 „kein Cargo, keine externen Crates“, §8.3 „`net_sec/` bleibt leer“ | ersetzt durch Cargo-Workspace mit vendortem smoltcp (§2.8) |
| A40 | Rev 5 §6.7 (`FW: --`) | ersetzt durch das Netz-Widget (§6.8) |
| A41 | Rev 5 §4.3 E6 (nur Tastatur/Maus wecken pid 0) | jeder IRQ außer IRQ 0 (§4.3) |
| A42 | `idt.hpp`/§4.2 (`register_irq_handler` ohne Demaskierung) | demaskiert jetzt (Semantik, Signatur gleich) |
| A43 | `proc.hpp` `boot_selftest()` | jetzt `boot_selftest(const char* args)` |
| A44 | `docs/SECURITY.md` §1 (`CAP_NET_OUTBOUND`, `CAP_NET_RAW_SNIFF`) | M6: eine Cap `net` für ausgehend, Listen und KI-Bridge. Raw/Sniffing nur TT-Sec in Ring 0. `CAP_NET_RAW` folgt in M7. |
| A45 | `docs/SECURITY.md` §2.1 (gelb = „ausgehende Verbindung wartet auf Freigabe“) | umgesetzt als offener `net`-Prompt (§6.8) |
| A46 | `docs/SECURITY.md` §3 Modul 4 (SHA-512, MD5, AES-256, Base64, Poly1305-Verschlüsselung von Dateien) | M6 liefert SHA-256, BLAKE3, ChaCha20 (Auftrag). Weitere Verfahren folgen bei Bedarf in M7. |
| A47 | `docs/ROADMAP.md` Phase 6 („E1000 / VirtIO-Net“, „Lokale Mini-LLM-Engine“) | M6: E1000, Host-Bridge. VirtIO-Net → M7, lokales LLM → M6b. |
| A48 | `docs/ARCHITECTURE.md` (`sys_ai_query`, WSL2-Build) | umgesetzt als `AI_ASK` (Nr. 44). Build ist nativ unter Windows (`build_iso.py`), kein WSL. |
| A49 | `docs/GUI_AND_APPS.md` §3 (Bridge „verschlüsselt“) | M6-Bridge über COM2 ist unverschlüsselt, aber rein lokal (QEMU ↔ Host-Loopback). Verschlüsselung nur bei Netz-Bridges (M7). |
| A50 | `PLAN.md` §4 (`rust_modules/net_sec/` „smoltcp, Firewall, Packet-Inspector“) | umgesetzt (§8.5). Dazu neu `rust_modules/ai_bridge/`. |
| A51 | Rev 5 §11.2 Timeout 240 s | jetzt 300 s |
| A52 | Selftest-Prüfung 9 (`deny_cap_net`) | bleibt gültig: Das Selftest-Manifest deklariert `net` nicht. Netzprüfungen laufen in `/bin/nettest` (eigenes Manifest). |
| A53 | `runtimes.lock` Format | unverändert 3 Felder. Neue Zeilen `crate:<name> <version> sha256=<hex>` (§2.8). |