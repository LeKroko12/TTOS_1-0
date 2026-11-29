# TTOS 1.0 – Architektur-Spezifikation (Interface-Vertrag)

**Revision 5 · Stand 2026-11-28 · Owner: System-Architekt · Gültig für Meilenstein M5c (schließt Roadmap Phase 5 ab: Runtimes & TT-UI)**

> Verbindlich für Orchestrator und alle Worker. Rangfolge bei Widersprüchen:
> (1) diese Spec → (2) FROZEN-Header (§12.1) → (3) `docs/*.md` → (4) `PLAN.md`.
> Rev 5 ersetzt Rev 4. **Alle Verträge aus Rev 4 (M5b) gelten weiter**, soweit Rev 5 sie nicht ausdrücklich ändert (Liste der Änderungen: §14, A21 ff.). Der M5b-Code ist der Ist-Stand und darf nicht regressieren.
> Die Abschnittsnummern §4.3, §4.4, §5.4, §5.6, §6, §6.4, §7, §7.6 und §10 werden von den FROZEN-Headern zitiert und bleiben stabil. Neue Abschnitte: §2.7, §7.9, §7.10, §7.11, §10.7.
> Die `tasks.json` aus der M5b-Welle ist **veraltet**. Der Orchestrator ersetzt sie nach §0.3.
> **In M5c ändert sich kein FROZEN-Header aus Rev 4** (`abi/*.h`, `ttos.h`, `tt_ui.h`, Kernel-`.hpp`). Neu FROZEN sind nur zwei Port-Header und eine Build-Signatur (§12.1).

---

## 0. Lagebild & Auftrag

### 0.1 Ist-Stand (am 28.11.2026 im Repository geprüft)

| Bereich | Stand |
|---|---|
| M5b komplett: FPU-Kontext (E12), Syscall 27 `TIME`, libc-Standard-Header (§10.5), libm (12 Quelldateien), TT-UI (`tt_ui.h`, 37 Funktionen), `uidemo`, `fpustress`, `mathtest`, MicroPython **1.24.1** vendored (`runtimes.lock`: `sha256=a291173d…40ad`), `/bin/python.elf` mit `ttos`, `time`, `tt_ui`, `open()`, REPL | implementiert |
| `build/serial-test.log` vom 20.11.2026 (Lauf `--test --stealth`) | **bestanden**: alle Marker, `[selftest] 16–21 ok`, `[py] 1–13 ok`, `PY_SELFTEST OK`, `TTOS_USER_OK`. Initrd: `files=30`. |
| Lauf `--test` (normal) | Log wurde vom Stealth-Lauf überschrieben. Laut Commit `ff2de4f` bestanden, **vor Wellenstart erneut als Baseline ausführen** (§0.5 P8). |
| Manuelle Checklisten M5a/M5b (§11.6) | vom Nutzer **nicht bestätigt** (kein Nachweis im Repo) |
| `userspace/runtimes/micropython/upstream/` | nur `py/**`, `shared/runtime/gchelper*`, `LICENSE`, `README.md`, `VERSION`. **Kein `extmod/`, kein `lib/`.** Archiv liegt in `build/downloads/micropython-1.24.1.tar.gz`. |
| MicroPython-Port | `MICROPY_PY_IO=0`, `open` über `MICROPY_PORT_BUILTINS`, Datei-Objekt **ohne** Stream-Protokoll. `port/extmod/modplatform.h` überdeckt bewusst den Upstream-Header. `build_micropython.py` schließt `modio.c` aus. |
| libttos `stdio.h` | nur `stdout`/`stderr`, **kein `stdin`, kein `fopen`** |
| libttos `errno.h` / `time.h` | 6 errno-Werte / nur `time_t`, `time`, `clock` (kein `struct tm`, kein `gettimeofday`) |
| libttos `malloc` | lineares First-Fit über eine Blockliste. Für viele kleine Allokationen (QuickJS) zu langsam → eigener Allokator im QuickJS-Port (§7.9.6). |
| TT-Code `[ > Run ]` | `.ttsh` → TT-Term, `.py` → `python <pfad>`, `.js/.ts` → Hinweis „JavaScript-Runtime folgt in M5c“. Syntax-Hervorhebung `CodeLang::JS` gilt für `.js` und `.ts`. |
| `userspace/runtimes/quickjs/` | existiert nicht |
| Syscalls | 0–27, `TTOS_SYS_COUNT` = 28, ≥ 28 → `NOSYS`. `MMAP_ANON` ist Bump-Allokation ab `USER_MMAP_BASE` (`kernel/syscall/syscall.cpp`). |
| Toolchain | wie Rev 4: `clang`/`ld.lld`/`llvm-*` (C:\Program Files\LLVM\bin), `rustc` nightly, QEMU, Python 3 (mit `lzma`/`tarfile`, also `.tar.xz`-fähig). Kein `nasm`, `xorriso`, `make`. |

### 0.2 Ziel von M5c

Nach M5c ist JavaScript/TypeScript gleichwertig zu Python:

- Ein `.js`- oder `.ts`-Skript in TT-Code schreiben, **Run** drücken: Es läuft in TT-Term über `/bin/qjs.elf` (QuickJS, Ring 3).
- Mit dem Modul `tt_ui` öffnet ein Skript Desktop-Fenster mit derselben API wie in Python (`new tt_ui.Window(...)`, `add_button(...)`, …). Das Modul `ttos` spiegelt das Python-Modul `ttos`.
- TypeScript läuft ohne Compiler: Ein Typ-Stripper entfernt die TS-Syntax (definiertes Subset, §7.10) zeichengenau, sodass Zeilen- und Spaltennummern in Fehlermeldungen stimmen.
- Python bekommt die Module `json`, `re` und `io` (StringIO/BytesIO).
- libttos bekommt Datei-Streams (`fopen` & Co., §10.7) sowie `gettimeofday`, `struct tm` und weitere POSIX-Grundlagen, die QuickJS und künftige C-Ports (llama2.c in Phase 6) brauchen.

Abnahme: §11. `python scripts/build_iso.py --test` und `--test --stealth` bestehen.

**Entscheidungen zu den optionalen Punkten des Auftrags:**

| Punkt | Entscheidung | Begründung |
|---|---|---|
| `CLIPBOARD`-Syscall Nr. 28 | **nicht in M5c.** Nr. 28 bleibt für `CLIPBOARD` **reserviert** und liefert weiter `NOSYS`. Umsetzung in M7. | Keine M5c-Funktion braucht eine prozessübergreifende Zwischenablage. Ein sinnvoller Clipboard bräuchte Änderungen an FROZEN-Headern (`syscall.h`, `tt_ui.h`, `wm.hpp`) und an Ring-0-Apps. Das passt zu M7 (Built-in-Apps nach Ring 3). M5c bleibt dadurch ohne Kernel-ABI-Änderung. |
| `fopen` in libttos | **ja**, vollständige Datei-Streams nach §10.7 | Rein im Userspace, ohne Kernel-Änderung. Nötig für C-Ports der Roadmap (llama2.c liest Modelle per `fopen`/`fread`/`fseek`). Erweitert `stdio.h` (Owner kernel_core, nicht FROZEN). |

**Nicht Teil von M5c** (siehe §13.7):
- Typprüfung, `enum`, `namespace`, Decorators, Parameter-Properties, JSX/TSX (§7.10.5)
- `quickjs-libc` (Module `std`/`os`), Worker, `Atomics.wait`, npm/Node-APIs
- Python `os`, `socket`, Threads, `.mpy`
- Netzwerk, LLM, dauerhafte Berechtigungen, Clipboard
- Kernel-Änderungen außer den Built-in-Apps von shell_ui

### 0.3 Regeln für den Orchestrator

1. Gib genau die 5 Schlüssel `kernel_core`, `sched_abi`, `rust_drivers`, `wm`, `shell_ui` aus. Jeder Schlüssel bekommt genau das Paket §13.1 bis §13.5.
2. Jeder Aufgabentext beginnt mit: *„Lies `.agents/state/architecture_spec.md` (Revision 5) vollständig, insbesondere §0.4, §12 und §13.0. Setze Paket §13.n vollständig um. Keine Rückfragen.“* Danach folgen die Kernpunkte des Pakets, die Ownership-Liste aus §12.2 und die Symbol-Checkliste.
3. Erfinde keine neuen Schnittstellen und verschiebe keine Dateien zwischen Workern.

### 0.4 Regeln für alle Worker (verbindlich)

1. Schreibe nur Dateien aus deiner eigenen Ownership (§12.2). FROZEN-Dateien (§12.1) bleiben unverändert. Ausnahme: Die zwei **neuen** FROZEN-Header aus §12.1 legt ihr Owner einmalig **wörtlich** nach dieser Spec an. Brauchst du eine Änderung an fremden oder FROZEN-Dateien, notiere sie in `.agents/state/cr_<worker>.md` (eine Datei pro Worker).
2. Implementiere **jedes** Symbol, das dein Paket nennt (Checkliste in §13.n). Verboten sind `__attribute__((weak))`, Stubs für Symbole anderer Worker, leere Funktionsrümpfe und „TODO“-Platzhalter. Die POSIX-Shims aus §7.9.4 sind keine Stubs in diesem Sinn: Ihr Verhalten ist dort festgelegt.
3. Keine vollständigen Builds nach `build/` während der Welle: Alle Worker teilen sich `build/`. Prüfe deinen Code mit der Selbstprüfung aus §2.5, Ausgaben gehen ins Temp-Verzeichnis. Link-Test und QEMU-Test laufen nach der Welle (§11).
4. C++ im Kernel: keine globalen Objekte mit Konstruktor, keine funktionslokalen `static` mit nichttrivialem Konstruktor, **kein x87/MMX/SSE** (E12), keine Exceptions, kein RTTI. Speicher kommt aus `new`, `kmalloc` oder dem PMM.
5. Texte, die der Kernel oder TT-UI rendert, sind reines **ASCII**. Umlaute werden umschrieben (ae/oe/ue/ss), weil der Font nur 0x20–0x7E kann. Das gilt auch für Fehlermeldungen von `qjs` und `ts_strip`. Code-Kommentare schreibst du auf Englisch.
6. Rückfragen gibt es nicht. Bei Unklarheit wählst du die konservativste Lösung, die zur Spec passt, und notierst sie in `cr_<worker>.md`.
7. Am Ende berichtest du: die geänderten Dateien, die Ausgabe der Selbstprüfung und deine offenen CRs.
8. **Kein Regress:** Bestehende M5a/M5b-Funktionen, -Marker und Selftest-Prüfungen 1–21 sowie `[py] 1–13` müssen unverändert funktionieren.
9. **Fremde Dateien für die Selbstprüfung:** Fehlt eine Datei eines anderen Workers (z. B. `quickjs/upstream/`, `qjs_port.h`), wiederhole die Prüfung am Ende deiner Arbeit. Fehlt sie dann immer noch, notiere das im Bericht. Lege fremde Dateien nie selbst an.

### 0.5 Hinweise zur Pipeline (für den Nutzer, nicht für Worker)

| ID | Befund | Empfehlung |
|---|---|---|
| P1 | `agent_pipeline.py` überschreibt diese Datei mit der End-Ausgabe des Architekten. Diese Datei **ist** diese End-Ausgabe. | – |
| P2 | Die `WORKERS[...]["dir"]`-Angaben sind grob und überschneiden sich. | Maßgeblich ist §12.2. |
| P3 | `worker_template.md` verweist auf „Header aus `include/`“. | Richtig sind `kernel/include/ttos/abi/`, `userspace/libttos/include/`, `userspace/tt_ui/include/` und `userspace/runtimes/quickjs/port/`. |
| P4 | Die veraltete `tasks.json` wird nur ersetzt, wenn der Orchestrator durchläuft. | Bricht er ab, die Datei vor `--resume` löschen. |
| P5 | Die Pipeline baut und testet nichts. | Nach der Welle `python scripts/build_iso.py --test` und `--test --stealth` ausführen (§11). |
| P6 | `build/` und `*.iso` sind in Git eingecheckt (`build/limine/` ist zusätzlich untracked). | In `.gitignore` aufnehmen (Entscheidung des Nutzers). |
| P7 | sched_abi braucht für `scripts/fetch_runtimes.py` **einmalig Internetzugang** zu `bellard.org` (QuickJS, §2.7). MicroPython-`extmod` wird offline aus dem vorhandenen Archiv nachextrahiert. | Den Worker mit Netzwerk laufen lassen oder `quickjs-2025-04-26.tar.xz` vorher selbst nach `build/downloads/` legen. |
| P8 | Der Normal-Lauf von M5b ist nicht als Log belegt. | **Vor** der Welle einmal `python scripts/build_iso.py --test` und `--test --stealth` ausführen und die Logs sichern. Scheitert die Baseline, zuerst eine Reparaturwelle M5b. |
| P9 | Die Boot-Zeile im Serial-Log nennt noch „M5a“. | Kosmetisch, bleibt in M5c unverändert. Kein Marker hängt daran. |

---

## 1. Systemüberblick & Schnittstellen-Matrix

```text
Ring 3   /bin/python.elf                    /bin/qjs.elf                         /bin/<prog>.elf (C11)
         (MicroPython: ttos time tt_ui      (QuickJS: ttos tt_ui console timers
          json re io open())                 TS-Stripper, ES-Module)
            │ C-Aufrufe                         │ C-Aufrufe                          │
         userspace/tt_ui  (TT-UI, §7.6) ────────┴────────────────────────────────────┤
         userspace/libttos (libc, libm, Datei-Streams, Syscall-Stubs, §10) ───────────┘
            │  int 0x80  (§4.4, abi/syscall.h)                               Userspace-ABI (§10)
════════════╪══════════════════════════════════════════════════════════════════════════════════
Ring 0      ▼
         kernel/syscall   Dispatcher, User-Copy, FD-Tabelle, Prompt-Fluss            (sched_abi)
         kernel/proc      Scheduler, FPU-Kontext, Prozesse, ELF, Consoles            (sched_abi)
         kernel/gui       Window-Server, Canvas, Widgets, Popups                     (wm)
         kernel/apps      7 Dock-Apps als ui::App, Spotlight-Launcher               (shell_ui)
         kernel/fs        Vfs-Pfad-API (vfs.cpp) · Initrd (initrd.cpp)             (rust_drivers · sched_abi)
            │  extern "C"  (§8, abi/kernel_rust.h, Section A)
         rust_modules     TTFS v2 · Sandbox-Guard · Crypto                          (rust_drivers)
            │  extern "C"  (Section B)
         kernel/mm, drivers   PMM/VMM/AddressSpace, Heap, ATA, PIT, KBD, RTC          (kernel_core)
         kernel/arch/x86_64   GDT/TSS, boot.asm (kernel_core) · IDT, ISR-Stubs (sched_abi)
════════════════════════════════════════════════════════════════════════════════════════════════
Boot     Limine v8 → kmain (§3)                                                      (kernel_core)
```

| Grenze | Mechanismus | Vertrag | Dateien |
|---|---|---|---|
| Limine → Kernel | Limine-Requests, `limine.conf` | §3 | `main.cpp`, `kernel/include/limine.h`, `boot/limine.conf` |
| ASM ↔ C++ | `extern "C"`, `InterruptFrame` | §4.1, §4.2 | `interrupts.asm`, `boot.asm`, `idt.*`, `gdt.*` |
| Kernel ↔ Ring 3 | `int 0x80`, C11-ABI-Header, FPU-Startzustand | §4.4, §4.5, §10 | `abi/{types,syscall,fs,proc,win,caps}.h`, `ttos.h` |
| C++ ↔ Rust | `extern "C"`, Daten als (ptr, len), Fehlercodes `TTOS_ERR_*` | §8 | `abi/kernel_rust.h`, `rust_modules/abi.rs` |
| C++ ↔ C++ (zwischen Workern) | FROZEN-C++-Header | §4.3, §5–§7 | `proc.hpp`, `address_space.hpp`, `initrd.hpp`, `vfs.hpp`, `wm.hpp`, `ui.hpp`, `registry.hpp`, `rtc.hpp`, `keyboard.hpp` |
| Ring-3-Programm ↔ TT-UI | C11-API | §7.6 | `userspace/tt_ui/include/tt_ui.h` |
| Ring-3-Programm ↔ libc/libm | Standard-C-Header | §10.5–§10.7 | `userspace/libttos/include/**/*.h` |
| Python-Skript ↔ System | MicroPython-Module `ttos`, `time`, `tt_ui`, `json`, `re`, `io`, `open()` | §7.7 | `userspace/runtimes/micropython/port/` |
| **JS/TS-Skript ↔ System** | QuickJS-Module `ttos`, `tt_ui`, Globals `console`, Timer, `scriptArgs` | §7.9, §7.11 | `userspace/runtimes/quickjs/port/` |
| **QuickJS-Port intern (sched_abi ↔ wm)** | C-Funktionen | §7.9.2 | `userspace/runtimes/quickjs/port/qjs_port.h` (FROZEN) |
| **QuickJS-Port ↔ TS-Stripper (sched_abi ↔ rust_drivers)** | C-Funktion `ts_strip` | §7.10.1 | `userspace/runtimes/quickjs/port/ts_strip.h` (FROZEN) |
| Build ↔ Userspace/Runtimes | Verzeichnis-Konvention, Python-Funktion `build_objects` | §2.4, §2.6, §2.7 | `scripts/build_iso.py`, `scripts/build_micropython.py`, `scripts/build_quickjs.py` |

**Welche Sprache wofür:**
- Assembly nur für Einsprungpunkte, Register-/Stack-Tausch und `setjmp`/`longjmp`.
- C++ für Kernel-Kern, Treiber, GUI und Built-in-Apps.
- **Rust für alles im Kernel, was nicht vertrauenswürdige Bytes parst oder verschlüsselt.**
- C11 für Ring-3-Programme, libttos, libm, TT-UI, Runtime-Ports und den TS-Stripper (Ring 3, also kein Rust nötig).
- Python und JavaScript/TypeScript für Nutzer-Skripte und -Apps.

---

## 2. Build- & Toolchain-Vertrag

### 2.1 Kanonischer Build

`python scripts/build_iso.py` ist der **einzige** kanonische Build, unter Windows wie unter Linux. Das `Makefile` delegiert nur.

| Aufruf | Wirkung |
|---|---|
| `python scripts/build_iso.py` | baut Kernel, Rust, libttos (mit libm), TT-UI, alle Programme, `python.elf`, **`qjs.elf`**, `initrd.tar` und `ttos-1.0.iso` |
| `… --run [--stealth]` | Build, dann QEMU interaktiv (§11.2) |
| `… --test [--stealth]` | Build, dann `build/ttos-test.iso`, dann QEMU headless, dann Marker-Prüfung (§11.3). Exit-Code 0 = bestanden. |
| `… --build-dir <pfad>` | alle Zwischen- und Ausgabedateien landen in `<pfad>` statt in `build/` |

Ausgaben wie in Rev 4: `build/ttos.elf`, `build/libttos_rust.a`, `build/user/<prog>.elf` (neu: `qjs.elf`), `build/initrd.tar`, `build/ttfs.img` (wird nie überschrieben) und `ttos-1.0.iso`. Mit `--test` zusätzlich `build/ttos-test.iso`, `build/ttfs-test.img` (frisch genullt) und `build/serial-test.log`.

### 2.2 Flags

- **Kernel C++:** unverändert, inklusive `-mno-80387 -mno-mmx -mno-sse -mno-sse2 -mno-red-zone -mcmodel=kernel -fno-threadsafe-statics -fcheck-new`.
- **Rust:** unverändert (ein Crate `rust_modules/lib.rs`, `staticlib`, `panic=abort`, `code-model=kernel`, `-sse,-sse2`, kein Cargo, keine externen Crates).
- **Userspace C (C11), unverändert seit M5b:**
  - `--target=x86_64-unknown-none-elf -std=c11 -O2 -g -Wall -Wextra -ffreestanding -fno-stack-protector -fno-pic -fno-pie -mcmodel=small -ffunction-sections -fdata-sections -Ikernel/include -Iuserspace/libttos/include -Iuserspace/tt_ui/include`
  - Ziel ist die x86-64-Baseline (SSE2, kein AVX). `-mavx*` und `-march=` sind verboten.
  - `.S`-Dateien übersetzt `clang` mit dem integrierten Assembler.
- **MicroPython (Upstream-, Extmod- und Port-Quellen):** die Userspace-Flags mit diesen Abweichungen:
  - `-std=gnu11` statt `-std=c11`
  - zusätzlich `-Iuserspace/runtimes/micropython/port -Iuserspace/runtimes/micropython/upstream -I<build>/user_obj/micropython` (Reihenfolge verbindlich: `port` vor `upstream`, damit `port/extmod/modplatform.h` gewinnt)
  - Für Upstream-Dateien (`py/`, `extmod/`, `shared/`) dürfen Warnungen per `-Wno-…` abgeschaltet werden, für Port-Dateien nicht.
- **QuickJS (neu, §2.7):** die Userspace-Flags mit diesen Abweichungen:
  - `-std=gnu11` statt `-std=c11`, zusätzlich `-D_GNU_SOURCE -DCONFIG_VERSION=\"2025-04-26\" -fwrapv`
  - zusätzlich `-Iuserspace/runtimes/quickjs/port/compat -Iuserspace/runtimes/quickjs/port -Iuserspace/runtimes/quickjs/upstream` (Reihenfolge verbindlich)
  - **nur für Upstream-Dateien** zusätzlich `-include userspace/runtimes/quickjs/port/compat/qjs_prelude.h` und beliebige `-Wno-…`
  - Port-Dateien (`port/*.c`, `port/*.S`) werden ohne `-include` und ohne `-Wno-…` übersetzt und müssen warnungsfrei sein.
  - Diese Flag-Menge heißt im Folgenden **„QuickJS-Port-Flags“** (für Port-Dateien) bzw. **„QuickJS-Upstream-Flags“**.
- **Userspace-Link (unverändert):**
  ```text
  ld.lld -m elf_x86_64 -nostdlib -static -z max-page-size=0x1000 --gc-sections --strip-debug -T userspace/libttos/user.ld -e _start \
         <Programm-Objekte> <TT-UI-Objekte> <libm-Objekte> <libttos-Objekte> -o build/user/<name>.elf
  ```
  Alle Bibliotheken werden als Objektliste gelinkt (kein Archiv). Unbenutzte Sektionen entfernt `--gc-sections`.

### 2.3 NASM-Subset für `kernel/**/*.asm` (Pflicht, unverändert)

Ohne NASM wandelt `build_iso.py:nasm_to_gas()` die Dateien zeilenweise in GAS (`.intel_syntax noprefix`) um. Jede `.asm` muss deshalb **gleichzeitig gültiges NASM und nach der Umwandlung gültiges GAS** sein.

- **Erlaubt:**
  - Direktiven: `section .text|.rodata|.data|.bss`, `global sym`, `extern sym`, `align N`, `dq ausdruck`
  - globale Labels `name:` und lokale Labels `.name:`
  - Intel-Befehle mit Register- oder Speicheroperanden, deren Größe aus einem Register folgt
  - `[rel sym]` (wird zu `[rip + sym]`) und Hex-Zahlen `0x..`
- **Verboten:**
  - Makros (`%macro`, `%define`, `%rep`), `equ`, `times`, `struc`
  - `db`, `dw`, `dd`, `resb` (nur `dq` ist erlaubt)
  - Größenangaben wie `byte`, `word`, `dword`, `qword`
  - `$`, numerische lokale Labels, `;` innerhalb von Strings

Userspace-Assembly (`*.S`, AT&T oder `.intel_syntax`) ist davon nicht betroffen.

### 2.4 Userspace-Konvention

| Quelle | Ziel in `initrd.tar` |
|---|---|
| `userspace/libttos/src/*.c, *.S`, `userspace/libttos/src/math/*.c` | wird in jedes Programm gelinkt |
| `userspace/tt_ui/src/*.c` | wird in jedes Programm gelinkt (`--gc-sections`) |
| `userspace/apps/<name>/*.c` | `bin/<name>.elf` (`<name>` = `[a-z0-9_]{1,24}`) |
| `userspace/apps/<name>/app.manifest` | `bin/<name>.manifest` (optional, §9.2) |
| MicroPython (§2.6) | `bin/python.elf` |
| `userspace/runtimes/micropython/app.manifest` | `bin/python.manifest` |
| **QuickJS (§2.7)** | **`bin/qjs.elf`** |
| **`userspace/runtimes/quickjs/app.manifest`** | **`bin/qjs.manifest`** |
| `userspace/share/**` | `share/**` (neu: `share/js/**`) |

Format von `initrd.tar`: POSIX-**ustar**, wie in Rev 3 (Pfade ohne führenden `/`, Verzeichnisse mit Typ `5`, `mtime=0`, sortiert). Insgesamt höchstens 256 Einträge (Grenze der Initrd). Erwartet nach M5c: etwa 50 Einträge.

### 2.5 Selbstprüfung pro Worker (schreibt nichts nach `build/`)

```text
C++    : "C:/Program Files/LLVM/bin/clang++.exe" <Kernel-Flags §2.2> -fsyntax-only <datei.cpp>
Header : Datei mit nur '#include "<header>"' anlegen und wie C++ prüfen. ABI-Header zusätzlich als C11:
         clang --target=x86_64-unknown-none-elf -std=c11 -ffreestanding -Ikernel/include -fsyntax-only
Rust   : rustc <Rust-Flags §2.2> --emit=metadata -o <TEMP>/ttos_rust.rmeta rust_modules/lib.rs
User C : clang <Userspace-Flags §2.2> -c <datei.c> -o <TEMP>/x.o      (kompilieren, nicht nur Syntax)
User S : clang --target=x86_64-unknown-none-elf -c <datei.S> -o <TEMP>/x.o
ASM    : python -c "import sys;sys.path.insert(0,'scripts');import build_iso as b;from pathlib import Path;b.nasm_to_gas(Path('<datei.asm>'),Path(r'<TEMP>/x.s'))"
         clang++ --target=x86_64-unknown-none-elf -c <TEMP>/x.s -o <TEMP>/x.o
Python : python scripts/build_micropython.py --build-dir <TEMP>/mp     (nur sched_abi, §2.6)
QJS    : python scripts/build_quickjs.py --build-dir <TEMP>/qjs        (nur sched_abi, §2.7)
QJS-C  : clang <QuickJS-Port-Flags §2.2> -c <port-datei.c> -o <TEMP>/x.o   (wm: mod_tt_ui.c, rust_drivers: ts_strip.c)
Link   : ld.lld wie §2.2 mit Objekten in <TEMP> (nur für eigene Testprogramme, nie nach build/)
Py-Syn : python -m py_compile <datei.py>        (Host-Python, nur Syntax, keine Ausführung)
```

### 2.6 Runtime-Vendoring & Build-Schnittstelle MicroPython (Owner sched_abi)

**Version:** MicroPython **v1.24.1**, fest gepinnt. Ein Wechsel geht nur über eine Spec-Revision.

**`scripts/fetch_runtimes.py`** (geändert in M5c, gilt für beide Runtimes, §2.7): Das Skript ist der einzige Schritt mit Netzwerkzugriff. Es läuft nur manuell, nie im Build.
- Aufruf: `python scripts/fetch_runtimes.py [--only micropython|quickjs]`. Ohne `--only` werden beide Runtimes in der Reihenfolge micropython, quickjs bearbeitet. Exit-Code 0 = Erfolg.
- Pro Runtime:
  1. Download nach `build/downloads/`. Liegt die Datei dort schon, wird nicht erneut geladen.
  2. SHA-256 prüfen gegen `userspace/runtimes/runtimes.lock` (eine Zeile pro Runtime: `<name> <version> sha256=<hex>`). Fehlt die Zeile, wird sie angehängt, mit der Meldung `TOFU: hash recorded`. Weicht der Hash ab, folgt ein Abbruch mit Exit-Code 1.
  3. Zielverzeichnis leeren und **nur** die Whitelist extrahieren (Pfad-Traversal-Schutz wie bisher).
  4. `upstream/VERSION` schreiben.

**MicroPython-Whitelist (erweitert in M5c):** `py/**`, `shared/runtime/gchelper*`, **`extmod/modjson.c`, `extmod/modre.c`, `lib/re1.5/**`**, `LICENSE`, `README.md`. Es wird **kein** weiterer `extmod/`-Header extrahiert (insbesondere nicht `extmod/modplatform.h`, den der Port bereitstellt). Da Archiv und Hash schon vorliegen, läuft die Nachextraktion offline.

Der extrahierte Baum **wird ins Repository eingecheckt**. Der Build läuft offline. Upstream-Dateien werden nie verändert, Anpassungen gehören nach `port/`.

**`scripts/build_micropython.py`:** Python-Schnittstelle (FROZEN-Signatur), aufgerufen von `build_iso.py`.

```python
def build_objects(build_dir: Path, clang: str, user_cflags: list[str]) -> list[Path]:
    """Generate MicroPython headers and compile upstream py/ + extmod/ + port/ sources.

    build_dir   : the build directory of build_iso.py (e.g. build/)
    clang       : absolute path of clang
    user_cflags : the userspace C flags of spec §2.2 (without -c/-o)
    returns     : object files under build_dir/user_obj/micropython/, to be linked into bin/python.elf
    raises      : RuntimeError with a one-line German/English hint, e.g. when upstream/ is missing
                  ("MicroPython fehlt: python scripts/fetch_runtimes.py ausfuehren")
    Writes only below build_dir/user_obj/micropython/. Uses sys.executable for the upstream
    generators (makeqstrdefs.py, makeqstrdata.py, makemoduledefs.py, makeversionhdr.py,
    make_root_pointers.py) and `clang -E` with the same flags as preprocessor.
    """
```

- Standalone: `python scripts/build_micropython.py --build-dir <pfad>` ruft `build_objects` mit den Flags aus §2.2 auf und gibt die Objektliste aus. Exit-Code 0 bedeutet Erfolg.
- Quellen:
  - alle `upstream/py/*.c` außer der expliziten Ausschlussliste. **Neu in M5c:** `modio.c` wird **nicht** mehr ausgeschlossen (`MICROPY_PY_IO=1`, §7.7).
  - **neu:** `upstream/extmod/modjson.c` und `upstream/extmod/modre.c`. Die Dateien aus `lib/re1.5/` werden **nicht** einzeln übersetzt, `modre.c` bindet sie per `#include` ein.
  - alle `port/*.c` und `port/*.S` sowie `shared/runtime/gchelper_generic.c`
  - Alle übersetzten Quellen (inklusive `extmod/`) gehen in den Qstr- und Modul-Scan der Generatoren ein.
- Fehlen `extmod/modjson.c` oder `extmod/modre.c`: `RuntimeError("MicroPython extmod fehlt: python scripts/fetch_runtimes.py --only micropython ausfuehren")`.
- `build_iso.py` (kernel_core) linkt `bin/python.elf` aus diesen Objekten plus TT-UI-, libm- und libttos-Objekten (§2.2) und legt `userspace/runtimes/micropython/app.manifest` als `bin/python.manifest` ab.

### 2.7 Runtime-Vendoring & Build-Schnittstelle QuickJS (neu, Owner sched_abi)

**Version:** QuickJS **2025-04-26** (Fabrice Bellard und Charlie Gordon, MIT-Lizenz), fest gepinnt. Ein Wechsel geht nur über eine Spec-Revision.

| Feld | Wert |
|---|---|
| URL | `https://bellard.org/quickjs/quickjs-2025-04-26.tar.xz` |
| Archiv | `build/downloads/quickjs-2025-04-26.tar.xz` (Python `tarfile`, Modus `r:xz`) |
| Lock-Zeile | `quickjs 2025-04-26 sha256=<hex>` in `userspace/runtimes/runtimes.lock` (TOFU wie §2.6) |
| Ziel | `userspace/runtimes/quickjs/upstream/` (wird vorher geleert) |
| Whitelist | aus dem obersten Verzeichnis des Archivs (Präfix `quickjs-2025-04-26/` wird entfernt): alle regulären Dateien `*.c` und `*.h` **außer** `qjs.c`, `qjsc.c`, `quickjs-libc.c`, `quickjs-libc.h`, `run-test262.c` und `unicode_gen*`; dazu `LICENSE` (falls vorhanden), `VERSION`, `Changelog`, `Makefile` (nur als Referenz, wird nie ausgeführt). Unterverzeichnisse (`examples/`, `tests/`, `doc/`) werden nicht extrahiert. |
| `upstream/VERSION` | wird mit dem Inhalt `2025-04-26` geschrieben |
| Lizenz | Fehlt `LICENSE` im Archiv, gilt der MIT-Kopf in `quickjs.c`. `README.txt` (shell_ui) nennt QuickJS mit Lizenz. |

Ist der Download nicht möglich (kein Netz, Datei fehlt): CR in `cr_sched_abi.md`, alle anderen Punkte trotzdem fertigstellen. **Keine andere Version und keine andere Quelle** (auch nicht `quickjs-ng`) ohne Spec-Revision.

**`scripts/build_quickjs.py`** (neu, FROZEN-Signatur), aufgerufen von `build_iso.py`:

```python
def build_objects(build_dir: Path, clang: str, user_cflags: list[str]) -> list[Path]:
    """Compile the pinned QuickJS library sources + the TTOS port.

    build_dir   : the build directory of build_iso.py (e.g. build/)
    clang       : absolute path of clang
    user_cflags : the userspace C flags of spec §2.2 (without -c/-o)
    returns     : object files under build_dir/user_obj/quickjs/, to be linked into bin/qjs.elf
    raises      : RuntimeError with a one-line hint when upstream/ is missing
                  ("QuickJS fehlt: python scripts/fetch_runtimes.py --only quickjs ausfuehren")
    Writes only below build_dir/user_obj/quickjs/. Derives the QuickJS flags of spec §2.2
    from user_cflags (replace -std=c11 by -std=gnu11, add defines/includes).
    """
```

- Standalone: `python scripts/build_quickjs.py --build-dir <pfad>` ruft `build_objects` mit den Flags aus §2.2 auf und gibt die Objektliste aus. Exit-Code 0 bedeutet Erfolg.
- **Upstream-Quellen:** genau die Bibliotheksquellen der gepinnten Version, also die Objekte von `QJS_LIB_OBJS` im Upstream-`Makefile` **ohne** `quickjs-libc`. Für 2025-04-26 erwartet: `quickjs.c`, `libregexp.c`, `libunicode.c`, `cutils.c`, `dtoa.c`. Die Liste steht explizit in `build_quickjs.py`. Fehlt eine davon: `RuntimeError`.
- **Port-Quellen:** alle `port/*.c` und `port/*.S` (inklusive der Dateien von wm und rust_drivers, §12.2).
- Kein Generator-Schritt (QuickJS liefert seine Tabellen als Header mit).
- `build_iso.py` (kernel_core) linkt `bin/qjs.elf` aus diesen Objekten plus TT-UI-, libm- und libttos-Objekten (§2.2) und legt `userspace/runtimes/quickjs/app.manifest` als `bin/qjs.manifest` ab. Eine `RuntimeError` bricht den Build mit ihrer Meldung ab (Exit ≠ 0).

---

## 3. Boot-Vertrag (unverändert gegenüber Rev 4)

### 3.1 Limine-Requests

Base Revision 2, Protokoll v8, `kernel/include/limine.h` = offizieller v8-Header. Requests: Framebuffer, Memmap, Kernel-File/Cmdline, HHDM, Bootloader-Info, Module (Revision 0). Als Initrd gilt das erste Modul, dessen `path` auf `initrd.tar` endet. Fehlt es: `TTOS_INITRD_MISSING`, der Kernel läuft ohne `/bin` und `/share` weiter.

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
```

Für die Test-ISO gilt: `timeout: 0`, `default_entry: 1` (normal) oder `2` (stealth), und an jede `cmdline` wird ` selftest=1` angehängt.

### 3.3 Kernel-Cmdline

| Token | Bedeutung |
|---|---|
| `mode=normal` / `mode=stealth` | Boot-Modus. Fehlt das Token, gilt `normal`. |
| `selftest=1` | startet `/bin/selftest.elf` |

Unbekannte Tokens werden ignoriert.

### 3.4 Boot-Reihenfolge in `kmain` (normativ)

| # | Schritt | Marker (Serial, Teilstring) |
|---|---|---|
| 1 | `Serial::init`, Prüfung der Limine-Revision, Cmdline parsen | – |
| 2 | `Gdt::init`, `Idt::init` (inklusive Gate 0x80) | – |
| 3 | `Pmm::init`, `Vmm::init` (SMEP, falls verfügbar), `Heap::init` + Prüfung, danach `arch_enable_sse()` | – |
| 4 | `Rtc::init` (ein Fehlschlag ist nur eine Warnung) | – |
| 5 | `Initrd::init(module)` | `TTOS_INITRD_OK files=<n>` |
| 6 | `Ata::init(stealth)`, danach `Vfs::init(stealth)`. Bei `false` nur eine Warnung. | `TTOS_TTFS_OK mode=<normal\|stealth> disk=<0\|1> unlocked=<0\|1>` |
| 7 | `ttsb_init()` | `TTOS_SANDBOX_OK` |
| 8 | `Framebuffer::init`, `Timer::init`, `Keyboard::init`, `Cursor::init` | – |
| 9 | `proc::init()`: erzeugt zuerst das FPU-Template (E12), dann den Rest | `TTOS_FPU_OK mode=fxsave`, danach `TTOS_SCHED_OK` (beide loggt proc) |
| 10 | `Compositor::init(stealth, heap_ok)` | `TTOS_WM_OK windows=16 apps=7` |
| 11 | `Idt::enable_interrupts()` | `TTOS_BOOT_OK` |
| 12 | wenn `selftest=1`: `proc::boot_selftest()` | `TTOS_PROC_SPAWN pid=1 name=selftest`, danach `TTOS_USER_OK` |
| 13 | Hauptschleife (§3.5) | – |

### 3.5 Hauptschleife von pid 0

Die Schleife läuft endlos:
1. `Cursor::poll_and_update()`
2. Alle `Keyboard::poll_event` an `Compositor::handle_key_event`
3. `Compositor::tick_and_render()`
4. `proc::idle()` (der einzige Safe-Point, §4.3)

---

## 4. CPU, Interrupts, Ausführungsmodell, Syscall-ABI

### 4.1 GDT/TSS (unverändert, Owner kernel_core)

| Selektor | Wert | RPL-Variante |
|---|---|---|
| Kernel Code | 0x08 | – |
| Kernel Data | 0x10 | – |
| User Data | 0x18 | **0x1B** (SS in Ring 3) |
| User Code (64-Bit) | 0x20 | **0x23** (CS in Ring 3) |
| TSS | 0x28 | – |

- `TSS.rsp0` setzt ausschließlich der Scheduler, über `Gdt::set_kernel_stack(top)`.
- `IST1` ist für #DF reserviert.
- Kein `swapgs`, keine FS/GS-Basis, kein TLS in Ring 3.

### 4.2 IDT & ISR-Stub-Vertrag (unverändert, Owner sched_abi)

**`ttos::arch::InterruptFrame`** (FROZEN, `idt.hpp`), 176 Bytes:

| Offset | Felder (je 8 Byte) |
|---|---|
| 0x00 | r15, r14, r13, r12, r11, r10, r9, r8 |
| 0x40 | rbp, rdi, rsi, rdx, rcx, rbx, rax |
| 0x78 | vector, error_code |
| 0x88 | rip, cs, rflags, rsp, ss |

**Ablauf im Stub:**
1. `error_code` pushen (0 oder der Wert der CPU), dann `vector`.
2. Sprung nach `isr_common_stub`.
3. Dort werden `rax` … `r15` gepusht, dann `cld`.
4. `mov rdi, rsp`, dann `call isr_dispatch`.
5. **`mov rsp, rax`** (Frame-Swap).
6. Alles poppen, `add rsp, 16`, `iretq`.

**C++-Einsprung:**
```text
extern "C" ttos::arch::InterruptFrame* isr_dispatch(ttos::arch::InterruptFrame* frame);
```

**Gates:** 0–31 Exceptions (0x8E, Vektor 8 nutzt IST1), 32–47 IRQs (0x8E), 0x80 `isr_stub_128` (0xEE).

**Reihenfolge in `isr_dispatch`:**
1. **Vektor < 32**, unterschieden nach der Herkunft:
   - Aus Ring 3: Der Prozess wird beendet, Exit-Code nach §10.4 (Vektor 16 #MF und 19 #XM → −8). Log: `TTOS_PROC_FAULT pid=<n> vec=<v> rip=0x<hex> addr=0x<cr2>`. Danach Scheduler.
   - Aus Ring 0: `TTOS_PANIC vec=<v> rip=…`, Registerdump, `arch_halt`. Das gilt auch für Vektor 7 (#NM), der nie auftreten darf (E12).
2. **IRQ:** Spurious-Prüfung, Handler, EOI, Scheduler-Hook.
3. **0x80:** Syscall-Dispatcher, dann Scheduler-Hook.

**ASM-Exporte:**
- In `interrupts.asm` (sched_abi): `gdt_load`, `tss_load`, `idt_load`, `isr_stub_table[48]`, `isr_stub_128`.
- In `boot.asm` (kernel_core): `arch_halt`, `arch_pause`, `arch_enable_sse` (löscht CR0.EM, setzt CR0.MP, CR4.OSFXSR und CR4.OSXMMEXCPT; `kmain` ruft sie genau einmal in Schritt 3 auf). CR0.TS wird nie gesetzt.

**IRQ-Handler:** IF=0, kurz, nur eigene Ringpuffer und Zähler. Sie rufen nie `proc`, `Wm`, `Vfs`, Rust, `kmalloc` oder `new` auf.

### 4.3 Ausführungsmodell (normativ, zitiert von `proc.hpp` und `kernel_rust.h`, unverändert)

- **E1 Hardware:** Eine CPU, 8259-PIC, PIT mit 1 kHz. Kein SMP, kein APIC.
- **E2 pid 0:** Der Boot-Kontext umfasst `kmain`-Schleife, Compositor, Built-in-Apps und alle Aufrufe von `Vfs` und Rust aus der GUI. pid 0 läuft in Ring 0 auf dem Limine-Stack, mit dem Kernel-PML4.
- **E3 User-Tasks:** eigener Adressraum (§5.1), 16-KiB-Kernel-Stack (4 PMM-Seiten, HHDM), genau ein Thread pro Prozess, dazu eine FPU-Seite (E12).
- **E4 Wechselpunkte:** Tasks wechseln **nur** beim Rücksprung aus einem IRQ oder Syscall (Frame-Swap §4.2).
  - pid 0 wird ausschließlich in `proc::idle()` verdrängt: `idle_safe` setzen, `sti; hlt`, `idle_safe` löschen.
  - Unterbricht ein IRQ pid 0 außerhalb davon, zählt der Scheduler nur und gibt denselben Frame zurück.
- **E5 Gegenseitiger Ausschluss:** User-Code und Syscalls laufen nur, während pid 0 in `idle()` geparkt ist. Syscalls laufen mit IF=0. Kernel-Tabellen (proc, Wm, Heap, Vfs, Rust-State) brauchen deshalb keine Locks.
  - Einzige Ausnahme sind IRQ-Handler (E10).
  - Verboten sind `sti` außerhalb von `idle()` im Syscall-Pfad und Kernel-Threads.
- **E6 Scheduling-Politik** (Hook nach jedem IRQ und Syscall):
  1. Frame des aktuellen Tasks sichern.
  2. pid 0 wählen, wenn es in `idle()` steht **und** mindestens eine dieser Bedingungen gilt:
     - Tastatur- oder Maus-IRQ seit dem letzten Lauf von pid 0
     - pid 0 lief seit ≥ 16 ms nicht
     - kein User-Task ist READY
  3. Sonst läuft der aktuelle User-Task weiter, solange er READY ist und seine Zeitscheibe (< `TIMESLICE_MS` = 10) nicht verbraucht hat.
  4. Sonst kommt der nächste READY-User-Task per Round-Robin dran. Vorher werden Tasks geweckt, deren `retry_at` erreicht ist.
  5. Sonst pid 0.

  Abrechnung: Jeder Timer-Tick zählt auf den laufenden Task. Wenn pid 0 in `idle()` steht und kein User-Task läuft, zählt er auf `idle_ticks`.
- **E7 Blockieren = Neustart:**
  - `frame->rip -= 2`, `rax` bleibt gleich der Syscall-Nummer.
  - Der Task wird BLOCKED mit `retry_at = now + min(10 ms, Restzeit)`.
  - Neustart-Kontext `{nr, rip, start_ms, deadline_ms, prompt_id, prompt_cap}`. Passen `nr` oder `rip` beim Wiedereintritt nicht mehr, wird er verworfen.
  - Timeouts zählen ab dem ersten Eintritt.
- **E8 Abbau beim Ende eines Prozesses** (EXIT, KILL, FAULT), in genau dieser Reihenfolge:
  1. Der Task wird ZOMBIE und kommt aus der Run-Queue.
  2. Ist er der aktuelle Task: `as_activate(nullptr)`.
  3. Ist er FPU-Owner: `fpu_owner = nullptr`, ohne zu speichern (E12).
  4. FDs schließen (bei EXIT werden Puffer zurückgeschrieben, bei KILL/FAULT verworfen).
  5. `as_destroy(as)`
  6. `Wm::proc_exited(pid)`
  7. `ttsb_proc_unregister(pid)`
  8. `console_release`
  9. Kinder an pid 0 umhängen.
  10. `TTOS_PROC_EXIT pid=<n> code=<c>`

  Kernel-Stack und FPU-Seite gibt erst das Abräumen frei (beide werden genullt). Abgeräumt wird über `WAIT`, `poll_exit` oder automatisch nach 60 s bei Elternprozess pid 0.
- **E9 CR3/TSS/FPU:**
  - Vor dem Wechsel zu einem User-Task: `as_activate(task->as)`, `Gdt::set_kernel_stack(task->kstack_top)` und der FPU-Wechsel nach E12.
  - Vor dem Wechsel zu pid 0: `as_activate(nullptr)`. Die FPU wird dabei nicht angefasst.
- **E10 IRQ-Kontext:** IRQ-Handler gelten als nebenläufig. Geteilte Daten sind ausschließlich SPSC-Ringpuffer oder monotone Zähler.
- **E11 Dauer von Syscalls:** keine unbeschränkten Schleifen. Die längste Operation ist eine TTFS-Datei mit 48 KiB.
- **E12 FPU/SSE-Kontext (Owner sched_abi):**
  1. **Kernel ist FPU-frei:** Kernel-C++, Rust und Kernel-Assembly führen **nie** x87-, MMX- oder SSE-Befehle aus. Erlaubte Ausnahmen sind nur `fninit`, `ldmxcsr`, `fxsave64` und `fxrstor64` in `kernel/proc/` (Template und Wechsel) sowie `arch_enable_sse`. Daraus folgt: Der FPU-Zustand eines User-Tasks bleibt in den Registern, während Syscalls, IRQs und pid 0 laufen.
  2. **FPU-Bereich:** Jeder User-Task besitzt eine eigene PMM-Seite (Zugriff über HHDM). Deren erste 512 Byte sind der FXSAVE-Bereich (64-Byte-aligned). Beim Spawn wird der Bereich aus dem Template kopiert. Schlägt die Allokation fehl, liefert `spawn` `NOMEM`.
  3. **Template:** `proc::init()` erzeugt das Template einmal mit `fninit`, `ldmxcsr 0x1F80` und `fxsave64 template`, danach folgt der Log `TTOS_FPU_OK mode=fxsave`. Das ergibt FCW 0x037F, MXCSR 0x1F80 (alle Exceptions maskiert, Round-to-Nearest) und alle x87/XMM-Register gleich 0.
  4. **Owner-Wechsel:** Es gibt eine globale Variable `fpu_owner` (Task* oder `nullptr`). Beim Wechsel im Scheduler zu einem User-Task T mit `T ≠ fpu_owner`:
     - ist `fpu_owner` ein lebender User-Task: `fxsave64 [fpu_owner->fpu_area]`
     - danach `fxrstor64 [T->fpu_area]` und `fpu_owner = T`

     Beim Wechsel zu pid 0 passiert nichts.
  5. **Isolation:** Ein Task sieht nie den FPU-Zustand eines anderen Tasks. Neue Tasks starten mit dem Template, und vor jedem Lauf von T ist dessen eigener Bereich geladen.
  6. **Exceptions:** #MF und #XM aus Ring 3 → Exit-Code −8 (§10.4). #NM tritt nie auf (CR0.TS bleibt 0). Kommt er doch, folgt aus Ring 0 eine Panic und aus Ring 3 ein Fault mit −11.

### 4.4 Syscall-ABI (Grenze Kernel ↔ Ring 3, `abi/syscall.h` FROZEN, in M5c unverändert)

**Konvention:**
- Aufruf über `int 0x80`.
- `rax` = Nummer, Argumente in `rdi, rsi, rdx, r10, r8, r9`.
- Rückgabe in `rax`: ≥ 0 bei Erfolg, `TTOS_ERR_*` bei Fehler.
- Alle anderen Register bleiben erhalten, inklusive x87/SSE-Zustand.
- Relative Pfade gelten relativ zu `/home`. Es gibt kein `chdir`.

**Legende:**
- **Cap**: benötigte Capability, geprüft vor der Aktion (§9.4). `read`/`write` bedeutet `ttsb_cap_for_path(normalisierter Pfad, write)`.
- **Blockiert**: „ja“ = kann warten. „Prompt“ = kann nur wegen eines Popups warten. „–“ = blockiert nie.

| Nr | Syscall | Cap | Blockiert | Semantik / Fehler |
|---|---|---|---|---|
| 0 | `EXIT(code)` | – | – | E8 (Puffer werden zurückgeschrieben). Kehrt nie zurück. |
| 1 | `YIELD()` | – | – | → 0 |
| 2 | `SLEEP_MS(ms)` | – | ja | wartet, bis `uptime ≥ Start+ms`. `ms > 3 600 000` → `INVAL`, `ms = 0` wirkt wie YIELD. → 0 |
| 3 | `GETPID()` | – | – | pid |
| 4 | `UPTIME_MS()` | – | – | ms seit Boot |
| 5 | `WRITE(fd,buf,len)` | fd 1/2: CONSOLE | ja (Console voll) | fd 1/2 mit Console: ≥ 1 Byte in den Console-Ring. Ohne Console: Serial-Zeilen mit Präfix `[pid N] `. fd ≥ 3: in den Puffer ab Offset, nur mit `O_WRITE` (sonst `BADF`), über `FILE_MAX` hinaus → `TOOBIG`. fd 0 → `BADF`. |
| 6 | `READ(fd,buf,len)` | fd 0: CONSOLE | ja (keine Eingabe) | fd 0: ≥ 1 vorhandenes Byte, 0 bei EOF oder ohne Console. fd ≥ 3: ab Offset, 0 = EOF, nur mit `O_READ`. fd 1/2 → `BADF`. |
| 7 | `OPEN(path,len,flags)` | read / write¹ | Prompt | Pfad normalisiert (§5.4). `READ` und/oder `WRITE` ist Pflicht. `CREATE`, `TRUNC`, `APPEND` wie Rev 3. Verzeichnis → `ISDIR`. Datei > `FILE_MAX` → `TOOBIG`. → fd 3…15, sonst `LIMIT`. |
| 8 | `CLOSE(fd)` | – | – | Ein geänderter Puffer wird mit `Vfs::write_all` zurückgeschrieben, dessen Fehler kommt zurück. fd 0–2 → 0. |
| 9 | `STAT(path,len,out)` | read | Prompt | `ttos_stat_t` |
| 10 | `READDIR(path,len,out,max,start)` | read | Prompt | ab Index `start`, `max ≤ 64` → Anzahl (0 = Ende) |
| 11 | `MKDIR(path,len)` | write | Prompt | `EXIST`, `NOENT`, `ROFS` |
| 12 | `UNLINK(path,len)` | write | Prompt | Datei oder leeres Verzeichnis. Geschützt → `PERM`, nicht leer → `NOTEMPTY`. |
| 13 | `RENAME(from,flen,to,tlen)` | write (beide) | Prompt | Ziel existiert → `EXIST` |
| 14 | `MMAP_ANON(len)` | – | – | auf 4 KiB aufgerundet, RW+NX, genullt, insgesamt ≤ `USER_MMAP_LIMIT` (256 MiB), sonst `NOMEM` → User-VA. **Bump-Allokation ab `0x1000_0000_0000`, aufsteigend, ohne Lücken** (darauf baut §7.9.5). |
| 15 | `SPAWN(path,len,args,alen)` | PROC | Prompt | `args ≤ 255` Byte, ≤ 15 Argumente, keine Quotes. Erbt die Console. → pid. `NOEXEC`, `NOENT`, `LIMIT`, `NOMEM`. |
| 16 | `WAIT(pid,status*,flags)` | – | ja | nur direkte Kinder (sonst `SRCH`), `WAIT_NOHANG` → `AGAIN` → pid |
| 17 | `KILL(pid)` | PROC | Prompt | nur direkte Kinder (sonst `PERM`) → 0 |
| 18 | `PROC_LIST(out,max)` | SYSINFO | – | `ttos_proc_info_t[]`, pid 0 zuerst → Anzahl |
| 19 | `SYSINFO(out)` | SYSINFO | – | `ttos_sysinfo_t` |
| 20 | `WIN_CREATE(desc,info)` | GUI | – | §6.5, mehr als 4 pro Prozess → `LIMIT` → Handle ≥ 1 |
| 21 | `WIN_PRESENT(h,dirty\|NULL)` | GUI | – | → 0, fremdes Handle → `BADF` |
| 22 | `WIN_POLL(h,ev,timeout_ms)` | GUI | ja (bei `timeout ≠ 0`) | 1 = Event, 0 = keins |
| 23 | `WIN_DESTROY(h)` | GUI | – | → 0 |
| 24 | `WIN_SET_TITLE(h,title,len)` | GUI | – | auf 55 Byte gekürzt → 0 |
| 25 | `CAP_REQUEST(cap)` | – | Prompt | genau ein Bit (sonst `INVAL`) → 1 oder `PERM` |
| 26 | `LOG(msg,len)` | – | – | Serial `[TTOS][USER] [pid N] <msg>`, auf 256 Byte gekürzt → 0 |
| 27 | `TIME()` | – | – | Sekunden seit 1970-01-01 00:00:00, gerechnet aus `Rtc::now()` (lokale Zeit, keine Zeitzone, Schaltjahre nach Gregor). Liefert `Rtc::now` false → `IO`. |
| 28 | *reserviert: `CLIPBOARD` (M7)* | – | – | **in M5c nicht implementiert** → `NOSYS`. Die Nummer wird nicht anders vergeben. |
| ≥ 29 | – | – | – | `NOSYS` (Socket-Syscalls ab M6, §13.7) |

¹ Bei `OPEN` gilt `write`, sobald `flags` eines von `WRITE`, `CREATE`, `TRUNC` oder `APPEND` enthält.

**FD-Regeln (unverändert):** `TTOS_FD_MAX` = 16. 0–2 sind Console bzw. Serial. Jeder FD ≥ 3 hat einen eigenen Puffer (≤ `FILE_MAX`, `kmalloc`), Offset, Flags, Dirty-Bit und normalisierten Pfad. Beim Freigeben wird der Puffer genullt.

### 4.5 Grenze Kernel ↔ User: Speicherzugriffe (unverändert)

1. Jeder User-Zeiger wird **vor** dem Zugriff mit `as_is_user_range(as_current(), ptr, len, write)` geprüft, sonst `FAULT`. Bei `len == 0` ist jeder Zeiger erlaubt.
2. Eingaben werden genau einmal in Kernel-Puffer kopiert (Schutz gegen TOCTOU).
3. Strings kommen als (ptr, len): `len > TTOS_PATH_MAX-1` → `NAMETOOLONG`, eingebettetes NUL → `INVAL`.
4. Ausgabe-Structs werden erst nach Erfolg geschrieben, vollständig und mit genulltem Padding.
5. Kernel-Stack-Budget pro Syscall: ≤ 2 KiB lokal.

---

## 5. Speicher, Initrd, VFS, TTFS, Treiber (unverändert gegenüber Rev 4)

### 5.1 Speicher & Adressräume (`address_space.hpp` FROZEN, Owner kernel_core)

| Bereich | Adresse | Größe | Rechte |
|---|---|---|---|
| ELF-Image | ab `0x400000` | ≤ 16 MiB | je Segment R, RX oder RW (W^X) |
| Anonymer Speicher | `0x1000_0000_0000` + Bump | ≤ 256 MiB | RW+NX |
| Fenster-Surfaces | `0x2000_0000_0000` + Slot · 16 MiB | Slot 0–3 | RW+NX, nicht dem Adressraum gehörend |
| Stack | `USER_STACK_TOP` − 64 KiB bis `USER_STACK_TOP` | 64 KiB | RW+NX, darunter eine ungemappte Guard-Page |

**Semantik der `as_*`-Funktionen:**
- `as_map_anon` liefert genullte, eigene Frames.
- `AS_WRITE|AS_EXEC` → `false`.
- NX, wenn `Vmm::nx_enabled()` gilt.
- `as_unmap` nullt eigene Frames vor der Freigabe.
- `as_destroy` gibt eigene Frames und Page-Tables frei, aber keine Frames aus `as_map_phys`.
- `as_activate` gleicht die PML4-Einträge 256–511 ab.
- `as_is_user_range` prüft Present, User und (bei `write`) Writable für jede Seite, ohne Überlauf.

Unterhalb von `0x1000_0000_0000` ist im Bereich des anonymen Speichers nichts gemappt. Ein Zugriff dorthin löst #PF aus (Exit −11). §7.9.5 nutzt das als Guard für den QuickJS-Stack.

### 5.2 Initrd (`initrd.hpp` FROZEN, Owner sched_abi)

- USTAR (`name`+`prefix`), Typ `0`/`\0` als Datei, `5` als Verzeichnis.
- ≤ 256 Einträge, fehlende Eltern werden ergänzt.
- `data` zeigt per HHDM in das Modul.
- Top-Level-Verzeichnisse der Initrd (`bin`, `share`) blenden gleichnamige TTFS-Pfade aus.

### 5.3 Gemeinsame Pfad-Konventionen

| Konstante | Wert |
|---|---|
| `TTOS_PATH_MAX` | 256 (inklusive NUL) |
| `TTOS_NAME_MAX` | 63 |
| `TTOS_FILE_MAX` | 48 KiB |

Geschützte Pfade (weder `remove` noch `rename`): `/`, `/system`, `/apps`, `/home`, `/models`, `/tmp`, `/home/vault`.

### 5.4 VFS-Pfad-API (normativ, `vfs.hpp` FROZEN, Owner rust_drivers)

1. **`normalize(cwd, path)`:**
   - `cwd` ist absolut.
   - `.`, `..` (nicht über `/` hinaus) und `//` werden aufgelöst.
   - Ergebnis: absolut, ohne `/` am Ende (außer `/`).
   - Leer → `INVAL`, zu lang → `NAMETOOLONG`, Komponente > 63 → `NAMETOOLONG`.
2. **Routing:** Ist die erste Komponente ein Top-Level-Verzeichnis der Initrd, geht der Zugriff an die Initrd, sonst an TTFS. Nur `kernel/fs/vfs.cpp` ruft `ttfs_rust_*` auf.
3. **Initrd-Einträge:** nur lesbar (Schreiben → `ROFS`). `stat` liefert `read_only=1`, `in_initrd=1`, `inode_id=0`, `perms=USER_READ`.
4. **TTFS gesperrt:** TTFS-Pfade → `LOCKED`. `stat("/")` gelingt immer, `list("/")` liefert dann nur die Initrd-Verzeichnisse.
5. **`list`:**
   - Verzeichnisse zuerst, dann nach Name ohne Groß-/Kleinschreibung.
   - `/` vereint TTFS-Root und Initrd (bei gleichem Namen gewinnt die Initrd).
   - Bei zu kleinem `max`: abgeschnitten, Rückgabe `OK`.
6. **`read_all`:** Datei größer als `cap` → `TOOBIG`. Bei `cap > Länge` wird NUL angehängt.
7. **`write_all`:**
   - Existiert die Datei, wird sie mit `ttfs_rust_overwrite` ersetzt.
   - Sonst wird sie angelegt (`FILE`, `USER_READ|USER_WRITE`, unter `/home/vault` zusätzlich `VAULT_ENC`).
   - Fehlt der Parent → `NOENT`.
8. **`append`:** insgesamt ≤ `FILE_MAX`, sonst `TOOBIG`.
9. **`mkdir`:** `EXIST`, `NOENT`.
10. **`remove`:** Datei oder leeres Verzeichnis, geschützte Pfade → `PERM`.
11. **`rename`:** Initrd-Quelle → `ROFS`, Ziel existiert → `EXIST`, Verschieben in den eigenen Teilbaum → `INVAL`.
12. **`copy`:** nur Dateien. Die Quelle darf in Initrd oder TTFS liegen. Das Ziel wird wie bei `write_all` behandelt.
13. **`initrd_file`:** Zugriff ohne Kopie für den ELF-Loader.
14. **`change_password`:** reicht an `ttfs_rust_change_password` durch.
15. **`strerror`:** deutsche ASCII-Texte (z. B. `"Zugriff verweigert"`). Unbekannte Codes → `"Unbekannter Fehler"`.
16. Die alte Inode-API bleibt unverändert. Neuer Code nutzt nur die Pfad-API.

### 5.5 TTFS v2 (Owner rust_drivers)

**Layout:**

| Block | Inhalt |
|---|---|
| 0 | Superblock, Klartext |
| 1 | Bitmap |
| 2–5 | Inodes (64 × 256 B) |
| 6 | Journal (reserviert) |
| 7–8 | Tag-Tabelle |
| 9–255 | Daten |

**Superblock:** `version=2`, `kdf_id=1` (PBKDF2-HMAC-SHA256), `kdf_iterations=20000`, `tag_table_start=7`, `tag_table_blocks=2`, `data_start=9`, `sb_digest` = SHA-256 über die Bytes `0x00..0xA8`.

**Kryptografie:**
- Nonce = `block_idx (u32 LE) ‖ gen (u64 LE)`. `gen` wird beim Mount auf `max+1024` gesetzt und danach bei jedem Blockschreiben erhöht.
- AAD = `block_idx` (u64 LE).
- KEK = PBKDF2(Passwort, Salt, Iterationen).
- Der VMK wird mit einer neuen zufälligen `master_nonce` pro Rewrap gewrappt.

**Mount-Semantik:**

| Fall | Verhalten |
|---|---|
| Stealth | frisch formatiert, entsperrt, nur auf der RAM-Disk |
| Normal, leer oder ohne Magic | formatieren, Passwort `"ttos"`, `TTOS_TTFS_FORMAT reason=empty`, danach gesperrt |
| Normal, v2 mit gültigem Digest | Mount, gesperrt |
| Normal, sonst | `TTOS_TTFS_CORRUPT`, alle Operationen → `IO`, Rückgabe trotzdem `true` |

**Weitere Semantik:**
- `lock` nullt den VMK.
- `unlink` überschreibt die Blöcke vor der Freigabe.
- Grenzen: 64 Inodes, 12 direkte Blöcke, also ≤ 48 KiB. Kein Journal, keine Absturzkonsistenz.

### 5.6 Tastatur (normativ, `keyboard.hpp` FROZEN-Teile, Owner kernel_core)

- **Spezialtasten:** `KeySpecial` 0–26, numerisch identisch zu `TTOS_KEY_*`.
- **E0-Scancodes:**

| Scancode | Taste |
|---|---|
| 48 | UP |
| 50 | DOWN |
| 4B | LEFT |
| 4D | RIGHT |
| 47 | HOME |
| 4F | END |
| 49 | PAGE_UP |
| 51 | PAGE_DOWN |
| 52 | INSERT |
| 53 | DELETE |
| 1C | ENTER |
| 1D | rechte Strg-Taste |
| 38 | AltGr |

- **F-Tasten:** F1–F10 = 3B–44, F11 = 57, F12 = 58.
- **AltGr im DE-Layout:** Die Taste setzt nicht `alt`. Sie erzeugt diese Zeichen:

| Kombination | Zeichen |
|---|---|
| AltGr+Q | `@` |
| AltGr+7 | `{` |
| AltGr+8 | `[` |
| AltGr+9 | `]` |
| AltGr+0 | `}` |
| AltGr+ß | `\` |
| AltGr++ | `~` |
| AltGr+< | `\|` |

- **Auto-Repeat:** erzeugt weitere `pressed=true`-Events. Break-Codes erzeugen `pressed=false`.
- **Strg:** Solange Strg gedrückt ist, ist `ch` der ungeshiftete Kleinbuchstabe.
- **Spezialtasten:** `ch = 0`.
- **Nur ASCII:** `ch` liegt in 0x20–0x7E oder ist 0.

### 5.7 RTC, Timer, ATA

- **`Rtc::now`:** konsistent gelesen (Update-in-Progress, BCD und 12h werden behandelt). QEMU läuft mit `-rtc base=localtime`. `Rtc::now` ist die Quelle für Syscall 27.
- **Timer:** unverändert.
- **ATA:** PIO auf dem Primary Master. `Ata::init(false)` lädt das Image in die RAM-Kopie (CR-1). Schreiben spiegelt auf die Disk, außer im Stealth-Modus. Kanonisch ist `-M pc`.

---

## 6. Window-Server & TT-UI (Kernel-Toolkit, Owner wm, unverändert gegenüber Rev 4)

### 6.1 Komponenten

| Komponente | Aufgabe |
|---|---|
| `Compositor` | Pixel-Pipeline, Dirty-Rects, Dekorationen, Top-Bar, Dock, Overlays |
| `Wm` (FROZEN-Fassade) | API für alle anderen Worker |
| `ui.hpp` (FROZEN) | `App`, `Canvas`, Widgets, Text-Modelle (nur Kernel) |

Die Ring-3-Bibliothek TT-UI (§7.6) ist davon **getrennt**. Sie zeichnet in die User-Surface und nutzt nur die Syscalls 19–24.

### 6.2 Fenstermodell

- Höchstens 16 Fenster. IDs sind global eindeutig, ≥ 1, und werden nicht wiederverwendet.
- **Built-in-Fenster:** eine `App` pro `app_id`, Größe aus der Registry, Mindestgröße 320×200, Resize-Griff 12×12.
- **User-Fenster:** Surface, feste Größe, lassen sich nur minimieren und schließen.
- Dekorationen zeichnet der Kernel: Titelleiste 36 px, Ampel-Buttons, Schatten, Radius 10.
- Ein Klick holt das Fenster nach vorn und gibt ihm den Fokus.

**App-Lebenszyklus:** `launch` → `create()` → Fenster → `on_create` → `paint`. Beim Schließen `on_close_request()`; bei `true` wird die App per `delete` freigegeben. `Window::close()` wird bis zum Ende des Callbacks aufgeschoben.

### 6.3 Rendering

- Höchstens 60 FPS. Pro Frame wird die Vereinigung der Schäden neu gezeichnet.
- `on_tick` alle 100 ms.
- User-Surfaces liest der Compositor direkt über die HHDM. Tearing ist erlaubt.

### 6.4 Globale Shortcuts & Eingabe-Routing (normativ)

| Taste | Aktion |
|---|---|
| `Alt+Space` | Spotlight ein/aus |
| `Alt+Tab` | nächstes nicht minimiertes Fenster |
| `Alt+F4` | Schließ-Anfrage an das fokussierte Fenster |
| `Ctrl+Alt+T` | `Wm::launch("term")` |
| `F2` | Theme hell/dunkel |
| `Esc` | schließt Spotlight oder Systemmenü, nur wenn eines davon offen ist |

**Priorität:**
1. Berechtigungs-Popup (nur `Esc` = Ablehnen, und Mausklicks)
2. Unlock-Dialog
3. Spotlight
4. globale Shortcuts
5. fokussiertes Fenster: `App::on_key` bekommt nur `pressed`-Events, ein User-Fenster bekommt `TTOS_EV_KEY_DOWN`

**Maus:**
- Events gehen an das Fenster unter dem Cursor. Ein Drag bleibt beim Fenster, in dem er begonnen hat.
- Doppelklick: ≤ 400 ms und ≤ 4 px.
- Mausrad über IntelliMouse. Es gibt kein `WHEEL`-Event für User-Fenster.

### 6.5 User-Fenster (Vertrag mit sched_abi)

**`WIN_CREATE`:**
1. `Wm::uwin_create` klemmt die Größe auf `MIN/MAX`, setzt `stride_px = width` und legt eine physisch zusammenhängende, genullte Surface an.
2. Die Syscall-Schicht mappt die Surface in einen freien Slot (`as_map_phys`, `AS_WRITE`).
3. Sie setzt `info.surface` und kopiert `info` zum User.
4. Schlägt das Mapping fehl: `uwin_destroy` und `NOMEM`.

**Events:**
- Ring mit 64 Einträgen pro Fenster. Aufeinanderfolgende `MOUSE_MOVE` werden zusammengefasst. Ist der Ring voll, fällt das älteste Event weg.
- Koordinaten sind relativ zum Inhalt.
- `FOCUS_IN/OUT` beim Fokuswechsel.
- `REDRAW` nach einem Theme-Wechsel und nach dem Wiederherstellen aus dem Dock.

**Schließen:** Ein Klick auf Schließen erzeugt `TTOS_EV_CLOSE`. Existiert das Fenster 5 s später noch, folgt `proc::kill(owner)`.

**Abbau:** `uwin_destroy` gibt die Surface frei, `proc_exited` räumt alles der pid ab. Neue Fenster starten kaskadiert ab (120, 80) in Schritten von +28 px.

### 6.6 Berechtigungs-Popups

- `prompt_open(pid, name, cap)`: FIFO mit ≤ 8 Einträgen (sonst `LIMIT`).
- Immer nur ein Popup sichtbar: modal, mittig, oberste Ebene. Inhalt:

```text
<name> (PID <n>) moechte:
<ttsb_cap_describe(cap)>
Berechtigung: <ttsb_cap_keyword(cap)>      Automatisch abgelehnt in <s> s
[ Ablehnen ]  [ Erlauben ]
```

- Erlauben geht nur per Maus. `Esc` lehnt ab, `Enter` wird ignoriert.
- Nach 30 s oder wenn der Prozess stirbt, gilt das Popup als abgelehnt.
- `prompt_state` liefert 0 (offen), 1 (erlaubt) oder 2 (abgelehnt). Ein endgültiger Zustand wird genau einmal ausgeliefert.
- Log: `TTOS_PROMPT pid=<n> cap=<kw> result=<allow|deny|timeout>`.

### 6.7 Top-Bar, Dock, Overlays

- **Top-Bar (28 px):** `[TT]`-Menü, Titel des fokussierten Fensters, Badge Stealth bzw. TTFS-Zustand, `FW: --`, `[AI]` und die Uhr `HH:MM`.
- **Dock:** Registry-Reihenfolge, ein Punkt unter laufenden Apps.
- **Spotlight:** bis zu 8 Treffer, ↑/↓ wählt aus, `Enter` aktiviert, `Esc` schließt.
- **Toasts:** oben rechts, 3 s, höchstens 4.
- **Unlock-Dialog:** beim Boot, wenn TTFS gesperrt ist. Das Passwortfeld wird nach Gebrauch genullt.

---

## 7. Apps, Programme & Runtimes

### 7.1 Registry & Dock-Reihenfolge (`registry.hpp` FROZEN, unverändert)

| Index | `id` | Titel | Glyphe | Standardgröße | Erweiterungen |
|---|---|---|---|---|---|
| 0 | `term` | TT-Term | `>_` | 720×440 | `ttsh` |
| 1 | `code` | TT-Code | `{}` | 820×540 | `txt py js ts c h cpp hpp rs md cfg conf ttsh` |
| 2 | `files` | TT-Files | `[]` | 760×480 | – |
| 3 | `sec` | TT-Sec | `#` | 780×500 | – |
| 4 | `ai` | TT-AI | `AI` | 600×460 | – |
| 5 | `monitor` | TT-Monitor | `%` | 760×480 | – |
| 6 | `settings` | TT-Settings | `*` | 640×460 | – |

`app_for_path` liefert den ersten Treffer. `.py`, `.js` und `.ts` öffnen sich also in TT-Code und werden dort mit Run ausgeführt. `.mjs` ist nicht registriert (Start nur über TT-Term, §7.3).

### 7.2 Built-in-Apps (Ring 0)

Der Umfang aus Rev 4 bleibt erhalten:
- **TT-Term:** Shell, Scrollback, Verlauf, Tab-Vervollständigung, Console-Prozesse, Ctrl+C/D/L, `python`
- **TT-Code:** Editor, Hervorhebung, `Ctrl+S`/`Ctrl+N`, Pfadleiste, Rückfrage vor dem Schließen, Run für `.ttsh`/`.py`
- **TT-Files:** Seitenleiste, Liste, Dateioperationen, Unlock-Hinweis
- **TT-Sec:** Sandbox, Hash, Hex, Firewall-Platzhalter
- **TT-AI:** Offline-Regelmodus
- **TT-Monitor:** Prozesse, CPU, RAM, Fenster, Beenden
- **TT-Settings:** Darstellung, Tastatur, TTFS, Ueber (mit Python-Zeile)

**Änderungen in M5c (shell_ui):**

| App | Änderung |
|---|---|
| **TT-Code** | `[ > Run ]` für `.js` und `.ts` nach §7.5. Der Hinweis „JavaScript-Runtime folgt in M5c“ entfällt. Die Hervorhebung `CodeLang::JS` **soll** zusätzlich die TS-Schlüsselwörter `interface type implements readonly private public protected declare abstract as satisfies keyof enum namespace` kennen (in `.js` harmlos). |
| **TT-Term** | `on_open_path`: `*.js`, `*.mjs`, `*.ts` → `qjs <pfad>`. Implizites Ausführen nach §7.3. `help` nennt `qjs`: Zeile `  JavaScript: qjs [datei.js\|datei.ts [args]] (REPL ohne Argumente)`. Der Hinweis „/bin/<name>.elf und *.py lassen sich direkt starten.“ wird zu „/bin/<name>.elf, *.py, *.js und *.ts lassen sich direkt starten.“ |
| **TT-AI** | Die Regel „starte <prog>“ funktioniert auch mit `qjs`. Das Banner bleibt („LLM folgt in Phase 6“). |
| **TT-Settings/Ueber** | zusätzlich eine Zeile `JavaScript: QuickJS 2025-04-26 (TS-Subset)` |

### 7.3 TT-Shell (in TT-Term)

Die eingebauten Befehle aus Rev 3 bleiben unverändert: `help clear echo history pwd cd ls mkdir rm mv cp touch cat stat ps kill run open theme sysinfo date lock sha256 caps exit`.

**Ausführungsregeln (Reihenfolge):**
1. eingebauter Befehl
2. Erstes Wort endet auf `.py` (ohne Groß-/Kleinschreibung) und die Datei existiert relativ zu cwd: Start von `/bin/python.elf <normalisierter Pfad> <restliche Argumente>`.
3. **Neu in M5c:** Erstes Wort endet auf `.js`, `.mjs` oder `.ts` (ohne Groß-/Kleinschreibung) und die Datei existiert relativ zu cwd: Start von `/bin/qjs.elf <normalisierter Pfad> <restliche Argumente>`.
4. Es existiert `/bin/<wort>.elf`: Start mit den Argumenten.
5. sonst die Meldung `Unbekannter Befehl: <wort>`

Weitere Regeln:
- `.ttsh`-Skripte werden Zeile für Zeile ausgeführt, `#` leitet einen Kommentar ein.
- cwd gilt pro Terminal und startet bei `/home`.
- Prompt: `ttos:<cwd>$ `.
- Argumente werden an Leerzeichen getrennt, es gibt keine Quotes (Grenze von `SPAWN`).
- Relative Pfadargumente für `python`/`qjs` normalisiert die Shell gegen ihr cwd, bevor sie spawnt (wie bei `.py` in M5b).

### 7.4 Ring-3-Programme in `/bin`

| Programm | Owner | Manifest-Caps | Verhalten |
|---|---|---|---|
| `selftest` | shell_ui | console gui fs_read fs_write proc sysinfo | automatischer Systemtest §11.4 (**Prüfungen 1–25**) |
| `hello`, `sysinfo`, `spin`, `crash`, `writer`, `paint`, `fpustress` | shell_ui | wie Rev 4 | unverändert |
| `mathtest` | rust_drivers | console | libm-Referenztest (§10.6), um die neuen Funktionen erweitert |
| `uidemo` | wm | gui | unverändert |
| `python` | sched_abi | console gui fs_read fs_write sysinfo | MicroPython (§7.7), neu mit `json`, `re`, `io` |
| **`qjs`** | **sched_abi** | **console gui fs_read fs_write sysinfo** | **neu**, QuickJS mit TS-Stripper (§7.9–§7.11) |

**`userspace/share/` (shell_ui, außer `js/tests/**` = rust_drivers):**
- `README.txt` (um JavaScript/TypeScript, die TS-Grenzen aus §7.10.5 und die QuickJS-Lizenz ergänzt)
- `examples/hello.ttsh`
- `python/selftest.py` (§11.4, erweitert um Nr. 14–16)
- `python/lib/mathutil.py`, `python/examples/{hallo,ui_hello,rechner,uhr}.py` (unverändert)
- **neu** `python/examples/json_demo.py` (liest `/share/js/examples/data.json` per `json.load(open(...))`, gibt die Einträge sortiert aus, filtert mit `re`)
- **neu** `js/selftest.js`, `js/selftest_ts.ts` (§11.4)
- **neu** `js/lib/mathutil.js`: `export function add(a, b)`, `mean(arr)`, `clamp(x, lo, hi)`
- **neu** `js/lib/strutil.ts`: `export function shout(s: string): string` (Großbuchstaben + `"!"`)
- **neu** `js/lib/shapes.ts`: `export interface Shape { w: number; h: number }`, `export function area(s: Shape): number`
- **neu** `js/examples/hallo.js` (Konsole: Name per `ttos.readline("Name: ")`, Begrüßung)
- **neu** `js/examples/ui_hello.js` und `js/examples/ui_hello.ts` (das Beispiel aus `docs/GUI_AND_APPS.md` §2 in JS bzw. TS, Texte in ASCII)
- **neu** `js/examples/rechner.ts` (Taschenrechner wie `rechner.py`, typisiert)
- **neu** `js/examples/uhr.js` (Canvas-Analoguhr, `every(1000)`, Zeit aus `new Date()`)
- **neu** `js/examples/async_demo.js` (`setTimeout`, `Promise`, `async/await`, Ausgabe der Reihenfolge)
- **neu** `js/examples/data.json` (kleines Array von Objekten, ASCII)
- `js/tests/**` (rust_drivers, §7.10.6)

Alle Dateien sind ASCII.

### 7.5 Run-Integration (Owner shell_ui)

| Datei in TT-Code | Wirkung von `[ > Run ]` |
|---|---|
| `.ttsh` | wie Rev 3: ausführen in TT-Term |
| `.py` | wie Rev 4: 1. ungespeicherte Änderungen speichern (`Vfs::write_all`, bei Fehler `notify(ERROR, Vfs::strerror(rc))` und Abbruch). 2. Pfad mit Leerzeichen → `notify(ERROR, "Pfad mit Leerzeichen wird nicht unterstuetzt")`, Abbruch. 3. `enqueue_term_command("python <pfad>")` und `Wm::launch("term")`. |
| **`.js`, `.ts`** | **neu:** dieselben Schritte 1 und 2 wie `.py`, dann `enqueue_term_command("qjs <pfad>")` und `Wm::launch("term")`. Die gemeinsame Logik liegt in **einer** Hilfsfunktion der TT-Code-App (Runtime-Name als Parameter), nicht kopiert. |
| sonst | `notify(INFO, "Ausfuehren nur fuer .ttsh, .py, .js und .ts")` |

Neue Dateien ohne Pfad müssen zuerst gespeichert werden. In diesem Fall öffnet sich die Pfadleiste wie bei `Ctrl+S`.

**Hinweis für Nutzer:** `qjs` braucht wie `python` für Dateizugriffe `fs_read`/`fs_write`. Beim ersten Zugriff pro Lauf erscheint ein Popup (dauerhafte Rechte erst ab M7). Das Laden des Skripts selbst aus `/home` ist ein solcher Zugriff.

### 7.6 TT-UI – Widget-Bibliothek für Ring 3 (`userspace/tt_ui/include/tt_ui.h` FROZEN, Implementierung wm, unverändert)

**Zweck:** eine deklarative, leichtgewichtige Widget-API für C-Programme. Das Python-Modul `tt_ui` (§7.7) und das JS-Modul `tt_ui` (§7.11) binden sie. Der Header ist die vollständige Signaturliste. Hier steht das Verhalten.

**Fenster & Lebenszyklus:**
- `ttui_window_create` ruft `WIN_CREATE` auf und hält Handle, Surface-Zeiger, Größe und Theme. Bei einem Fehler wird `ttui_last_error()` gesetzt, Rückgabe `NULL`.
- `ttui_close` ruft `WIN_DESTROY` auf. Das Objekt bleibt bis `ttui_window_destroy` gültig, alle anderen Aufrufe liefern danach `BADF`. Aus einem Callback heraus ist das sicher: Abgebaut wird nach dem Callback.
- `TTOS_EV_CLOSE`: Ist `on_close` gesetzt und liefert `false`, bleibt das Fenster offen. Sonst folgt `ttui_close`. Der Kernel tötet den Prozess erst nach 5 s (§6.5), TT-UI reagiert also sofort.
- Pro Prozess sind höchstens 4 Fenster möglich (Kernel-Grenze, sonst `LIMIT`).

**Theme:**
- `ttui_is_dark` kommt aus `ttos_sysinfo().theme_dark`. Es wird bei `create`, `REDRAW` und `FOCUS_IN` neu gelesen, ändert es sich, wird alles neu gezeichnet.
- Die Farben `ttui_color(role)` sind 0xRRGGBB. Sie entsprechen den Kernel-Themes in `kernel/gui/theme.hpp`, die Werte werden in `userspace/tt_ui/src/` kopiert.

**Widgets** (Koordinaten absolut im Inhalt, höchstens 64 pro Fenster):

| Art | Größe | Verhalten |
|---|---|---|
| Label | Textbreite × 16 | Text in `FG`, einzeilig, kein Umbruch |
| Button | `width` (0 = Text + 24) × 28 | Klick = Down und Up auf demselben Button → `on_click`. Fokussiert: `Enter` oder Leertaste löst aus. Deaktiviert: `MUTED`, keine Callbacks. |
| Input | `width` × 28 | Einzeilig, ≤ 255 Byte. Zeigt den Platzhalter in `MUTED`, solange es leer ist. Tasten: ←/→/Home/End/Backspace/Entf, druckbare `ch` einfügen. `Enter` → `on_submit`. Ein Klick setzt Fokus und Cursor. Horizontal gescrollt, wenn der Text zu lang ist. |
| Checkbox | 16 + 8 + Textbreite × 28 | Klick oder fokussiert Leertaste schaltet um → `on_change`. Wert 0/1. |
| Textbox | `width` × `height` | Mehrzeilig, nur lesbar, ≤ 8192 Byte (älteste Zeilen fallen weg). Umbruch an `\n` und an der Breite. `append` scrollt ans Ende. Scrollbar zum Ziehen und Klicken. |
| Progress | `width` × 12 | 0–100, gefüllt in `ACCENT` |
| Canvas | `width` × `height` | eigener Pixelpuffer (`malloc`). Zeichenfunktionen schneiden zu. `on_mouse` für DOWN/UP und MOVE bei gedrückter Taste, mit Canvas-Koordinaten. |

**Fokus & Tastatur:**
- `Tab` und Shift+`Tab` wechseln zwischen sichtbaren, aktiven Inputs, Buttons und Checkboxen.
- Ein Klick auf eine leere Fläche nimmt den Fokus weg.
- Der Fokus ist sichtbar als 2-px-Rahmen in `ACCENT`.
- Tasten, die kein fokussiertes Widget verbraucht, gehen an `on_key`.

**Text:**
- Eingaben sind UTF-8 und werden so gespeichert.
- Beim Rendern werden Umlaute umschrieben (ä→ae, ö→oe, ü→ue, Ä→Ae, Ö→Oe, Ü→Ue, ß→ss), andere Codepoints werden zu `?`.
- `get_text` liefert die gespeicherten UTF-8-Bytes.

**Rendering:**
- Jede Änderung markiert das Widget als beschädigt.
- Am Ende jeder Pump-Runde zeichnet TT-UI die beschädigten Widgets, vorher den Hintergrund `BG`, und ruft `WIN_PRESENT` mit dem umschließenden Rechteck auf.
- Gezeichnet wird mit eigenem 8×16-Font (Kopie der Daten aus `kernel/gui/font.cpp`, nur 0x20–0x7E) und abgerundeten Buttons (Radius 6).
- Gezeichnet wird nur außerhalb von Callbacks.

**Event-Loop:**
- `ttui_pump(timeout)`:
  1. Es fragt alle offenen Fenster nicht blockierend ab und arbeitet ihre Events ab.
  2. Danach sind fällige Timer dran (höchstens ein Aufruf pro Timer und Runde, verpasste Perioden werden übersprungen).
  3. Gab es nichts zu tun und ist `timeout ≠ 0`, wartet es bis zum nächsten Timer oder Timeout:
     - Bei genau einem offenen Fenster über `WIN_POLL(h, ev, t)`.
     - Bei mehreren Fenstern über `ttos_sleep_ms(min(t, 10))` und eine neue Runde.
  4. Kein Busy-Wait.
- `ttui_run(win)` ruft `ttui_pump` wiederholt auf, mit Timeout bis zum nächsten Timer (ohne Timer: `TTOS_POLL_INFINITE`), bis `win` geschlossen ist.
- Ein Aufruf von `run` oder `pump` aus einem Callback liefert `INVAL`.

**Speicher:** nur `malloc`/`free` (libttos). `ttui_window_destroy` gibt alles frei.

### 7.7 MicroPython-Runtime `/bin/python.elf` (Owner sched_abi)

**Verzeichnis `userspace/runtimes/micropython/`:**

| Pfad | Inhalt |
|---|---|
| `upstream/` | MicroPython v1.24.1, unverändert (§2.6), neu mit `extmod/modjson.c`, `extmod/modre.c`, `lib/re1.5/**` |
| `port/mpconfigport.h` | Konfiguration (siehe unten) |
| `port/mphalport.h`, `port/mphalport.c` | HAL: `mp_hal_stdout_tx_strn` → `ttos_write(1)`, `mp_hal_ticks_ms` → `ttos_uptime_ms`, `mp_hal_delay_ms` → `ttos_sleep_ms` |
| `port/main.c` | `main(argc, argv)`: GC-Heap, Skript- und REPL-Modus, Exit-Codes |
| `port/gccollect.c` | `gc_collect` über `gchelper` und Stack-Scan |
| `port/file.c` | `open()` und Datei-Objekt **mit Stream-Protokoll**, Import-Reader, `mp_import_stat`, `sys.stdin/stdout/stderr` |
| `port/modttos.c`, `port/modtime.c`, `port/modtt_ui.c` | die eingebauten Module |
| `port/extmod/modplatform.h`, `port/sys/`, `port/shared/`, `port/unistd.h` | Port-Header (wie M5b) |
| `port/qstrdefsport.h` | Port-Qstrs |
| `app.manifest` | `name=python`, `caps=console,gui,fs_read,fs_write,sysinfo`, `description=MicroPython 1.24.1` (unverändert) |

**Konfiguration (Pflicht, Änderungen gegenüber Rev 4 fett):**
- `MICROPY_CONFIG_ROM_LEVEL_CORE_FEATURES` als Basis, plus:
  - `MICROPY_FLOAT_IMPL_DOUBLE`, `MICROPY_LONGINT_IMPL_MPZ`
  - `MICROPY_PY_FSTRINGS=1`, `MICROPY_PY_BUILTINS_SET=1`, `MICROPY_PY_BUILTINS_FROZENSET=1`, `MICROPY_PY_BUILTINS_PROPERTY=1`
  - `MICROPY_PY_BUILTINS_STR_UNICODE=1`, `MICROPY_PY_BUILTINS_INPUT=1`
  - `MICROPY_PY_MATH=1`, `MICROPY_PY_SYS=1`, `MICROPY_PY_SYS_ARGV=1`, `MICROPY_PY_SYS_EXIT=1`, `MICROPY_PY_SYS_PATH=1`, `MICROPY_PY_GC=1`, `MICROPY_PY_MICROPYTHON=1`
  - `MICROPY_ENABLE_COMPILER=1`, `MICROPY_ENABLE_GC=1`, `MICROPY_ENABLE_EXTERNAL_IMPORT=1`
  - `MICROPY_ERROR_REPORTING_DETAILED`, `MICROPY_ENABLE_SOURCE_LINE=1`
  - `MICROPY_STACK_CHECK=1` (Grenze 48 KiB, der User-Stack hat 64 KiB)
  - `MICROPY_NLR_X64` (Standard auf x86-64)
  - `MICROPY_USE_INTERNAL_ERRNO=1`, `MICROPY_ROM_TEXT_COMPRESSION=0`
  - `MICROPY_PY_THREAD=0`
  - **`MICROPY_PY_IO=1`, `MICROPY_PY_IO_IOBASE=0`, `MICROPY_PY_IO_BYTESIO=1`** (Modul `io` mit `StringIO`, `BytesIO`, `open`)
  - **`MICROPY_PY_JSON=1`, `MICROPY_PY_JSON_SEPARATORS=1`**
  - **`MICROPY_PY_RE=1`, `MICROPY_PY_RE_MATCH_GROUPS=1`, `MICROPY_PY_RE_MATCH_SPAN_START_END=1`, `MICROPY_PY_RE_SUB=1`**
- **`open`:** bleibt die Port-Implementierung aus `port/file.c` (`mp_builtin_open_obj`). Mit `MICROPY_PY_IO=1` registriert Upstream `open` selbst in `builtins` und `io`. Die Zeile für `open` in `MICROPY_PORT_BUILTINS` **entfällt**, damit es keinen doppelten Eintrag gibt. `builtins.open is io.open` gilt.
- **Stream-Protokoll (neu):** Das Datei-Objekt (`ttos_file_type`) und die Objekte `sys.stdin/stdout/stderr` bekommen ein `mp_stream_p_t` (`read`, `write`, `ioctl` mit mindestens `MP_STREAM_CLOSE` und `MP_STREAM_FLUSH`, `is_text` passend zum Modus). Damit funktionieren `json.load(f)`, `json.dump(obj, f)`, `print(..., file=f)` und `json.dump(obj, sys.stdout)`. Die bestehenden Methoden (`read`, `readline`, `readlines`, `write`, `close`, Kontextmanager, Iteration) behalten ihr Verhalten.
- `sys.platform == "ttos"`.
- GC-Heap: 4 MiB per `ttos_mmap_anon`. Schlägt das fehl, gibt es eine Meldung auf fd 2 und Exit 3.

**Aufruf & Exit-Codes (unverändert):**

| Aufruf | Verhalten |
|---|---|
| `python <datei.py> [args…]` | Pfad normalisiert relativ zu `/home`. Die Datei wird ganz gelesen (≤ 48 KiB) und als `__main__` ausgeführt. `sys.argv = [pfad, args…]`. |
| `python` | **REPL**, zeilenbasiert über `ttos_readline`. Prompts `>>> ` und `... ` (Fortsetzung bei offenen Blöcken), Ausdrücke werden ausgegeben. EOF (Ctrl+D in TT-Term) → Exit 0. `sys.argv = [""]`. |
| Exit-Codes | 0 = normal. `SystemExit(n)` → n. Unbehandelte Exception → Traceback auf fd 2, Exit 1. Skript nicht lesbar → Meldung auf fd 2 (`ttos_strerror`), Exit 2. |

**Import:**
- `sys.path = [<Verzeichnis des Skripts> | "/home", "/home/lib", "/share/python/lib"]`.
- `mp_import_stat` nutzt `ttos_stat`. Module werden als Quelltext geladen (`.py`), es gibt keine `.mpy`.

**Eingebaute Module:**

| Modul | API |
|---|---|
| `builtins` | Standard der Konfiguration, dazu `open(path, mode="r")` mit den Modi `r w a rb wb ab`. Das Datei-Objekt hat `read([n])`, `readline()`, `readlines()`, `write(s)`, `close()`, `__enter__`/`__exit__` und Iteration über Zeilen. Textmodus liefert `str` (UTF-8), Binärmodus `bytes`. `input([prompt])` liest über `ttos_readline`. |
| `sys` | `argv`, `path`, `exit`, `platform`, `version`, `implementation`, `stdin`, `stdout`, `stderr` (Stream-Objekte) |
| `math` | Standard von MicroPython (nutzt libm, §10.6) |
| `gc`, `micropython` | Standard |
| `time` | `time()` → int aus `ttos_time()` (bei Fehler `OSError`), `ticks_ms()`, `ticks_diff(a,b)`, `sleep(s)` (float erlaubt), `sleep_ms(ms)`, `localtime([secs])` → `(year, month, mday, hour, minute, second, weekday 0=Mo, yearday)` |
| `ttos` | `getpid()`, `uptime_ms()`, `log(msg)`, `sysinfo()` → dict (`uptime_ms mem_total mem_used heap_total heap_used proc_count cpu_load_permille screen_w screen_h stealth ttfs_unlocked theme_dark version`), `procs()` → Liste von dicts (`pid parent state name cpu_ticks mem_bytes`), `listdir(path="/home")` → Liste von Namen (vollständig über READDIR-Schleife), `stat(path)` → dict (`size type("file"\|"dir") read_only`), `mkdir(path)`, `remove(path)`, `rename(a, b)`, `cap_request(keyword)` → bool |
| `tt_ui` | §7.7 unten (unverändert) |
| **`json`** | **neu:** MicroPython-Standard: `dumps(obj, separators=None)`, `dump(obj, stream, separators=None)`, `loads(str\|bytes)`, `load(stream)`. Ausgabe-Trenner standardmäßig `", "` und `": "`. Fehlerhaftes JSON → `ValueError`. |
| **`re`** | **neu:** MicroPython-Standard (re1.5): `compile`, `match`, `search`, `sub`, `split`, Match-Objekte mit `group`, `groups`, `span`, `start`, `end`. Unterstützt `. [] ^ $ ? * + ?? *? +? \| ()`, `\d \D \s \S \w \W`. **Nicht** unterstützt: `{m,n}`, benannte Gruppen, Lookaround, Rückverweise. |
| **`io`** | **neu:** `StringIO`, `BytesIO` (mit `getvalue`, `read`, `write`, `seek`, `tell`, `close`), `open` (= `builtins.open`) |

Fehler aus Syscalls werden zu `OSError(code, ttos_strerror(code))`.

**Python-API `tt_ui`** (bindet §7.6, Signaturen normativ, Keyword-Argumente erlaubt, **unverändert**):

```text
tt_ui.Window(title="TT-UI", width=360, height=220)            -> Window
  Window.add_label(text, x=0, y=0)                             -> Widget
  Window.add_button(text, x=0, y=0, on_click=None, width=0)    -> Widget      on_click()
  Window.add_input(placeholder="", x=0, y=0, width=200, on_submit=None) -> Widget  on_submit(text)
  Window.add_checkbox(text, x=0, y=0, on_change=None)          -> Widget      on_change(checked: bool)
  Window.add_textbox(x=0, y=0, width=200, height=100)          -> Widget
  Window.add_progress(x=0, y=0, width=200)                     -> Widget
  Window.add_canvas(x=0, y=0, width=200, height=100, on_mouse=None) -> Canvas  on_mouse(kind, x, y, buttons)  kind in "down"|"up"|"move"
  Window.on_key(callback)        callback(key: int, ch: str, mods: int)
  Window.on_close(callback)      callback() -> bool (False = offen lassen)
  Window.every(ms, callback)     -> timer_id                    callback()
  Window.cancel(timer_id)
  Window.set_title(text) · Window.close() · Window.run() · Window.is_dark() · Window.width · Window.height
Widget: set_text(s) · get_text() -> str · append(s) · clear() · set_value(n) · get_value() -> int
        show() · hide() · enable() · disable() · focus()
Canvas(Widget): clear(color=None) · pixel(x,y,color) · rect(x,y,w,h,color) · line(x0,y0,x1,y1,color) · text(x,y,s,color=None)
tt_ui.pump(timeout_ms=0) -> int
Konstanten: KEY_ENTER KEY_ESCAPE KEY_TAB KEY_BACKSPACE KEY_UP KEY_DOWN KEY_LEFT KEY_RIGHT (= TTOS_KEY_*),
            MOD_SHIFT MOD_CTRL MOD_ALT, Farbrollen BG FG MUTED ACCENT PANEL OK WARN DANGER und color(role) -> int
```

- Farben sind `int` 0xRRGGBB. `color=None` steht für die Theme-Farbe `FG` bzw. `PANEL`.
- Die Docs-Methode `label.set_text(...)` und `input_box.get_text()` funktionieren damit unverändert.
- **GC-Sicherheit:** Offene Fenster liegen in einer Root-Pointer-Liste (`MP_REGISTER_ROOT_POINTER`). Jedes Window-Objekt hält seine Widgets und Callbacks. Ein Fenster wird erst nach `close` aus der Liste entfernt.
- **Callbacks:**
  - Jeder Aufruf läuft unter `nlr_push`. Bei einer Exception wird der Traceback auf fd 2 ausgegeben, und die Schleife läuft weiter.
  - `SystemExit` im Callback schließt alle Fenster und beendet den Prozess mit dem Code.
- Endet ein Skript mit offenen Fenstern ohne `run()`, werden die Fenster geschlossen.

### 7.8 Bekannte Einschränkungen nach M5c (bewusst)

- **Python:** ohne `os`, `socket`, Threads und `.mpy`. `re` nur im re1.5-Umfang (§7.7). Skripte und Dateien ≤ 48 KiB.
- **JavaScript:** kein `std`/`os` aus `quickjs-libc`, keine Worker, `Atomics.wait` wirft (kein Blockieren erlaubt). Keine Zeitzonen: `Date` behandelt die RTC-Zeit als UTC (`getTimezoneOffset() == 0`). `Date.now()` hat eine feste Abweichung < 1 s zur RTC-Sekunde (§10.5 `gettimeofday`).
- **TypeScript:** nur Typ-Stripping des Subsets §7.10, **keine Typprüfung**. Nicht unterstützte Konstrukte enden mit Exit 4.
- Kein KeyboardInterrupt: Ctrl+C in TT-Term beendet den Prozess (`python` wie `qjs`).
- Berechtigungs-Popups bei jedem Lauf, der Dateien aus TTFS liest oder schreibt (M7: dauerhafte Rechte).
- TT-UI ohne Mausrad, Layout-Manager und Unicode-Font. Keine Zwischenablage (M7).
- Die Built-in-Apps bleiben in Ring 0.

### 7.9 QuickJS-Runtime `/bin/qjs.elf` (neu, Owner sched_abi; `mod_tt_ui.c` wm; `ts_strip.*` rust_drivers)

#### 7.9.1 Verzeichnis `userspace/runtimes/quickjs/`

| Pfad | Owner | Inhalt |
|---|---|---|
| `upstream/` | sched_abi | QuickJS 2025-04-26, unverändert (§2.7) |
| `app.manifest` | sched_abi | `name=qjs`, `caps=console,gui,fs_read,fs_write,sysinfo`, `description=QuickJS 2025-04-26` |
| `port/qjs_port.h` | sched_abi | **FROZEN**, Inhalt §7.9.2 |
| `port/main.c` | sched_abi | `main`, Argumente, Stack-Wechsel, Runtime/Context, Skript-, Strip- und REPL-Modus, Exit-Codes (§7.9.3) |
| `port/stack.S` | sched_abi | `qjs_call_on_stack` (§7.9.5) |
| `port/alloc.c` | sched_abi | Allokator für `JSMallocFunctions` (§7.9.6) |
| `port/loop.c` | sched_abi | Event-Loop, Job-Queue, JS-Timer, Exception-Ausgabe (§7.9.7) |
| `port/globals.c` | sched_abi | `console`, `print`, `scriptArgs`, `setTimeout` & Co. (§7.9.8) |
| `port/loader.c` | sched_abi | Datei lesen, TS-Erkennung, Modul-Auflösung und -Loader, native Module (§7.9.9) |
| `port/mod_ttos.c` | sched_abi | Modul `ttos` inklusive `ttos.OSError` (§7.9.10) |
| `port/compat/qjs_prelude.h`, `port/compat/pthread.h` und weitere QuickJS-spezifische Shims | sched_abi | §7.9.4 |
| `port/mod_tt_ui.c` | **wm** | Modul `tt_ui` (§7.11) |
| `port/ts_strip.h` | **rust_drivers** | **FROZEN**, Inhalt §7.10.1 |
| `port/ts_strip.c` | **rust_drivers** | TS-Stripper (§7.10) |

#### 7.9.2 Interner Vertrag `port/qjs_port.h` (FROZEN, sched_abi legt die Datei wörtlich an)

```c
/* TTOS 1.0 - QuickJS port internal interface (spec rev 5 §7.9.2). FROZEN. */
#ifndef TTOS_QJS_PORT_H
#define TTOS_QJS_PORT_H

#include <stdbool.h>
#include <stdint.h>
#include "quickjs.h"

#define QJS_TTOS_VERSION     "2025-04-26"

#define QJS_EXIT_OK          0   /* normal end                                    */
#define QJS_EXIT_EXCEPTION   1   /* uncaught exception / unhandled rejection      */
#define QJS_EXIT_USAGE       2   /* bad arguments, script not readable            */
#define QJS_EXIT_NOMEM       3   /* stack, heap or runtime could not be created   */
#define QJS_EXIT_TYPESCRIPT  4   /* ts_strip rejected the source (spec §7.10)     */

/* ---- implemented by sched_abi (stack.S, main.c, loop.c, mod_ttos.c) ---------- */

/* Calls fn(arg) on the stack whose highest address is stack_top (16-byte aligned)
 * and returns its result on the original stack. */
int     qjs_call_on_stack(void* stack_top, int (*fn)(void* arg), void* arg);

/* Prints the pending exception of ctx to fd 2 (spec §7.9.7) and clears it. */
void    qjs_report_exception(JSContext* ctx);

/* Throws a ttos.OSError for a negative TTOS_ERR_* code. Always returns JS_EXCEPTION. */
JSValue qjs_throw_oserror(JSContext* ctx, int64_t ttos_err);

/* Runs all pending promise jobs; exceptions are reported and do not stop the loop. */
void    qjs_run_jobs(JSContext* ctx);

/* Milliseconds until the next JS timer (setTimeout/setInterval) is due:
 * 0 = due now, -1 = no active JS timer. */
int64_t qjs_next_timer_ms(void);

/* Calls every JS timer that is due (each at most once per call). */
void    qjs_run_due_timers(JSContext* ctx);

/* Flushes stdio and terminates the process with code. Never returns. */
__attribute__((noreturn)) void qjs_exit(int code);

/* ---- implemented by wm (mod_tt_ui.c) ------------------------------------------ */

/* Fills the plain object ns with the tt_ui API (spec §7.11). 0 = ok,
 * -1 = exception pending in ctx. Called exactly once per process. */
int     qjs_tt_ui_init(JSContext* ctx, JSValue ns);

/* Number of tt_ui windows of this process that are still open. */
int     qjs_tt_ui_open_windows(void);

#endif /* TTOS_QJS_PORT_H */
```

#### 7.9.3 Aufruf & Exit-Codes

| Aufruf | Verhalten |
|---|---|
| `qjs <datei> [args…]` | Pfad: beginnt er nicht mit `/`, wird `/home/` vorangestellt. `.`/`..` löst der Port rein textuell auf. Die Datei wird ganz gelesen (≤ 48 KiB, sonst Meldung und Exit 2). Endung `.ts` (ohne Groß-/Kleinschreibung): erst `ts_strip`, dann ausführen. Endung `.mjs` oder `JS_DetectModule(quelltext)` = wahr: als **ES-Modul** auswerten, sonst als **globales Skript**. Danach läuft der Event-Loop (§7.9.7). |
| `qjs` | **REPL** (§7.9.11) |
| `qjs --version` | gibt `QuickJS 2025-04-26 (TTOS)` aus, Exit 0 |
| `qjs --strip <datei.ts>` | gibt das Strip-Ergebnis auf fd 1 aus (Debug-Hilfe). Exit 0, oder 4 bei Strip-Fehler, 2 bei Lesefehler. |
| `qjs --strip-check <in.ts> <expect.js>` | Test-Hilfe (§7.10.6): strippt `in`, prüft (a) gleiche Länge wie die Eingabe, (b) `\n` und `\r` an denselben Positionen, (c) Gleichheit mit `expect` nach Entfernen **aller** Bytes 0x20, 0x09, 0x0D, 0x0A in beiden. Exit 0 = gleich, 1 = Abweichung (Meldung `strip-check: Abweichung bei Byte <n>` auf fd 2), 4 = Strip-Fehler, 2 = Lesefehler. |
| sonst mit `--` beginnend | `qjs: unbekannte Option <opt>` auf fd 2, Exit 2 |

**Exit-Codes:** `QJS_EXIT_*` aus §7.9.2. `ttos.exit(n)` → n. Eine unbehandelte Exception im Skript bzw. Modul beendet sofort mit 1 (der Event-Loop läuft dann nicht mehr). Eine unbehandelte Promise-Ablehnung wird sofort gemeldet (`Uncaught (in promise) …`), das Programm läuft weiter, endet aber am Schluss mit 1 statt 0.

**Fehlermeldungen auf fd 2 (ASCII):**
- Lesefehler: `qjs: <pfad>: <ttos_strerror(rc)>`
- TS-Fehler: `TypeScript: <reason> (<pfad>:<line>:<column>)`
- Speicher: `qjs: kein Speicher`

#### 7.9.4 Kompatibilitätsschicht (`port/compat/`, sched_abi)

QuickJS-Upstream wird **unverändert** übersetzt. Was die Bibliotheksquellen über libttos hinaus brauchen, liefert eine von zwei Stellen:

| Art | Stelle | Regel |
|---|---|---|
| Allgemeines POSIX/C, auch für andere Programme nützlich (`gettimeofday`, `struct tm`, `localtime_r`, `clock_gettime`, `malloc_usable_size`, `fenv.h`, weitere `errno`-Werte) | **libttos** (kernel_core, §10.5) | regulärer Header mit Implementierung in `userspace/libttos/src/` |
| Thread-Bezug und QuickJS-Eigenheiten (`pthread.h`, Vorab-Includes) | **`port/compat/`** (sched_abi) | nur Header-Shims (`static inline`) |

**`compat/qjs_prelude.h`** (per `-include` nur vor Upstream-Dateien): bindet `<malloc.h>`, `<sys/time.h>` und `<time.h>` aus libttos ein, damit Upstream-Code ohne die Linux-Header-Pfade (`__linux__` ist nicht definiert) alle Deklarationen sieht. Er definiert **keine** Funktionen und überschreibt keine QuickJS-Konfigurationsmakros.

**`compat/pthread.h`** (Einzelthread-Semantik, festgelegt):
- Typen `pthread_t`, `pthread_mutex_t`, `pthread_mutexattr_t`, `pthread_cond_t`, `pthread_condattr_t`, Makros `PTHREAD_MUTEX_INITIALIZER`, `PTHREAD_COND_INITIALIZER`.
- `pthread_mutex_init/destroy/lock/trylock/unlock`, `pthread_cond_init/destroy/signal/broadcast` → 0 (kein Wettbewerb möglich).
- `pthread_cond_wait`, `pthread_cond_timedwait` → `EINVAL` (nie erreicht: der Port ruft **nie** `JS_SetCanBlock(rt, true)`, `Atomics.wait` wirft also vorher).
- `pthread_self` → 1, `pthread_create` → `ENOSYS`.
- `pthread_condattr_setclock`, `pthread_condattr_init/destroy` → 0.
- Braucht der gepinnte Upstream weitere Thread-Symbole, ergänzt sched_abi sie im selben Stil (Erfolg = 0 für Verwaltung, `EINVAL`/`ENOSYS` für Blockieren/Erzeugen) und notiert sie im Bericht.

`stdatomic.h` liefert clang. Atomare Operationen bis 8 Byte brauchen keine Laufzeitbibliothek.

#### 7.9.5 Stack (normativ)

- Der 64-KiB-User-Stack reicht für QuickJS nicht (Parser und Interpreter rekursieren tief).
- `main` holt **als allererste Speicheranforderung des Prozesses** 1 MiB per `ttos_mmap_anon(1 MiB)`. Nach §4.4 Nr. 14 liegt dieser Block am Anfang des Anon-Bereichs (`0x1000_0000_0000`), darunter ist nichts gemappt: Ein Überlauf endet als #PF (Exit −11) statt fremden Speicher zu überschreiben. libttos alloziert vor `main` nichts (§10.3).
- Danach läuft der gesamte Rest des Programms über `qjs_call_on_stack(stack + 1 MiB, …)` auf diesem Stack (inklusive TT-UI-Callbacks und REPL).
- `JS_SetMaxStackSize(rt, 768 KiB)`: QuickJS meldet `InternalError: stack overflow`, lange bevor der Stack voll ist.
- Schlägt die Allokation fehl: `qjs: kein Speicher`, Exit 3.

#### 7.9.6 Allokator (normativ, `port/alloc.c`)

QuickJS erhält eigene `JSMallocFunctions` über `JS_NewRuntime2` (alle Felder, die die gepinnte Version definiert):
- **Größenklassen** für Anfragen ≤ 2048 Byte: 16-Byte-Schritte bis 256, danach Zweierpotenzen bis 2048. Jede Klasse hat eine LIFO-Freiliste. Leere Klassen holen sich Blöcke aus 64-KiB-Slabs, die aus Arenen zu je 1 MiB (`ttos_mmap_anon`) geschnitten werden.
- Größere Anfragen gehen an `malloc`/`free` von libttos.
- Alle Zeiger sind 16-Byte-aligned. `usable_size` liefert die Klassengröße bzw. die tatsächliche Blockgröße (für große Blöcke über `malloc_usable_size`).
- `realloc` innerhalb derselben Klasse bleibt am Platz, sonst wird neu alloziert, kopiert und freigegeben. `realloc(p, 0)` gibt frei und liefert `NULL`.
- Speicher geht nie an den Kernel zurück (Prozessende räumt auf). Kein Nullen nötig (`mmap_anon` liefert genullte Seiten, wiederverwendete Blöcke müssen nicht genullt sein).
- `JS_SetMemoryLimit(rt, 64 MiB)`. Bei Überschreitung meldet QuickJS `InternalError: out of memory`.
- Alle Operationen sind O(1) für kleine Blöcke.

#### 7.9.7 Event-Loop & Fehlerausgabe (`port/loop.c`)

**Ablauf nach der Auswertung des Hauptskripts:**
1. `qjs_run_jobs`.
2. Solange `qjs_tt_ui_open_windows() > 0` **oder** `qjs_next_timer_ms() ≥ 0` gilt:
   - `t = qjs_next_timer_ms()`
   - Gibt es offene Fenster: `ttui_pump(t < 0 ? TTOS_POLL_INFINITE : t)`. Sonst `ttos_sleep_ms(t)` (bei `t = 0` nur ein `ttos_yield`).
   - `qjs_run_due_timers`, dann `qjs_run_jobs`.
3. Ende mit Exit 0 bzw. 1 (unbehandelte Ablehnung, §7.9.3).

Anders als in Python (§7.7) **bleibt ein JS-Skript aktiv**, solange Fenster offen oder Timer aktiv sind (Semantik wie Browser/Node). `Window.run()` ist dadurch optional.

**Ausgabe einer Exception (`qjs_report_exception`) auf fd 2:**
- Error-Objekt: `<name>: <message>`, danach der Inhalt von `stack` (QuickJS-Format `    at <fn> (<datei>:<zeile>:<spalte>)`), falls vorhanden.
- Sonst: `Uncaught <String(wert)>`.
- Unbehandelte Ablehnung (Host-Rejection-Tracker): Präfix `Uncaught (in promise) `.
- Bei `.ts`-Dateien stimmen Zeile und Spalte mit der Quelldatei überein (§7.10.2).

**JS-Timer:** höchstens 64 aktive Timer pro Prozess (sonst `RangeError`). Auflösung 1 ms über `ttos_uptime_ms`. `setInterval` überspringt verpasste Perioden (wie TT-UI-Timer).

#### 7.9.8 Globale Objekte (`port/globals.c`)

| Global | Verhalten |
|---|---|
| `console.log/info/debug(...args)` | fd 1; `console.warn/error(...)` fd 2. Argumente durch ein Leerzeichen getrennt, `\n` am Ende. Formatierung siehe unten. |
| `print(...args)` | wie `console.log` |
| `scriptArgs` | Array `[pfad, args…]` (Pfad absolut nach §7.9.3). In der REPL `[""]`. |
| `setTimeout(fn, ms=0, ...args)` → id ≥ 1 | einmalig nach `max(ms, 0)` ms. `fn` keine Funktion → `TypeError`. |
| `setInterval(fn, ms, ...args)` → id | periodisch, `ms < 1` gilt als 1 |
| `clearTimeout(id)`, `clearInterval(id)` | unbekannte id: keine Wirkung |
| `queueMicrotask(fn)` | falls die gepinnte Version es nicht selbst mitbringt: über `JS_EnqueueJob` |
| `tt_ui`, `ttos` | dieselben Objekte wie die gleichnamigen ES-Module (§7.9.9) |

**Formatierung für `console.*` und REPL:**
- Strings auf oberster Ebene roh, in Containern mit `"…"` (JSON-Escapes). Zahlen nach JS-`ToString`, BigInt mit `n`, `true/false/null/undefined` als Wort, Symbol als `Symbol(beschreibung)`.
- Funktion: `[Function: name]` bzw. `[Function (anonymous)]`.
- Error: `<name>: <message>` plus `stack`.
- Array: `[ 1, 2, "x" ]`, leer `[]`. Objekt: `{ a: 1, b: "x" }`, leer `{}`. Tiefe > 2 → `[Array]`/`[Object]`. Zyklen → `[Circular]`. Mehr als 100 Elemente → `... <n> more items`.
- Andere Objekte (Map, Set, Date, …): Ergebnis von `Object.prototype.toString` (z. B. `[object Map]`), bei Date `toISOString()`.

#### 7.9.9 Laden von Skripten & Modulen (`port/loader.c`)

- **Native Module:** `main` legt je ein einfaches Objekt für `ttos` und `tt_ui` an, füllt es (`mod_ttos.c` bzw. `qjs_tt_ui_init`), setzt die gleichnamigen Globals und registriert ES-Module `"ttos"` und `"tt_ui"`. Diese exportieren jede eigene Eigenschaft des Objekts unter ihrem Namen sowie `default` (= das Objekt). Also gilt `import * as tt_ui from "tt_ui"`, `import { Window } from "tt_ui"` und `import ttos from "ttos"`.
- **Auflösung von Modulnamen** (`JS_SetModuleLoaderFunc`):
  1. `"ttos"`, `"tt_ui"` → native Module.
  2. Beginnt der Name mit `./`, `../` oder `/` → relativ zum Verzeichnis des importierenden Moduls, rein textuell normalisiert.
  3. Sonst (bare name) → Suche in `/home/lib/<name>` und dann `/share/js/lib/<name>`.
  4. Kandidaten je Basis in dieser Reihenfolge: `<p>`, `<p>.js`, `<p>.ts`, `<p>.mjs`. Der erste, für den `ttos_stat` eine Datei meldet, gewinnt. Kein Treffer → `ReferenceError: Modul nicht gefunden: <name>`.
- Module mit Endung `.ts` werden vor dem Kompilieren gestrippt. Ein Strip-Fehler in einem importierten Modul wird als `SyntaxError` mit dem Text aus §7.9.3 geworfen (Exit 1, nicht 4: Exit 4 gilt nur für die Hauptdatei).
- `import.meta.url` = `file://<absoluter Pfad>`, `import.meta.main` = wahr nur für die Hauptdatei.
- Jedes Modul wird höchstens einmal geladen (QuickJS-Cache nach normalisiertem Namen).
- Dateien > 48 KiB oder nicht lesbar → Exception mit `ttos_strerror`.
- Keine Pakete (`package.json`, `node_modules`) und keine `index.js`-Auflösung.

#### 7.9.10 Modul `ttos` für JavaScript (`port/mod_ttos.c`)

Spiegelt das Python-Modul `ttos` (§7.7) und ergänzt, was JavaScript ohne `open()` braucht. Namen in `snake_case` wie in Python.

| Funktion | Ergebnis |
|---|---|
| `getpid()`, `uptime_ms()` | Zahl |
| `time()` | Sekunden (Syscall 27), Fehler → `OSError` |
| `sleep_ms(ms)` | blockiert den ganzen Prozess (in UI-Skripten Timer verwenden) |
| `log(msg)` | Syscall 26 |
| `sysinfo()` | Objekt mit denselben Schlüsseln wie in Python (`version` = `"TTOS 1.0"`, Wahrheitswerte als `boolean`) |
| `procs()` | Array von Objekten `{pid, parent, state, name, cpu_ticks, mem_bytes}` |
| `listdir(path="/home")` | Array von Namen (vollständig über eine READDIR-Schleife) |
| `stat(path)` | `{size, type: "file"\|"dir", read_only}` |
| `exists(path)` | `boolean` (`NOENT` → `false`, andere Fehler → `OSError`) |
| `mkdir(path)`, `remove(path)`, `rename(a, b)` | `undefined` |
| `read_file(path)` | String (UTF-8 dekodiert, ungültige Folgen → U+FFFD) |
| `write_file(path, text)` | Anzahl geschriebener Bytes (UTF-8). Legt an bzw. kürzt (`WRITE\|CREATE\|TRUNC`). |
| `append_file(path, text)` | Anzahl Bytes (`WRITE\|CREATE\|APPEND`) |
| `readline(prompt="")` | gibt `prompt` auf fd 1 aus, liest über `ttos_readline`, liefert die Zeile ohne `\n` oder `null` bei EOF |
| `cap_request(keyword)` | `boolean`, unbekanntes Keyword → `TypeError` |
| `exit(code=0)` | `qjs_exit(code)` |
| `argv` | dasselbe Array wie `scriptArgs` |
| `platform` | `"ttos"` |
| `OSError` | Klasse (`extends Error`), Eigenschaften `name = "OSError"`, `code` (negativer `TTOS_ERR_*`), `message` = `ttos_strerror(code)` |

Alle Syscall-Fehler werfen `ttos.OSError` (über `qjs_throw_oserror`). Falsche Argumenttypen werfen `TypeError`.

#### 7.9.11 REPL

- Prompt `> `, Fortsetzungs-Prompt `... `. Eine Eingabe gilt als unvollständig, solange `(`, `[` oder `{` außerhalb von Strings, Template-Literalen und Kommentaren offen sind. Dann wird die nächste Zeile angehängt.
- Auswertung als globales Skript. Ist das Ergebnis nicht `undefined`, wird es mit der Formatierung aus §7.9.8 ausgegeben (Strings mit Anführungszeichen).
- Exceptions werden gemeldet, die REPL läuft weiter. Nach jeder Eingabe: `qjs_run_jobs` und fällige Timer.
- Vor dem Lesen wird `stdout` geleert. EOF (Ctrl+D) → Exit 0. TypeScript gibt es in der REPL nicht.

### 7.10 TypeScript-Subset & Typ-Stripper (neu, Owner rust_drivers)

#### 7.10.1 Schnittstelle `port/ts_strip.h` (FROZEN, rust_drivers legt die Datei wörtlich an)

```c
/* TTOS 1.0 - TypeScript type stripper (spec rev 5 §7.10). FROZEN. */
#ifndef TTOS_TS_STRIP_H
#define TTOS_TS_STRIP_H

#include <stddef.h>
#include <stdint.h>

typedef struct ts_strip_error {
    uint32_t    line;     /* 1-based line of the offending token            */
    uint32_t    column;   /* 1-based byte column of the offending token     */
    const char* reason;   /* static ASCII text, German (spec §7.10.5)       */
} ts_strip_error_t;

/* Copies src[0..len) to out, replacing every TypeScript-only byte by ' '
 * (CR and LF are always kept). out must have room for len + 1 bytes; out[len] = '\0'.
 * Returns 0 on success, -1 on an unsupported or malformed construct (err filled,
 * out content undefined), -2 if cap < len + 1 or a pointer is NULL (err may be NULL then). */
int ts_strip(const char* src, size_t len, char* out, size_t cap, ts_strip_error_t* err);

#endif /* TTOS_TS_STRIP_H */
```

#### 7.10.2 Garantien (normativ)

1. **Gleiche Länge:** Die Ausgabe ist exakt `len` Bytes lang.
2. **Positionstreue:** Jedes Byte wird entweder unverändert kopiert oder durch ein Leerzeichen ersetzt. `\n` und `\r` bleiben immer stehen. Zeilen und Spalten jeder JS-Stelle sind also identisch mit der TS-Quelle.
3. **Nur TS-Syntax fällt weg:** Entfernt werden genau die Konstrukte aus §7.10.4. Alles andere bleibt Byte für Byte erhalten. Gültiges JavaScript ohne TS-Syntax kommt unverändert heraus.
4. **Nicht klassifizierbar:** Ist eine Stelle weder sicher TS noch ein verbotenes Konstrukt, bleibt sie unverändert. Der JS-Parser meldet dann einen `SyntaxError` mit korrekter Position.
5. **Ressourcen:** O(n), keine Allokation (Arbeitsspeicher nur auf dem Stack, ≤ 4 KiB), Verschachtelungstiefe ≤ 64 (sonst Fehler „Verschachtelung zu tief“). Eingaben bis 48 KiB.
6. Reines C11, abhängig nur von `<stddef.h>`, `<stdint.h>`, `<string.h>`. Kein QuickJS-Header, damit die Datei unabhängig übersetzt und getestet werden kann.

#### 7.10.3 Lexik

- Kommentare (`//`, `/* */`), String-Literale (`'…'`, `"…"` mit Escapes) und Template-Literale (`` `…${…}…` `` mit verschachtelten `${}` über einen Stack) werden erkannt und nie verändert. `///`-Direktiven sind Kommentare.
- **Regex-Literal:** `/` beginnt ein Regex-Literal, wenn das vorige signifikante Token fehlt, ein Operator oder Satzzeichen außer `)`, `]`, `}` ist, oder eines der Schlüsselwörter `return typeof instanceof in of new delete void throw case do else yield await`. Nach `}` gilt `/` als Regex (Anweisungsbeginn).
- Bezeichner nach ECMAScript (ASCII, `$`, `_`, Bytes ≥ 0x80 als Bezeichnerzeichen).

#### 7.10.4 Unterstützte Konstrukte (werden zu Leerzeichen)

| # | Konstrukt | Beispiel (entfernter Teil **fett** beschrieben) |
|---|---|---|
| 1 | Typannotation `: T` bei `let/const/var` (auch Destrukturierung), Parametern (auch Rest, mit Default), Rückgabetypen von Funktionen, Methoden, Arrow-Funktionen, Getter, Klassenfeldern und `catch (e: unknown)` | `let a: number = 1` → `: number` |
| 2 | Optional-Marker `?` bei Parametern und Klassenfeldern, Definite-Assignment `!` bei `let x!: T` und Feldern `x!: T` | `f(a?: string)` → `?: string` |
| 3 | `interface …` und `type X<…> = …` (auch mit `export` bzw. `export default interface`) – die ganze Anweisung | |
| 4 | `declare …` (`const/let/var/function/class/module/namespace/global/enum`) – die ganze Anweisung inklusive Block | |
| 5 | `import type …;`, `export type { … } [from …];`, `export type * from …;` – ganze Anweisung. Inline-`type` in `import { type A, B }` / `export { type A }` – der Specifier inklusive des folgenden Kommas | `import { type A, b }` → `import {         b }` |
| 6 | Typparameter-Listen `<…>` an `function`, `class`, Methoden, Arrow-Funktionen (`<T,>(x: T) => …`, `<T>(x: T) => …`) | |
| 7 | Typargumente: `name<…>(`, `obj.name<…>(`, `new Name<…>(` und `new Name<…>` ohne Klammer, `extends Base<…>`. Heuristik: `<` direkt (ohne Leerzeichen) nach Bezeichner oder qualifiziertem Namen, Inhalt besteht nur aus Typ-Token und ist balanciert, und direkt danach folgt `(` (bei `new`/`extends` auch `{`, `;`, `,`, `)` oder Zeilenende). Sonst ist `<` ein Vergleich. | `new Map<string, number>()` → `<string, number>` |
| 8 | `as T`, `as const`, `satisfies T` nach einem Ausdruck (Operator nur, wenn das vorige Token einen Ausdruck beendet und `as`/`satisfies` auf derselben Zeile steht) | |
| 9 | Non-Null-Assertion: Postfix-`!` direkt (ohne Leerzeichen) nach Bezeichner, `)` oder `]`, wenn das nächste Byte nicht `=` ist | `x!.y` → `x .y` |
| 10 | Klassen: Modifizierer `public private protected readonly override abstract declare` (auch `abstract class`), `implements A, B<…>`, Index-Signaturen, **Methodensignaturen ohne Rumpf** (Overloads, abstrakte Methoden) – das ganze Member | |
| 11 | Funktions-Overloads: `function f(…): T;` ohne Rumpf (auch mit `export`) – die ganze Anweisung | |
| 12 | `this`-Parameter `function f(this: T, …)` inklusive Komma | |
| 13 | Typ-Prädikate und Assertions im Rückgabetyp (`x is T`, `asserts x`, `asserts x is T`) | |

**Typ-Grammatik** (bestimmt das Ende eines Typs, Token wie §7.10.3):

```text
Type          := Conditional
Conditional   := Union [ "extends" Union "?" Type ":" Type ]
Union         := [ "|" ] Intersection { "|" Intersection }
Intersection  := [ "&" ] Operator { "&" Operator }
Operator      := ( "keyof" | "unique" | "readonly" | "infer" ) Operator | Postfix
Postfix       := Primary { "[" [ Type ] "]" }
Primary       := ParenOrFunc | Ctor | "{" Balanced "}" | "[" Balanced "]"
               | "typeof" QName [ TypeArgs ] | QName [ TypeArgs ] [ "is" Type ]
               | "asserts" Ident [ "is" Type ] | Literal | Template | "this"
ParenOrFunc   := [ TypeArgs ] "(" Balanced ")" [ "=>" Type ]     (mit "=>" = Funktionstyp)
Ctor          := [ "abstract" ] "new" [ TypeArgs ] "(" Balanced ")" "=>" Type
TypeArgs      := "<" Balanced ">"
QName         := Ident { "." Ident }
Balanced      := beliebige Token mit balancierten (), [], {}, <>  ("=>" zählt nicht als ">")
```

- Ein Typ endet auf Klammertiefe 0 vor `,` `)` `]` `}` `;` `=` (nicht `=>`), vor `{` in Rückgabeposition **nach** einem vollständigen Typ (Funktionsrumpf) und vor `=>` nach einem vollständigen Rückgabetyp einer Arrow-Funktion.
- **Ende eines `type`-Alias:** am ersten `;` auf Tiefe 0, oder an einem Zeilenende auf Tiefe 0, wenn der Typ dort vollständig ist und die nächste Zeile nicht mit `|`, `&`, `?`, `:`, `.`, `[` oder `=>` beginnt.
- **Doppelpunkt-Unterscheidung:** In Objekt-Literalen, `case`/`default`, Labels und dem Ternär-Operator (`?` … `:` auf gleicher Tiefe) ist `:` kein Annotationsbeginn. In Klammern ohne offenes `?` auf derselben Tiefe ist `:` eine Annotation (Arrow-Parameter).

#### 7.10.5 Nicht unterstützt (Fehler, `qjs` Exit 4)

| Konstrukt | `reason` (exakter Text) |
|---|---|
| `enum`, `const enum` (außer in `declare`) | `enum wird nicht unterstuetzt` |
| `namespace X {…}` / `module X {…}` (außer in `declare`) | `namespace wird nicht unterstuetzt` |
| Parameter-Properties (`constructor(private x: T)`) | `Parameter-Property wird nicht unterstuetzt` |
| Decorators `@x` | `Decorator wird nicht unterstuetzt` |
| Angle-Bracket-Assertion `<T>expr` | `Typ-Assertion <T>x wird nicht unterstuetzt, as verwenden` |
| `import x = …`, `export = …`, `export as namespace …` | `import/export = wird nicht unterstuetzt` |
| JSX (`<div>` in Ausdrucksposition, die keine Generic-Arrow ist) | `JSX wird nicht unterstuetzt` |
| Typ endet mit Dateiende / unbalanciert | `unvollstaendiger Typ` |
| Tiefe > 64 | `Verschachtelung zu tief` |

#### 7.10.6 Test-Korpus (rust_drivers, `userspace/share/js/tests/`)

| Datei | Zweck |
|---|---|
| `strip_basic.ts` | deckt **jede** Zeile der Tabelle §7.10.4 ab, dazu die Abgrenzungen (Ternär, Objekt-Literal, `case`, Label, Regex mit `:` und `<`, Template mit `${a ? b : c}`, Vergleich `a < b && c > d`, `!==`). ≥ 60 Zeilen, ASCII. |
| `strip_basic.expect.js` | erwartetes JS. Verglichen wird nach §7.9.3 `--strip-check` (ohne Leerraum), Leerraum darf also frei gesetzt werden. |
| `ts_enum.ts` | enthält in Zeile 3 ein `enum` → `qjs ts_enum.ts` muss Exit 4 liefern |
| `ts_param_prop.ts` | Parameter-Property → Exit 4 (nur manuell geprüft) |

### 7.11 JavaScript-API `tt_ui` (neu, Implementierung wm in `port/mod_tt_ui.c`)

**Grundsatz:** dieselbe API wie die Python-Bindung (§7.7): gleiche Klassen-, Methoden- und Parameternamen, gleiche Reihenfolge der Positionsargumente, gleiche Defaults, gleiches Verhalten. JS-spezifisch sind nur die folgenden Regeln.

```text
new tt_ui.Window(title="TT-UI", width=360, height=220)           -> Window   (ohne new: TypeError)
  Window.add_label(text, x=0, y=0)                               -> Widget
  Window.add_button(text, x=0, y=0, on_click=null, width=0)      -> Widget     on_click()
  Window.add_input(placeholder="", x=0, y=0, width=200, on_submit=null) -> Widget   on_submit(text)
  Window.add_checkbox(text, x=0, y=0, on_change=null)            -> Widget     on_change(checked: boolean)
  Window.add_textbox(x=0, y=0, width=200, height=100)            -> Widget
  Window.add_progress(x=0, y=0, width=200)                       -> Widget
  Window.add_canvas(x=0, y=0, width=200, height=100, on_mouse=null) -> Canvas  on_mouse(kind, x, y, buttons)
  Window.on_key(cb)       cb(key: number, ch: string, mods: number)
  Window.on_close(cb)     cb() -> boolean (false = offen lassen, alles andere schliesst)
  Window.every(ms, cb) -> timer_id · Window.cancel(timer_id)
  Window.set_title(text) · Window.close() · Window.run() · Window.is_dark()
  Window.width · Window.height                                    (nur lesbare Eigenschaften)
Widget: set_text(s) · get_text() -> string · append(s) · clear() · set_value(n) · get_value() -> number
        show() · hide() · enable() · disable() · focus()
Canvas extends Widget: clear(color=null) · pixel(x,y,color) · rect(x,y,w,h,color) · line(x0,y0,x1,y1,color) · text(x,y,s,color=null)
tt_ui.pump(timeout_ms=0) -> number · tt_ui.color(role) -> number
tt_ui.Window, tt_ui.Widget, tt_ui.Canvas (Klassen, Widget/Canvas nicht direkt konstruierbar: TypeError)
Konstanten wie Python: KEY_* MOD_* BG FG MUTED ACCENT PANEL OK WARN DANGER
```

**Argumente:**
- Positionsargumente wie in Python. Fehlende Argumente bzw. `undefined` → Default.
- **Benannte Argumente:** Ist das **letzte** Argument ein gewöhnliches Objekt (kein Array, keine Funktion, nicht `null`) und steht es nicht an der Stelle eines Text-Pflichtparameters, werden seine Eigenschaften mit den Python-Parameternamen gelesen: `w.add_button("OK", { x: 10, y: 40, on_click: () => … })`, `new tt_ui.Window({ title: "Demo", width: 300 })`. Wird ein Parameter positionell **und** benannt übergeben → `TypeError("doppeltes Argument <name>")`. Unbekannte Namen → `TypeError("unbekanntes Argument <name>")`.
- Zahlen werden mit `ToInt32` gelesen, Texte mit `ToString` (UTF-8 an TT-UI).
- Farben: Zahl 0xRRGGBB, `null`/`undefined` = Theme-Farbe (`FG` bzw. `PANEL`).
- Callbacks müssen Funktionen oder `null` sein, sonst `TypeError`. Sie werden mit `this = undefined` aufgerufen.

**Fehler:**
- TT-UI-Fehlercodes werden zu `ttos.OSError` (`qjs_throw_oserror`), z. B. Aufruf nach `close()` → `code === -14` (BADF), mehr als 64 Widgets → LIMIT.
- `new tt_ui.Window` schlägt fehl → `OSError` mit `ttui_last_error()`.
- `run()` oder `pump()` aus einem Callback → `ttos.OSError` mit `code === -9` (INVAL).

**Lebensdauer & GC (normativ):**
- Ein offenes Fenster hält eine starke Referenz auf sein JS-Objekt (Liste offener Fenster in `mod_tt_ui.c`), sodass es nicht eingesammelt wird, solange es offen ist. Nach `close` (auch durch `TTOS_EV_CLOSE`) wird die Referenz gelöst. `ttui_window_destroy` läuft im Finalizer des Window-Objekts bzw. sobald das Fenster geschlossen und das Objekt freigegeben ist.
- Window-Objekte halten ihre Callbacks und Widget-Objekte. Die Klassen haben `gc_mark`-Funktionen für alle gehaltenen `JSValue`s (Zyklen Fenster ↔ Closure werden so eingesammelt).
- `qjs_tt_ui_open_windows()` zählt Fenster mit `ttui_is_open`.

**Event-Integration:**
- Callbacks laufen innerhalb von `ttui_pump`. Wirft ein Callback, wird `qjs_report_exception` aufgerufen und die Schleife läuft weiter. Nach jedem Callback folgt **kein** sofortiges `qjs_run_jobs` (das macht der Loop nach dem Pump).
- `Window.run()`: Schleife, bis dieses Fenster geschlossen ist: `t = qjs_next_timer_ms()`, `ttui_pump(t < 0 ? TTOS_POLL_INFINITE : t)`, `qjs_run_due_timers`, `qjs_run_jobs`. JS-Timer und Promises laufen also auch während `run()`.
- `tt_ui.pump(timeout_ms)`: ein `ttui_pump(min(timeout_ms, Zeit bis zum nächsten JS-Timer))`, dann `qjs_run_due_timers` und `qjs_run_jobs`. Rückgabe = Ergebnis von `ttui_pump`.
- `ttos.exit(n)` aus einem Callback beendet den Prozess sofort (der Kernel räumt die Fenster ab).

---

## 8. Grenze C++ ↔ Rust (`abi/kernel_rust.h` FROZEN, unverändert)

### 8.1 Regeln

- **R1–R6** aus dem Header gelten: einziger Definierer, keine weak-Symbole, keine User-Zeiger, (ptr, len)-Strings, nicht blockierend, ohne Allokation, ohne Locks (E5), `TTOS_ERR_*` als Fehlercodes, Spiegelung in `abi.rs`.
- **R7:** Nur `kernel/fs/vfs.cpp` ruft `ttfs_rust_*` auf.
- **R8:** Der Panic-Handler schreibt `TTOS_PANIC rust: <datei>:<zeile>` und hält mit `cli; hlt` an. Kein `unwrap` auf Eingaben.
- **R9:** Null-Zeiger und Längen werden geprüft.
- **R10:** Typen-Mapping: `bool`↔`bool`, `size_t`↔`usize`, `uintN_t`↔`uN`, Out-Structs als `#[repr(C)]`.
- **R11:** genau ein `SyncCell`-Zustand pro Modul. Schlüsselmaterial wird volatil genullt.
- **R12:** Der Rust-Code bleibt FPU-frei (E12). Das Target-Feature `-sse,-sse2` bleibt, Gleitkommatypen sind im Crate verboten.

### 8.2 Funktionstabelle

| Funktion(en) | Implementiert in | Aufgerufen von | Kontext |
|---|---|---|---|
| `ttfs_rust_*` (A.1, A.2) | `rust_modules/ttfs` | `vfs.cpp` | pid 0 oder Syscall |
| `ttsb_init` | `rust_modules/sandbox` | `kmain` | Boot |
| `ttsb_proc_register/unregister` | `rust_modules/sandbox` | `kernel/proc` | pid 0 oder Syscall |
| `ttsb_check`, `ttsb_cap_for_path` | `rust_modules/sandbox` | `kernel/syscall` | Syscall |
| `ttsb_resolve` | `rust_modules/sandbox` | `kernel/syscall`, `kernel/proc` (Vorab-Freigabe Selftest, §9.4), TT-Sec | pid 0 oder Syscall |
| `ttsb_granted/declared` | `rust_modules/sandbox` | `kernel/proc`, TT-Sec, TT-Monitor | pid 0 oder Syscall |
| `ttsb_cap_describe/keyword` | `rust_modules/sandbox` | `kernel/gui`, TT-Sec, TT-Monitor, TT-Shell | pid 0 |
| `ttcrypto_sha256` | `rust_modules/crypto` | TT-Sec, TT-Shell | pid 0 |
| `c_block_read/write` (B) | `kernel/drivers/ata.cpp` | Rust TTFS | – |
| `ttos_k_log`, `ttos_k_uptime_ms` (B) | `kernel/rust_glue.cpp` | Rust | – |

**Rückgabe-Semantik der A.1-Funktionen (unverändert):**
- `read_file` → `min(size,max)` oder `TTOS_ERR_*`
- `write_file` → 0 bei Fehler
- `lookup_path` → `/` = 1
- `list_dir` sortiert nicht

### 8.3 `rust_modules/abi.rs` und 8.4 Crate-Struktur

Unverändert gegenüber Rev 3:
- `abi.rs` ist die einzige Quelle der ABI-Typen in Rust. Größen werden per `const assert` geprüft.
- `lib.rs` bindet die Module `abi klog crypto ttfs sandbox` ein. `net_sec/` bleibt leer.
- In M5c wird **kein** Rust-Code geändert. Der TS-Stripper ist Ring-3-C (§1: Rust gilt für Parser **im Kernel**).

---

## 9. Sandbox & Security

### 9.1 Policy von `ttsb_check(pid, cap)` (unverändert)

| # | Bedingung | Ergebnis |
|---|---|---|
| 1 | `pid == 0` | ALLOW |
| 2 | nicht genau ein Bit aus `TTOS_CAP_ALL_DEFINED` | DENY |
| 3 | pid unbekannt | DENY |
| 4 | `cap ∈ {NET, FS_SYSTEM}` | DENY |
| 5 | nicht deklariert | DENY |
| 6 | erteilt | ALLOW |
| 7 | abgelehnt | DENY |
| 8 | sonst | ASK |

- Beim Registrieren wird `deklariert ∩ AUTO_GRANT` (CONSOLE, GUI, SYSINFO) sofort erteilt.
- `resolve(true)` erteilt, `resolve(false)` lehnt ab bzw. widerruft.
- Entscheidungen gelten so lange, wie der Prozess lebt. Kinder erben nichts.
- `MAX_PROCS` = 32.

### 9.2 Manifest-Grammatik (unverändert)

- ASCII, ≤ 1024 Byte, `key=value`, `#` leitet einen Kommentar ein.
- Schlüssel: `name` (≤ 31), `caps` (Keywords `console gui fs_read fs_write fs_system proc sysinfo net vault`), `description`.
- Unbekanntes wird geloggt und ignoriert. Ohne Manifest gilt nur CONSOLE.
- Geparst wird in Rust.

### 9.3 Zuordnung Pfad → Capability (unverändert)

| Normalisierter Pfad | lesen | schreiben |
|---|---|---|
| `/home/vault…` | VAULT | VAULT |
| `/system…`, `/models…` | FS_SYSTEM | FS_SYSTEM |
| `/home…`, `/tmp…` | FS_READ | FS_WRITE |
| alle übrigen (`/`, `/apps…`, `/bin…`, `/share…`, …) | FS_READ | FS_SYSTEM |

Die Prüfung arbeitet mit Komponenten: `/homex` ist **nicht** `/home`.

### 9.4 Ablauf bei Syscalls mit Prompt (Owner sched_abi, unverändert)

1. `cap` bestimmen, dann `r = ttsb_check(pid, cap)`.
2. Das Ergebnis entscheidet:
   - `ALLOW`: ausführen.
   - `DENY`: `PERM`.
   - `ASK` ohne offenen Prompt: `Wm::prompt_open`. Bei `id < 0` → `PERM`. Sonst blockieren (E7).
3. Beim Neustart: `prompt_state`.
   - 0 → weiter blockieren.
   - 1 → `resolve(true)`, weiter mit Schritt 1.
   - 2 → `resolve(false)`, `PERM`.
4. **Vorab-Freigabe im Selftest-Modus:**
   - Nur wenn der Kernel mit `selftest=1` gestartet wurde.
   - `boot_selftest` gibt dem Selftest alle deklarierten Caps per `ttsb_resolve(pid, cap, true)` frei, Bit für Bit.
   - Jeder Prozess, der danach von einem Prozess aus dem Selftest-Baum gestartet wird, gehört ebenfalls zum Baum (internes Task-Flag, wird bei `spawn` vererbt). Er bekommt direkt nach `ttsb_proc_register` dieselbe Vorab-Freigabe seiner **eigenen** deklarierten Caps. Log: `TTOS_PROC_PREGRANT pid=<n> caps=0x<hex>`.
   - Damit laufen `python`, `qjs` und `mathtest` im Headless-Test ohne Popup. Außerhalb von `selftest=1` gibt es keine Vorab-Freigabe.

### 9.5 Invarianten (alle Worker)

- **Speicherrechte:** W^X für User-Seiten. Kernel-ELF: `.text` RX, `.rodata` R, `.data/.bss` RW+NX. SMEP, falls verfügbar.
- **User-Zeiger:** nur über §4.5. Keine Kernel-Adresse erreicht Ring 3.
- **Speicher nullen:** Neue User-Frames, freigegebene Frames, Kernel-Stacks, FPU-Seiten, Datei-Puffer, Passwort-Puffer und der VMK beim Sperren werden genullt.
- **FPU-Isolation:** Kein Task kann Register-Inhalte eines anderen Tasks lesen (E12.5).
- **Stealth:** Kein Block wird auf Disk geschrieben.
- **Popups:** Nur der Kernel zeichnet sie. Sie liegen oben, Erlauben geht nur per Maus. TT-UI-Fenster sind normale User-Fenster mit Kernel-Dekoration und können Popups weder verdecken noch ersetzen. Das gilt für Python- und JS-Fenster gleichermaßen.
- **Runtimes sind gewöhnliche Ring-3-Prozesse:** `python` und `qjs` haben keine Sonderrechte. Skripte erben die Caps aus dem Manifest der Runtime. Laden von Modulen aus `/home` ist ein `fs_read`-Zugriff mit Popup.
- **ELF-Loader** (unverändert):
  - `ET_EXEC`, `EM_X86_64`, `ELFCLASS64`, LE
  - `PT_LOAD` in `[0x400000, +16 MiB)`, `p_filesz ≤ p_memsz`, kein W+X, `e_entry` in einem X-Segment
  - kein `PT_INTERP`/`PT_DYNAMIC`, Überlaufprüfung
  - Verstoß → `NOEXEC`. `qjs.elf` muss unter 16 MiB bleiben (erwartet: ca. 1–2 MiB).

### 9.6 Bekannte Einschränkungen (bewusst)

- Built-in-Apps laufen ungeprüft in Ring 0.
- Berechtigungen sind nicht dauerhaft, kein zweites Tresor-Passwort, kein SMAP, kein ASLR.
- TTFS: Tag-Tabelle ohne Rollback-Schutz, kein Journal. Standard-Passwort `ttos`.
- Die Vorab-Freigabe im Selftest-Modus ist eine reine Testfunktion. Release-ISOs (M7) booten nie mit `selftest=1`.
- Die Integrität der vendored Runtimes beruht auf TOFU-Hashes in `runtimes.lock` (einmalig beim ersten Download festgehalten).

---

## 10. Userspace-ABI (libttos, `ttos.h` FROZEN; Implementierung kernel_core, libm rust_drivers)

### 10.1 Startzustand eines Prozesses (normativ, setzt sched_abi, unverändert)

**Stack** (von `USER_STACK_TOP` nach unten):
1. Argument-Strings
2. auf 8 Byte ausgerichtet `argv[0..argc]` mit `argv[argc] = NULL`
3. `rsp` 16-Byte-aligned unterhalb von `argv`

**Register:**

| Register | Wert |
|---|---|
| `rdi` | `argc` |
| `rsi` | `argv` |
| übrige GPRs | 0 |
| `rflags` | 0x202 |
| `cs` | 0x23 |
| `ss` | 0x1B |
| `rip` | `e_entry` |

`argv[0]` ist der Dateiname ohne `.elf`.

**FPU:** FCW = 0x037F, MXCSR = 0x1F80, alle x87- und XMM-Register = 0 (Template, E12.3).

**`crt0`:** ruft `main(argc, argv)` auf, ohne die Ausrichtung zu ändern. Beim Eintritt in `main` gilt `rsp ≡ 8 (mod 16)`, wie die SysV-ABI es verlangt. Danach `exit(rückgabewert)` (leert alle Streams, §10.7).

### 10.2 `userspace/libttos/user.ld` (unverändert)

- `ENTRY(_start)`, Basis `0x400000`.
- Drei `PT_LOAD`-Segmente, je 4-KiB-aligned: `.text` RX, `.rodata` R, `.data`+`.bss` RW.
- Verworfen werden `.eh_frame*`, `.note*`, `.comment`.
- Kein `PT_INTERP`, kein `PT_DYNAMIC`, kein TLS.

### 10.3 Verhalten von libttos

- **Syscall-Stubs:** Inline-`int $0x80`, `r10` als 4. Argument, Clobber `"memory"`, Rückgabe roh.
- **Pfad-Wrapper:** übergeben `(ptr, strlen)`.
- **`ttos_readline`:** liest fd 0 bis `\n` (wird verworfen). Rückgabe ist die Länge, 0 = EOF. Eine zu lange Zeile wird abgeschnitten, der Rest verworfen.
- **`ttos_time`:** Syscall 27.
- **`printf`-Familie:** fd 1, 256-Byte-Zeilenpuffer, Ganzzahlformate wie Rev 3, `%f %F %e %E %g %G` für `double` (Default-Präzision 6, Präzision ≤ 17, ≥ 15 signifikante Stellen, kaufmännisch gerundet, `inf`/`nan`/`-0.0` korrekt).
- **`malloc`:** First-Fit auf `ttos_mmap_anon`, 16-Byte-Alignment, `free` fasst Nachbarn zusammen, überlaufsicher. **Neu:** `malloc_usable_size` (§10.5).
- **Keine Allokation vor `main` (neu, normativ):** `crt0` und die statische Initialisierung von libttos rufen weder `malloc` noch `ttos_mmap_anon` auf. Puffer von `stdin`/`stdout`/`stderr` sind statisch. Datei-Streams allozieren erst in `fopen`.
- **`ttos_strerror`:** dieselben Texte wie `Vfs::strerror`.

### 10.4 Exit-Codes (unverändert)

| Ursache | Code |
|---|---|
| `main`-Rückgabe oder `ttos_exit`/`exit` | der Wert selbst |
| `KILL` | −9 |
| #PF, #GP, #SS, #NM und sonstige Exceptions | −11 |
| #UD | −4 |
| #DE, #MF, #XM | −8 |
| `abort()`, fehlgeschlagenes `assert` | −6 |

Runtimes definieren zusätzlich eigene positive Codes (Python §7.7, QuickJS §7.9.3).

### 10.5 Standard-C-Header (Owner kernel_core, außer `math.h`)

Die Header liegen in `userspace/libttos/include/` neben `ttos.h`. Jeder bindet `ttos.h` nicht ein, sondern nur `<stddef.h>`, `<stdint.h>` und `<stdarg.h>` von clang (und andere libttos-Standard-Header, wo der C-Standard das verlangt). Die Deklarationen sind mit `ttos.h` kompatibel. `<stddef.h> <stdint.h> <stdarg.h> <stdbool.h> <limits.h> <float.h> <stdatomic.h>` liefert clang selbst.

| Header | Inhalt (Pflicht, **neu in M5c fett**) |
|---|---|
| `string.h` | `memcpy memmove memset memcmp memchr strlen strnlen strcmp strncmp strcpy strncpy strlcpy strcat strncat strchr strrchr strstr strspn strcspn strpbrk strdup strndup strerror`. **`strerror(e)`: `e < 0` → `ttos_strerror(e)`; `e > 0` → errno-Wert über die Tabelle §10.7 zurück auf `TTOS_ERR_*` und dessen Text; `EDOM` → `"Argument ausserhalb des Definitionsbereichs"`, `ERANGE` → `"Ergebnis ausserhalb des Wertebereichs"`; `0` → `"Kein Fehler"`.** |
| `stdlib.h` | `malloc calloc realloc free abs labs llabs div strtol strtoul strtoll strtoull strtod strtof atoi atol atof qsort bsearch abort exit _Exit atexit (≤ 8) getenv (→ NULL) rand srand (LCG, RAND_MAX 0x7FFFFFFF)`, `EXIT_SUCCESS EXIT_FAILURE`, `MB_CUR_MAX 1` |
| `stdio.h` | `FILE` (opak), **`stdin`**, `stdout`, `stderr`, `printf fprintf vprintf vfprintf snprintf vsnprintf sprintf puts fputs putchar fputc putc fwrite fflush`, **`fopen fclose fread fgets fgetc getc getchar ungetc fseek ftell rewind feof ferror clearerr remove rename perror`**, **`SEEK_SET SEEK_CUR SEEK_END FOPEN_MAX (16) BUFSIZ (256) EOF`**. Semantik §10.7. |
| `ctype.h` | `isdigit isalpha isalnum isspace isupper islower isxdigit isprint isgraph ispunct iscntrl toupper tolower` (nur ASCII) |
| `assert.h` | `assert(e)` → `__ttos_assert_fail(#e, __FILE__, __LINE__)`: Meldung auf fd 2, dann Exit −6. Mit `NDEBUG` leer. `static_assert`. |
| `errno.h` | `extern int errno;` und die Werte aus §10.7 (positive Linux-Nummern): `EPERM ENOENT ESRCH EIO ENOEXEC EBADF EAGAIN ENOMEM EACCES EFAULT EEXIST ENOTDIR EISDIR EINVAL EMFILE EFBIG ENOSPC EROFS EDOM ERANGE ENAMETOOLONG ENOSYS ENOTEMPTY ETIMEDOUT` |
| `setjmp.h` | `jmp_buf` (8 × `uint64_t`: rbx rbp r12 r13 r14 r15 rsp rip), `setjmp`/`longjmp` in `src/setjmp.S`. `longjmp(env, 0)` liefert 1. |
| `alloca.h` | `#define alloca(n) __builtin_alloca(n)` |
| `inttypes.h` | `PRId8…PRId64`, `PRIu*`, `PRIx*`, `PRIX*`, `PRIdPTR`, `PRIuPTR`, `PRIxPTR` (LP64: 64 Bit = `"l"`) |
| `time.h` | `time_t` (int64), `clock_t`, `CLOCKS_PER_SEC 1000`, `time(time_t*)`, `clock()`. **Neu:** `struct tm` (die neun Standardfelder + `long tm_gmtoff` + `const char* tm_zone`), `struct timespec` (`tv_sec`, `long tv_nsec`), `clockid_t`, `CLOCK_REALTIME` (0), `CLOCK_MONOTONIC` (1), `gmtime_r localtime_r gmtime localtime mktime timegm difftime clock_gettime`. |
| **`sys/time.h`** | **neu:** `struct timeval` (`time_t tv_sec`, `long tv_usec`), `struct timezone` (`tz_minuteswest`, `tz_dsttime`), `gettimeofday(struct timeval*, void*)` |
| **`malloc.h`** | **neu:** `size_t malloc_usable_size(void* p)` (≥ angeforderte Größe, `NULL` → 0) sowie die `stdlib.h`-Allokatordeklarationen |
| **`fenv.h`** | **neu:** `FE_TONEAREST FE_DOWNWARD FE_UPWARD FE_TOWARDZERO`, `FE_ALL_EXCEPT` (+ die fünf Einzelflags), `fegetround`, `fesetround` (setzt MXCSR-RC **und** x87-RC gemeinsam, ungültiger Modus → ≠ 0), `feclearexcept`, `fetestexcept` (über MXCSR) |
| `math.h` | §10.6 (Owner rust_drivers) |

**Semantik der neuen Zeitfunktionen (normativ):**
- **Zeitzone:** Es gibt keine. Die RTC-Zeit (Syscall 27) gilt als UTC. `localtime_r` ≡ `gmtime_r`, `tm_gmtoff = 0`, `tm_zone = "UTC"`, `tm_isdst = 0`. `mktime` ≡ `timegm`.
- **`gmtime_r`:** proleptischer Gregorianischer Kalender für das ganze `time_t`-Intervall, das `int tm_year` darstellen kann. Außerhalb davon `NULL` mit `errno = ERANGE`. `tm_wday` 0 = Sonntag (C-Standard), `tm_yday` 0-basiert. `gmtime`/`localtime` nutzen einen statischen Puffer.
- **`mktime`/`timegm`:** normalisieren Felder außerhalb ihres Bereichs (z. B. `tm_mday = 32`), schreiben die normalisierte Struktur zurück und liefern die Sekunden.
- **`gettimeofday`:** Beim ersten Aufruf merkt sich libttos `base_s = ttos_time()` (bei Fehler 0) und `base_ms = ttos_uptime_ms()`. Ergebnis jedes Aufrufs: `base_s · 1000 + (ttos_uptime_ms() − base_ms)` Millisekunden, aufgeteilt in `tv_sec`/`tv_usec`. Monoton, ms-Auflösung, feste Abweichung < 1 s zur RTC. Zweites Argument wird ignoriert (ist es nicht `NULL`, werden seine Felder 0). Rückgabe 0.
- **`clock_gettime`:** `CLOCK_REALTIME` = `gettimeofday`, `CLOCK_MONOTONIC` = `ttos_uptime_ms()`. Andere IDs → −1, `errno = EINVAL`.

`strtod` beherrscht dezimal mit Exponent, `inf`/`infinity`/`nan` (ohne Groß-/Kleinschreibung) und hexadezimale Gleitkommazahlen. Erlaubter Fehler ≤ 1 ULP. Bei Überlauf: `errno = ERANGE`.

**Weitere Symbole beim Link von `qjs.elf`:** Fehlt dort ein Standard-C-Symbol, das nicht in dieser Tabelle steht, entscheidet die Reparaturwelle: generisches C/POSIX → kernel_core (Header-Tabelle oben erweitern, Revision nicht nötig, CR-Eintrag genügt), Thread-Bezug → sched_abi (§7.9.4), Mathematik → rust_drivers.

### 10.6 libm (Owner rust_drivers)

**Dateien:** `userspace/libttos/include/math.h` und `userspace/libttos/src/math/*.c`, alle C11 und FPU-basiert (SSE2). Eine Portierung aus **musl** (MIT) ist erlaubt und erwünscht. In dem Fall steht in jeder Datei ein Herkunftskommentar, und `userspace/libttos/src/math/COPYRIGHT.musl` enthält den Lizenztext. `long double` wird nicht verwendet.

**`math.h` – Pflichtumfang:**
- Makros: `HUGE_VAL INFINITY NAN FP_NAN FP_INFINITE FP_ZERO FP_SUBNORMAL FP_NORMAL`, `M_E M_LOG2E M_LOG10E M_LN2 M_LN10 M_PI M_PI_2 M_PI_4 M_1_PI M_2_PI M_2_SQRTPI M_SQRT2 M_SQRT1_2`, `isnan isinf isfinite signbit fpclassify isnormal` (über `__builtin_*`)
- Funktionen (`double`):
  - `fabs floor ceil trunc round lround rint lrint nearbyint fmod remainder modf frexp ldexp scalbn copysign nan fmin fmax fdim`
  - `sqrt cbrt hypot pow exp exp2 expm1 log log2 log10 log1p`
  - `sin cos tan asin acos atan atan2 sinh cosh tanh asinh acosh atanh`
  - `erf erfc tgamma lgamma`
  - **neu in M5c:** `nextafter fma llrint llround ilogb logb`
- Funktionen (`float`): `sqrtf fabsf floorf ceilf`, **neu:** `truncf roundf fmodf`

**Genauigkeit:** ≤ 1 ULP für `sqrt` (über `sqrtsd`, exakt), `floor`, `ceil`, `trunc`, `fmod`, `frexp`, `ldexp`, `copysign`, `fabs`, **`nextafter`, `fma` (exakt, einmal gerundet), `truncf`, `roundf`, `fmodf`** (alle exakt). Für alle anderen gilt ≤ 2 ULP. Sonderwerte (±0, ±inf, nan) wie C99 Annex F.

**`/bin/mathtest`** (rust_drivers):
- mindestens **75** Referenzfälle aus fest einkompilierten Werten (die neuen Funktionen mit mindestens je einem Normal- und einem Sonderfall)
- exakte Funktionen bitgenau, alle übrigen mit relativer Toleranz 1e-15
- Sonderwerte werden bitgenau geprüft
- Ausgabe `mathtest <n> FAIL <name>` bzw. `mathtest ok <anzahl>`
- Exit 0 oder die Nummer des ersten Fehlers

### 10.7 Datei-Streams & errno-Abbildung (neu, Owner kernel_core)

**Modell:** Ein Datei-`FILE` hält den **ganzen Dateiinhalt** in einem User-Puffer (Dateien sind ≤ `TTOS_FILE_MAX` = 48 KiB). Der Kernel-FD ist nur während `fopen` und `fflush` offen. Das braucht keinen Seek-Syscall und hält höchstens einen Kernel-FD gleichzeitig.

| Funktion | Verhalten |
|---|---|
| `fopen(path, mode)` | Modi `r w a r+ w+ a+`, jeweils optional mit `b` (ohne Wirkung, keine Textumwandlung). Anderer Modus → `NULL`, `errno = EINVAL`. Mehr als `FOPEN_MAX` (16) offene Datei-Streams → `NULL`, `EMFILE`. |
| ↳ `r`, `r+` | `ttos_open(path, READ)` (bei `r+` `READ\|WRITE`), ganzen Inhalt lesen, `ttos_close`. Position 0. |
| ↳ `w`, `w+` | `ttos_open(path, WRITE\|CREATE\|TRUNC)` und sofort `ttos_close` (legt die leere Datei an und löst ein eventuelles Popup **jetzt** aus). Puffer leer. |
| ↳ `a`, `a+` | `ttos_open(path, READ\|WRITE\|CREATE)`, Inhalt lesen, `ttos_close`. Jede Schreiboperation geht ans Ende (C-Semantik), Lesen ab Position (bei `a+`). |
| `fread`, `fgetc`/`getc`, `fgets`, `ungetc` (1 Zeichen) | aus dem Puffer ab Position. Ende → EOF-Flag. Lesen auf `w`/`a` → Fehler-Flag, `errno = EBADF`. |
| `fwrite`, `fputc`/`putc`, `fputs`, `fprintf`/`vfprintf` | in den Puffer ab Position (erweitert ihn), Dirty-Flag. Über 48 KiB hinaus: kurzer Schreibvorgang, Fehler-Flag, `errno = EFBIG`. Schreiben auf `r` → Fehler-Flag, `EBADF`. |
| `fseek(f, off, SEEK_SET\|SEEK_CUR\|SEEK_END)` | Ziel in `[0, size]`, sonst −1 und `EINVAL`. Löscht EOF-Flag und `ungetc`-Zeichen. |
| `ftell`, `rewind`, `feof`, `ferror`, `clearerr` | C-Standard |
| `fflush(f)` | Dirty-Datei: `ttos_open(path, WRITE\|CREATE\|TRUNC)`, ganzen Puffer schreiben, `ttos_close`. Fehler → `EOF` und `errno`. `fflush(NULL)` leert `stdout` und alle Datei-Streams. |
| `fclose(f)` | `fflush`, dann Puffer freigeben. Rückgabe 0 oder `EOF`. |
| `stdin`, `getchar`, `fgets(…, stdin)` | Lesen von fd 0 über `ttos_read` mit 256-Byte-Puffer. `stdin` ist nur lesbar. |
| `stdout`, `stderr` | **unverändert** (zeilengepuffert bzw. ungepuffert). Lesen darauf → Fehler. `fseek` auf Std-Streams → −1, `EBADF`. |
| `remove(path)` | `ttos_unlink`, 0 oder −1 mit `errno` |
| `rename(a, b)` | `ttos_rename`, 0 oder −1 mit `errno` |
| `perror(s)` | `"<s>: <strerror(errno)>\n"` auf `stderr` (ohne `"<s>: "`, wenn `s` leer oder `NULL`) |
| `exit` | leert alle Streams (wie `fflush(NULL)`), dann `atexit`-Funktionen in umgekehrter Reihenfolge, dann `ttos_exit`. `_Exit` und `abort` leeren nichts. |

**Snapshot-Semantik:** Ein Stream sieht den Inhalt von `fopen`. Änderungen anderer Prozesse dazwischen gehen beim `fflush` verloren (bewusst, dokumentiert in `README.txt`).

**Abbildung `TTOS_ERR_*` → `errno`** (bei jedem fehlgeschlagenen libc-Aufruf, der intern einen Syscall macht):

| TTOS | errno | Wert | | TTOS | errno | Wert |
|---|---|---|---|---|---|---|
| `PERM` | `EACCES` | 13 | | `NOMEM` | `ENOMEM` | 12 |
| `NOENT` | `ENOENT` | 2 | | `BADF` | `EBADF` | 9 |
| `EXIST` | `EEXIST` | 17 | | `FAULT` | `EFAULT` | 14 |
| `NOTDIR` | `ENOTDIR` | 20 | | `NOSYS` | `ENOSYS` | 38 |
| `ISDIR` | `EISDIR` | 21 | | `SRCH` | `ESRCH` | 3 |
| `NOSPC` | `ENOSPC` | 28 | | `LIMIT` | `EMFILE` | 24 |
| `LOCKED` | `EACCES` | 13 | | `AGAIN` | `EAGAIN` | 11 |
| `ROFS` | `EROFS` | 30 | | `TIMEOUT` | `ETIMEDOUT` | 110 |
| `INVAL` | `EINVAL` | 22 | | `NOEXEC` | `ENOEXEC` | 8 |
| `TOOBIG` | `EFBIG` | 27 | | `NAMETOOLONG` | `ENAMETOOLONG` | 36 |
| `NOTEMPTY` | `ENOTEMPTY` | 39 | | `IO` | `EIO` | 5 |

Zusätzlich `EPERM` 1, `EDOM` 33, `ERANGE` 34. Für die Rückrichtung in `strerror` gilt bei Mehrdeutigkeit (`EACCES`) `PERM`.

---

## 11. Integration, Test & Abnahme

### 11.1 Ablauf nach der Welle

0. (vor der Welle) Baseline nach §0.5 P8.
1. `python scripts/build_iso.py --test`
2. `python scripts/build_iso.py --test --stealth`

Ein Link-Fehler geht an den Owner des fehlenden Symbols (§12.2, §10.5 letzter Absatz). Ein fehlender Marker oder eine fehlende Pflichtzeile geht an den Owner aus §11.3/§11.4.

### 11.2 QEMU (kanonisch)

**Interaktiv:**
```text
qemu-system-x86_64 -M pc -m 512M -cdrom ttos-1.0.iso \
  -drive file=build/ttfs.img,format=raw,if=ide,index=0 \
  -serial stdio -rtc base=localtime -vga std
```

**Test:** gleiche Zeile mit diesen Änderungen:
- `ttos-test.iso` statt `ttos-1.0.iso`
- `build/ttfs-test.img` statt `build/ttfs.img`
- zusätzlich `-display none -no-reboot`
- `-serial file:build/serial-test.log` statt `-serial stdio`

Timeout: **240 s** (bisher 150 s, wegen der zusätzlichen QuickJS-Läufe). Abbruch bei `TTOS_USER_OK`, `TTOS_USER_FAIL` oder `TTOS_PANIC`. Das Standard-CPU-Modell `qemu64` hat SSE2 und FXSR.

### 11.3 Erwartete Marker & Pflichtzeilen (Owner der Prüfung: kernel_core in `build_iso.py`)

**Marker (Reihenfolge verbindlich, unverändert):**

| # | Marker | Normal | Stealth |
|---|---|---|---|
| 1 | `TTOS_INITRD_OK files=` | ✓ | ✓ |
| 2 | `TTOS_TTFS_FORMAT reason=empty` | ✓ | – |
| 3 | `TTOS_TTFS_OK mode=` | `mode=normal disk=1 unlocked=0` | `mode=stealth disk=0 unlocked=1` |
| 4 | `TTOS_SANDBOX_OK` | ✓ | ✓ |
| 5 | `TTOS_FPU_OK mode=fxsave` | ✓ | ✓ |
| 6 | `TTOS_SCHED_OK` | ✓ | ✓ |
| 7 | `TTOS_WM_OK` | ✓ | ✓ |
| 8 | `TTOS_BOOT_OK` | ✓ | ✓ |
| 9 | `TTOS_PROC_SPAWN pid=1 name=selftest` | ✓ | ✓ |
| 10 | `TTOS_USER_OK` | ✓ | ✓ |

**Pflichtzeilen (beliebige Reihenfolge, müssen vor `TTOS_USER_OK` stehen):**
- aus M5b: `[selftest] 16 fpu_basic ok`, `[selftest] 17 fpu_isolation ok`, `[selftest] 19 tt_ui ok`, `[selftest] 20 libm ok`, `[selftest] 21 python ok`, `PY_SELFTEST OK`
- **neu:** `[py] 14 json ok`, `[py] 15 re ok`
- **neu:** `[selftest] 22 stdio_file ok`, `[selftest] 23 js ok`, `[selftest] 24 ts ok`, `[selftest] 25 ts_strip ok`
- **neu:** `JS_SELFTEST OK`, `TS_SELFTEST OK`

**Verboten** in beiden Läufen: `TTOS_PANIC`, `CPU EXCEPTION`, `TTOS_USER_FAIL`, `TTOS_TTFS_CORRUPT`, `PY_SELFTEST FAIL`, **`JS_SELFTEST FAIL`, `TS_SELFTEST FAIL`**, `mathtest` mit `FAIL`, **`strip-check: Abweichung`**.

(Die Zeile `TypeScript: enum wird nicht unterstuetzt …` aus Prüfung 25 ist erwartet und **nicht** verboten.)

### 11.4 Prüfumfang von `selftest` (Owner shell_ui)

Logformat wie bisher: `[selftest] <n> <name> ok|skip|FAIL`. Der Exit-Code ist die Nummer der ersten fehlgeschlagenen Prüfung, oder 0. Die Prüfungen 1–21 bleiben **unverändert**. Neu sind:

| Nr | Name | Prüfung |
|---|---|---|
| 22 | `stdio_file` | 1. `fopen("/share/README.txt","r")` ≠ NULL. 2. `fgets` liefert eine nichtleere erste Zeile. 3. `fseek(f,0,SEEK_END)` = 0 und `ftell` = Größe aus `ttos_stat`. 4. `rewind`, `fread` der ganzen Größe liefert genau diese Anzahl, danach `fgetc` = `EOF` und `feof` ≠ 0. 5. `fclose` = 0. 6. `fopen("/share/gibtsnicht","r")` = NULL mit `errno == ENOENT`. 7. Nur wenn `sysinfo.ttfs_unlocked`: `fopen("/tmp/st_stdio.txt","w")`, `fprintf(f,"%d %s\n",42,"ok")`, `fclose`; wieder lesen = `"42 ok\n"`; `remove` = 0. Sonst entfällt Schritt 7 (Prüfung trotzdem `ok`). |
| 23 | `js` | `spawn("/bin/qjs.elf", "/share/js/selftest.js")`, warten mit `WAIT_NOHANG` + `sleep_ms(50)`, höchstens 60 s, Status 0. Timeout → `kill`, FAIL. |
| 24 | `ts` | wie 23 mit `/share/js/selftest_ts.ts` |
| 25 | `ts_strip` | 1. `spawn("/bin/qjs.elf", "--strip-check /share/js/tests/strip_basic.ts /share/js/tests/strip_basic.expect.js")` → Status 0. 2. `spawn("/bin/qjs.elf", "/share/js/tests/ts_enum.ts")` → Status **4**. Je höchstens 30 s. |

**`/share/python/selftest.py`** (shell_ui) – Format und Prüfungen 1–13 unverändert. Neu:

| n | Prüfung |
|---|---|
| 14 | `json`: `json.loads('{"a": [1, 2.5, "x", null, true, false]}') == {"a": [1, 2.5, "x", None, True, False]}` · `json.dumps([1, "s", None]) == '[1, "s", null]'` · `json.dumps({"k": 1}, separators=(",", ":")) == '{"k":1}'` · `s = io.StringIO(); json.dump({"x": [1]}, s); json.loads(s.getvalue()) == {"x": [1]}` · `json.load(io.StringIO("[3]")) == [3]` · `json.loads("{")` wirft `ValueError` |
| 15 | `re`: `re.match(r"(\d+)-(\d+)", "12-34").group(2) == "34"` · `re.sub(r"\s+", " ", "a  b\tc") == "a b c"` · `re.compile(",").split("a,b,c") == ["a", "b", "c"]` (MicroPython 1.24.1 hat kein `re.split` auf Modulebene) · `re.search("b+", "abbbc").span() == (1, 4)` · `re.compile("a\|b").search("xxb").group(0) == "b"` |
| 16 | `file_json`: Ist `sysinfo()["ttfs_unlocked"]` gesetzt: mit `open("/tmp/py_st.json", "w")` per `json.dump` schreiben, mit `json.load(open(...))` zurücklesen und vergleichen, dann `ttos.remove`. Sonst **skip**. |

**`/share/js/selftest.js`** (shell_ui; ES-Modul, weil es `import` nutzt):
- Jede Prüfung gibt `[js] <n> <name> ok|skip` aus (über `console.log`). Jede Prüfung läuft in `try/catch`, eine Exception zählt als Fehler (Meldung auf `console.error`).
- Bei Erfolg: `JS_SELFTEST OK`, dann `ttos.exit(0)`. Beim ersten Fehler: `JS_SELFTEST FAIL <n>`, dann `ttos.exit(n)`.

| n | Name | Prüfung |
|---|---|---|
| 1 | `numbers` | `7/2 === 3.5`, `Math.floor(-7/2) === -4`, `String(0.1+0.2) === "0.30000000000000004"`, `(3.14159).toFixed(2) === "3.14"`, `String(1e21) === "1e+21"`, `parseFloat("2.5e3") === 2500` |
| 2 | `bigint` | `(2n ** 100n).toString() === "1267650600228229401496703205376"` |
| 3 | `math` | `Math.sqrt(16) === 4`, `Math.abs(Math.sin(Math.PI/2) - 1) < 1e-12`, `Math.hypot(3, 4) === 5`, `Math.cbrt(27) === 3`, `Math.round(-1.5) === -1`, `Math.trunc(-4.7) === -4` |
| 4 | `strings` | Template-Literal mit Ausdruck, `split`/`join`, `padStart`, `toUpperCase`, `includes`, `"x".repeat(3) === "xxx"`, `"\u00e4\u00f6\u00fc".length === 3` |
| 5 | `collections` | `map`/`filter`/`reduce`, Destrukturierung mit Defaults, Spread, `Object.entries`, `[10, 9, 1].sort((a, b) => a - b)` = `[1, 9, 10]`, `Array.from({length: 3}, (_, i) => i * i)` = `[0, 1, 4]`, `Map`/`Set` Einfügereihenfolge |
| 6 | `classes` | `extends`, `super`, Getter, `static`, privates Feld `#n` |
| 7 | `gen_closure` | Generator, Closure-Zähler, eigenes Iterable mit `for…of` |
| 8 | `exceptions` | `try/catch/finally`-Reihenfolge, eigene Error-Unterklasse mit `instanceof`, `e.message` |
| 9 | `json` | `JSON.stringify({a: [1, "x", null, true]}) === '{"a":[1,"x",null,true]}'`, Rundlauf über `JSON.parse`, `JSON.parse('"\\u00e4"') === "\u00e4"` |
| 10 | `regexp` | `/(?<y>\d{4})-(?<m>\d{2})/.exec("2026-11").groups.m === "11"`, `"a1b22".replace(/\d+/g, "#") === "a#b#"`, `/^\p{L}+$/u.test("abc")` |
| 11 | `async` | Reihenfolge `["sync", "micro", "timeout"]` aus synchronem Code, `Promise.resolve().then(…)` und `setTimeout(…, 0)`. Gewartet wird per Top-Level-`await`. `await Promise.all([…])` liefert die Werte in Reihenfolge. |
| 12 | `timers` | `setTimeout(…, 20)` feuert frühestens 20 ms (gemessen mit `ttos.uptime_ms()`) später. `setInterval` feuert dreimal, dann `clearInterval`. |
| 13 | `modules` | `import { add, mean } from "mathutil"` (bare → `/share/js/lib/mathutil.js`): `add(2, 3) === 5`. `import { shout } from "./lib/strutil.ts"`: `shout("hi") === "HI!"` (TS-Modul aus JS). |
| 14 | `ttos` | `ttos.getpid() > 0`, `ttos.sysinfo().version === "TTOS 1.0"`, `ttos.listdir("/").includes("bin")`, `ttos.stat("/share/js/selftest.js").type === "file"`, `ttos.stat("/share/gibtsnicht")` wirft `ttos.OSError` mit `code === -2`, `ttos.exists("/share") === true` |
| 15 | `file_io` | Wenn `ttos.sysinfo().ttfs_unlocked`: `write_file`/`append_file`/`read_file`/`remove` auf `/tmp/js_st.txt` mit Inhaltsprüfung (inklusive `"\u00e4"` als UTF-8-Rundlauf). Sonst **skip**. |
| 16 | `date` | `new Date(0).toISOString() === "1970-01-01T00:00:00.000Z"`, `Date.UTC(2024, 0, 1) === 1704067200000`, `new Date(0).getTimezoneOffset() === 0`. Liefert `ttos.time()` einen Wert: `Math.abs(Date.now() / 1000 - ttos.time()) <= 2`. |
| 17 | `tt_ui` | `const w = new tt_ui.Window("js", 200, 120)` · `const l = w.add_label("x", 10, 10)` · `l.set_text("ok")`, `l.get_text() === "ok"` · `const i = w.add_input({ placeholder: "p", x: 10, y: 40, width: 100 })`, `i.set_text("\u00e4b")`, `i.get_text() === "\u00e4b"` · `const p = w.add_progress(10, 80, 100)`, `p.set_value(150)`, `p.get_value() === 100` · `w.add_button("b", 10, 100, () => {})` liefert ein Widget · `w.width > 0` · `tt_ui.pump(0) >= 0` · `w.add_label("x", 1, { x: 2 })` wirft `TypeError` (doppeltes Argument `x`) · `w.close()` · danach wirft `l.set_text("y")` `ttos.OSError` mit `code === -14` |
| 18 | `args` | `scriptArgs[0].endsWith("/share/js/selftest.js")`, `ttos.argv === scriptArgs` |

**`/share/js/selftest_ts.ts`** (shell_ui; Modul wegen `import`):
- Format wie oben mit Präfix `[ts]`, Abschluss `TS_SELFTEST OK` bzw. `TS_SELFTEST FAIL <n>`.

| n | Name | Prüfung (der Quelltext nutzt das jeweilige TS-Konstrukt, geprüft wird das Laufzeitergebnis) |
|---|---|---|
| 1 | `annotations` | annotierte Variablen, Parameter mit Default und `?`, Rückgabetypen, Rest-Parameter `...xs: number[]`, `catch (e: unknown)` |
| 2 | `types` | `interface` (mehrzeilig, auch `export interface`), mehrzeiliger `type`-Alias mit führendem `\|`, Objekt-Typ-Literal, Tupel, Funktionstyp `(a: number) => string` in einer Annotation, bedingter Typ, `keyof typeof` |
| 3 | `generics` | `function id<T>(x: T): T`, `id<number>(5) === 5`, `new Map<string, number>()`, Generic-Arrow `<T,>(x: T): T => x`, generische Klasse `Box<T>` mit `private value: T` |
| 4 | `classes` | `public/private/protected/readonly/static/override`, `implements`, `abstract class` mit abstrakter Methode, `x?: number`, `y!: number`, Index-Signatur, Methoden-Overloads |
| 5 | `assertions` | `as`, `as const`, `satisfies`, `x!.y`, `arr[0]!`, und `a < b && c > d` bleibt ein Vergleich |
| 6 | `imports` | `import type { Shape } from "./lib/shapes.ts"`, `import { type Shape as S2, area } from "./lib/shapes.ts"`, `area({ w: 2, h: 3 }) === 6` |
| 7 | `declare` | `declare const X: number;`, `declare function f(): void;`, Function-Overload-Signaturen, `this`-Parameter – nichts davon erzeugt Laufzeitcode |
| 8 | `js_intact` | Ternär mit `:`, Objekt-Literal `{ a: 1, b: { c: 2 } }`, `switch`/`case 1:`, Label `outer:`, Regex `/a:b/`, Template `` `${t ? "x: y" : "z"}` `` funktionieren unverändert |
| 9 | `positions` | Eine Funktion in einer **festen, im Test als Konstante notierten Zeile** wirft `new Error("p")`. `e.stack` enthält `selftest_ts.ts:<zeile>`. |
| 10 | `tt_ui` | `const w: tt_ui.Window = new tt_ui.Window("ts", 200, 120)`, Button mit Callback `(): void => {}`, `tt_ui.pump(0)`, `w.close()` |

### 11.5 `fpustress` (Owner shell_ui, unverändert)

- Aufruf `fpustress <s>` mit s ∈ 1..9, sonst Exit 2.
- Ablauf:
  1. MXCSR-RC = s mod 4 setzen.
  2. In **einem** `asm volatile`-Block die Register xmm0–xmm15 mit dem Muster `s·1000 + i + 0.5` laden.
  3. Eine Zählschleife von etwa 2 ms ohne Funktionsaufrufe laufen lassen.
  4. Alle 16 Register zurückschreiben und vergleichen.
  5. Schritte 2–4 wiederholen, bis 150 ms (Uptime) vergangen sind. Zusätzlich jedes Mal prüfen, ob MXCSR-RC noch stimmt.
- Ergebnis: Ausgabe `fpustress <s> ok` und Exit 0, sonst `fpustress <s> FAIL` und Exit 1.

### 11.6 Manuelle Checkliste (nach bestandenem `--test`)

**Offen aus M5a/M5b (vom Nutzer noch zu bestätigen):**
- [ ] Normal-Boot: Unlock-Dialog erscheint, `ttos` entsperrt.
- [ ] Alle 7 Dock-Apps öffnen und schließen sich. `Alt+Tab`, `Alt+F4`, `F2` und `Ctrl+Alt+T` funktionieren.
- [ ] TT-Term: `ls /bin`, `hello a b`, `sysinfo`. `writer` mit Popup Erlauben und Ablehnen. `spin` per Ctrl+C beenden. `paint` öffnen und schließen.
- [ ] TT-Monitor und TT-Sec funktionieren. SHA-256 von `abc` = `ba7816bf…15ad`.
- [ ] Spotlight: „term“ → Enter, „> ls“.
- [ ] Persistenz: Datei in `/home/documents` anlegen, neu starten, entsperren: Die Datei ist noch da.
- [ ] Stealth: `ttfs.img` ist nach der Sitzung bitgleich.
- [ ] Python-REPL, Run in TT-Code für `.py`, `ui_hello.py`, `rechner.py`, `uhr.py`, `uidemo`, Traceback bei `1/0`, `python` in TT-Monitor (Liste aus Rev 4).

**Neu in M5c:**
- [ ] TT-Term: `qjs` öffnet die REPL. `1+1` → `2`, `[1,2].map(x => x*2)` → `[ 2, 4 ]`, `function f() {` + Folgezeilen funktioniert. Ctrl+D beendet.
- [ ] TT-Code: `/home/projects/hallo.ts` mit `const n: number = 6*7; console.log("Hallo", n)` anlegen, **Run** → TT-Term zeigt `Hallo 42`.
- [ ] `qjs /share/js/examples/ui_hello.ts` und `ui_hello.js`: Fenster erscheint, Eingabe und Button aktualisieren das Label, Schließen beendet den Prozess.
- [ ] `rechner.ts` rechnet `12+30=` → `42`. `uhr.js` läuft sekundengenau. `async_demo.js` zeigt die erwartete Reihenfolge.
- [ ] Fehler im TS-Skript (`throw new Error("x")` in Zeile 5) zeigt im Stack `:5:`. Ein `enum` zeigt `TypeScript: enum wird nicht unterstuetzt (…:<z>:<s>)`.
- [ ] `python /share/python/examples/json_demo.py` gibt die sortierten Einträge aus.
- [ ] TT-Monitor zeigt `qjs` mit Speicherbedarf. „Beenden“ funktioniert. TT-Settings/Ueber zeigt die JavaScript-Zeile.

---

## 12. Ownership

### 12.1 FROZEN (nur der Architekt ändert)

| Datei | Umfang |
|---|---|
| `kernel/include/ttos/abi/{types,syscall,fs,proc,win,caps,kernel_rust}.h` | komplett (in M5c unverändert) |
| `kernel/proc/proc.hpp`, `kernel/mm/address_space.hpp`, `kernel/fs/initrd.hpp`, `kernel/fs/vfs.hpp` | komplett |
| `kernel/gui/wm.hpp`, `kernel/gui/ui.hpp`, `kernel/apps/registry.hpp`, `kernel/drivers/rtc.hpp` | komplett |
| `userspace/libttos/include/ttos.h` | komplett (in M5c unverändert) |
| `userspace/tt_ui/include/tt_ui.h` | komplett (in M5c unverändert) |
| **`userspace/runtimes/quickjs/port/qjs_port.h`** | **komplett, Inhalt §7.9.2 (neu; sched_abi legt ihn einmalig wörtlich an)** |
| **`userspace/runtimes/quickjs/port/ts_strip.h`** | **komplett, Inhalt §7.10.1 (neu; rust_drivers legt ihn einmalig wörtlich an)** |
| `kernel/drivers/keyboard.hpp` | nur `KeySpecial`, `KeyEvent` und öffentliche Methoden |
| `kernel/arch/x86_64/idt.hpp` | nur `InterruptFrame`, `IrqHandlerFn` und öffentliche `Idt`-Methoden |
| `scripts/build_micropython.py`, **`scripts/build_quickjs.py`** | nur die Signatur von `build_objects` (§2.6, §2.7) |
| `docs/**`, `PLAN.md`, diese Datei | komplett |

### 12.2 Schreibrechte pro Worker (exklusiv)

**kernel_core**
- `boot/**`, `Makefile`, `scripts/**` (außer `scripts/fetch_runtimes.py`, `scripts/build_micropython.py`, `scripts/build_quickjs.py`)
- `kernel/main.cpp`, `kernel/linker.ld`, `kernel/include/limine.h`, `kernel/rust_glue.cpp`, `kernel/cxxrt.cpp`
- `kernel/arch/x86_64/{boot.asm,gdt.hpp,gdt.cpp,io.hpp}`
- `kernel/mm/**` (außer `address_space.hpp`)
- `kernel/drivers/{serial,timer,keyboard,rtc,ata}.{hpp,cpp}` (FROZEN-Teile ausgenommen)
- `userspace/libttos/**` (außer `include/ttos.h`, `include/math.h` und `src/math/**`), inklusive der neuen `include/sys/time.h`, `include/malloc.h`, `include/fenv.h`

**sched_abi**
- `kernel/arch/x86_64/{idt.hpp,idt.cpp,interrupts.asm}`
- `kernel/proc/**` (außer `proc.hpp`), `kernel/syscall/**`, `kernel/fs/initrd.cpp`
- `userspace/runtimes/**` (außer `quickjs/port/mod_tt_ui.c` und `quickjs/port/ts_strip.{h,c}`), `userspace/runtimes/runtimes.lock`
- `scripts/fetch_runtimes.py`, `scripts/build_micropython.py`, **`scripts/build_quickjs.py`**

**rust_drivers**
- `rust_modules/**`, `kernel/fs/vfs.cpp`
- `userspace/libttos/include/math.h`, `userspace/libttos/src/math/**`, `userspace/apps/mathtest/**`
- **`userspace/runtimes/quickjs/port/ts_strip.h`, `userspace/runtimes/quickjs/port/ts_strip.c`, `userspace/share/js/tests/**`**

**wm**
- `kernel/gui/**` (außer `wm.hpp`, `ui.hpp`), `kernel/drivers/framebuffer.{hpp,cpp}`
- `userspace/tt_ui/**` (außer `include/tt_ui.h`), `userspace/apps/uidemo/**`
- **`userspace/runtimes/quickjs/port/mod_tt_ui.c`**

**shell_ui**
- `kernel/apps/**` (außer `registry.hpp`)
- `userspace/apps/**` (außer `mathtest/` und `uidemo/`), `userspace/share/**` (außer `share/js/tests/**`)

In M5c schreibt niemand in `userspace/tt_ai/`, `docs/`, `.agents/prompts/` oder `agent_pipeline.py`. Neue interne Header sind erlaubt, wenn sie im eigenen Bereich liegen und nur dort eingebunden werden. Kernel-Code außer `kernel/apps/**` wird in M5c **nicht** geändert (Ausnahme: Fehlerkorrekturen aus der Reparaturwelle).

### 12.3 Abhängigkeiten zur Link-Zeit

| Konsument | benötigt von |
|---|---|
| kernel_core (`main.cpp`) | sched_abi (`Initrd`, `proc::init/idle/boot_selftest`), rust_drivers (`Vfs::init`, `ttsb_init`), wm (`Compositor`, `Cursor`, `Framebuffer`) |
| kernel_core (`build_iso.py`) | sched_abi (`build_micropython.build_objects`, `build_quickjs.build_objects`), alle Userspace-Quellen |
| sched_abi | kernel_core (`as_*`, `Gdt`, `Timer`, `Pmm`, `Heap`, `Rtc::now`), rust_drivers (`ttsb_*`, `Vfs`), wm (`Wm::uwin_*`, `prompt_*`, `proc_exited`) |
| sched_abi (`python.elf`) | kernel_core (libttos, Standard-Header), rust_drivers (libm), wm (TT-UI) |
| sched_abi (`qjs.elf`) | kernel_core (libttos inklusive §10.5/§10.7), rust_drivers (libm, `ts_strip`), wm (TT-UI, `qjs_tt_ui_init`, `qjs_tt_ui_open_windows`) |
| wm (`mod_tt_ui.c`) | sched_abi (`qjs_port.h`-Funktionen, QuickJS-Upstream), wm (TT-UI) |
| rust_drivers | kernel_core (`ttos_k_log`, `ttos_k_uptime_ms`, `c_block_*`, libttos für `mathtest`), sched_abi (`Initrd`) |
| wm | shell_ui (`apps::*`), sched_abi (`proc::spawn/kill`), rust_drivers (`ttsb_cap_*`, `Vfs`), kernel_core (`Rtc`, `Keyboard`, `Timer`, libttos für TT-UI) |
| shell_ui | wm (`ui::*`, `Wm::*`, TT-UI), sched_abi (`proc::*`, Console, `python.elf`, `qjs.elf`), rust_drivers (`Vfs`, `ttsb_*`, `ttcrypto_sha256`, libm, `mathtest.elf`, Test-Korpus), kernel_core (libttos inklusive Datei-Streams, `Rtc`, `Keyboard`, `Pmm`, `Heap`, `Timer`) |

---

## 13. Arbeitspakete M5c

### 13.0 Definition of Done (für alle Pakete)

1. Alle Symbole der Checkliste sind implementiert, signaturgleich mit den FROZEN-Headern.
2. Selbstprüfung (§2.5) für **jede** geänderte oder neue Datei ist grün, ohne Warnungen aus `-Wall -Wextra` in eigenem Code (Upstream-Code ausgenommen, §2.2).
3. Keine Datei außerhalb der eigenen Ownership wurde verändert. Keine weak-Symbole, keine Platzhalter.
4. Die Marker und Pflichtzeilen aus §3.4 und §11.3, für die der Worker zuständig ist, werden exakt so geloggt.
5. Kein Regress gegenüber M5b (§0.4.8).
6. Abschlussbericht wie in §0.4.7.

M5a und M5b (Rev 4 §13.1–§13.5) sind abgeschlossen. Die dort gelisteten Symbole bestehen und behalten ihre Signaturen.

### 13.1 `kernel_core`: libc-Erweiterungen & Build

1. `userspace/libttos/`:
   - Datei-Streams nach §10.7 in `stdio.h` und `src/` (`stdin`, `fopen` & Co., `remove`, `rename`, `perror`), Ausgabefunktionen auch für Datei-Streams. `stdout`/`stderr` verhalten sich unverändert.
   - `errno.h`: alle Werte aus §10.5/§10.7. Interne Funktion für die Abbildung `TTOS_ERR_*` → `errno`, genutzt von allen libc-Funktionen mit Syscall.
   - `strerror` nach §10.5.
   - `time.h` (Erweiterungen), neue `sys/time.h`, `malloc.h`, `fenv.h` mit Implementierungen nach §10.5.
   - `exit` leert alle Streams (§10.7). Keine Allokation vor `main` (§10.3) – prüfen und, falls nötig, herstellen.
2. `scripts/build_iso.py`:
   - `bin/qjs.elf` über `build_quickjs.build_objects` (§2.7) plus `bin/qjs.manifest`, gelinkt nach §2.2. `RuntimeError` bricht den Build mit ihrer Meldung ab (Exit ≠ 0).
   - `share/js/**` in die Initrd (über die bestehende `share/**`-Regel). Nach dem Bau Anzahl der Initrd-Einträge ausgeben, > 256 → Build-Fehler.
   - Pflichtzeilen und Verbote nach §11.3, Test-Timeout 240 s.
   - Größe von `qjs.elf` ausgeben (Info).
   - Das `Makefile` delegiert weiterhin nur.
3. **Eigene Prüfung:** ein Testprogramm in `<TEMP>`, das Datei-Streams (`fopen` auf `/share/README.txt` ist nur in QEMU möglich, daher Kompilieren und Linken), `gmtime_r`/`timegm`-Rundläufe, `gettimeofday`, `fesetround` und `strerror` nutzt, mit §2.2 kompilieren und linken. Alle neuen Header zusätzlich einzeln mit §2.5 „Header“ (C11) prüfen. `python scripts/build_iso.py --build-dir <TEMP>/kc` erst nach der Welle.

**Symbole:**
- `stdin fopen fclose fread fgets fgetc getc getchar ungetc fseek ftell rewind feof ferror clearerr remove rename perror` und die Datei-Unterstützung in `fprintf vfprintf fputs fputc putc fwrite fflush`
- `strerror` (erweitert), `errno`-Konstanten
- `gmtime_r localtime_r gmtime localtime mktime timegm difftime clock_gettime gettimeofday`
- `malloc_usable_size`
- `fegetround fesetround feclearexcept fetestexcept`

### 13.2 `sched_abi`: QuickJS-Runtime, Vendoring, MicroPython `json`/`re`/`io`

1. **Vendoring:**
   - `scripts/fetch_runtimes.py` nach §2.6/§2.7 (`--only`, zwei Runtimes, erweiterte MicroPython-Whitelist, `.tar.xz`).
   - Ausführen: MicroPython offline nachextrahieren, QuickJS laden. Ergebnis einchecken (`micropython/upstream/extmod/…`, `micropython/upstream/lib/re1.5/…`, `quickjs/upstream/**`, `runtimes.lock`).
   - Ohne Netzwerk: CR in `cr_sched_abi.md`, alle übrigen Punkte trotzdem fertigstellen.
2. **MicroPython:** `mpconfigport.h` nach §7.7 (`json`, `re`, `io`), `port/file.c` mit Stream-Protokoll für Datei- und Std-Objekte, `open`-Registrierung ohne Duplikat, `build_micropython.py` (`extmod`-Quellen, `modio.c` nicht mehr ausgeschlossen, neue `RuntimeError`). Bestehende Python-Prüfungen 1–13 dürfen nicht regressieren.
3. **QuickJS:**
   - `scripts/build_quickjs.py` mit der FROZEN-Signatur (§2.7).
   - `port/qjs_port.h` **wörtlich** nach §7.9.2 – als Erstes anlegen, damit wm kompilieren kann.
   - `port/main.c`, `stack.S`, `alloc.c`, `loop.c`, `globals.c`, `loader.c`, `mod_ttos.c`, `compat/**` nach §7.9.
   - `quickjs/app.manifest` nach §7.9.1.
4. **Eigene Prüfung:**
   - `python scripts/build_micropython.py --build-dir <TEMP>/mp` und `python scripts/build_quickjs.py --build-dir <TEMP>/qjs` grün.
   - Testlink von `qjs.elf` und `python.elf` in `<TEMP>` mit den vorhandenen libttos-, libm- und TT-UI-Objekten. Fehlende fremde Symbole (z. B. `qjs_tt_ui_init`, `ts_strip`, neue libc-Funktionen) notiert der Bericht, Stubs gibt es nicht.

**Symbole:**
- `build_objects` (beide Skripte)
- `qjs_call_on_stack`, `qjs_report_exception`, `qjs_throw_oserror`, `qjs_run_jobs`, `qjs_next_timer_ms`, `qjs_run_due_timers`, `qjs_exit`
- `main` (QuickJS-Port), die `JSMallocFunctions` des Allokators, Modul-Loader und -Normalisierer, die Module `ttos` und die Globals aus §7.9.8, die `compat/pthread.h`-Funktionen
- MicroPython: Stream-Protokoll von `ttos_file_type` und der Std-Objekte

### 13.3 `rust_drivers`: TS-Stripper, Test-Korpus, libm

1. `userspace/runtimes/quickjs/port/ts_strip.h` **wörtlich** nach §7.10.1 (als Erstes anlegen), `ts_strip.c` nach §7.10.2–§7.10.5.
2. `userspace/share/js/tests/**` nach §7.10.6.
3. libm: neue Funktionen aus §10.6 (`nextafter fma llrint llround ilogb logb truncf roundf fmodf`), `mathtest` auf ≥ 75 Fälle erweitern.
4. Rust-Crate: **keine Änderung** (R12). `rustc`-Selbstprüfung als Regressionstest.
5. **Eigene Prüfung:**
   - `ts_strip.c` mit den Userspace-Flags **und** den QuickJS-Port-Flags kompilieren (beides warnungsfrei).
   - Ein Testprogramm in `<TEMP>` (nicht in der Initrd), das `ts_strip.c` mitlinkt und den Korpus als einkompilierte Strings prüft (Länge, Zeilenumbrüche, Vergleich ohne Leerraum, Fehlerfall `enum` mit Zeile 3). Ausführen ist nur in QEMU möglich: Kompilieren und Linken genügen für die Welle.
   - Jede libm-Datei kompilieren, `mathtest` in `<TEMP>` linken.

**Symbole:** `ts_strip`, die neuen libm-Funktionen, `main` in `mathtest`.

### 13.4 `wm`: JavaScript-Bindung `tt_ui`

1. `userspace/runtimes/quickjs/port/mod_tt_ui.c` nach §7.11: Klassen `Window`, `Widget`, `Canvas` mit Finalizer und `gc_mark`, Argument-Regeln (positionell + Optionsobjekt), Fehler als `ttos.OSError` (über `qjs_throw_oserror`), Event-Integration (`run`, `pump`), Konstanten, `color`.
2. `qjs_tt_ui_init` und `qjs_tt_ui_open_windows` nach §7.9.2.
3. TT-UI-C-Bibliothek: keine Pflichtänderung. Korrekturen nur ohne Änderung von `tt_ui.h`.
4. **Eigene Prüfung:** `mod_tt_ui.c` mit den QuickJS-Port-Flags kompilieren (braucht `quickjs/upstream/quickjs.h` und `qjs_port.h` von sched_abi, §0.4.9).

**Symbole:** `qjs_tt_ui_init`, `qjs_tt_ui_open_windows`.

### 13.5 `shell_ui`: Run, Shell, Selftest, Beispiele

1. TT-Code `[ > Run ]` nach §7.5 (gemeinsame Hilfsfunktion für `python`/`qjs`), TS-Schlüsselwörter in der Hervorhebung (§7.2), TT-Term-Regeln nach §7.2 und §7.3, TT-AI „starte qjs“, TT-Settings „Ueber“ um die JavaScript-Zeile ergänzen.
2. `userspace/apps/selftest/main.c`: Prüfungen 22–25 (§11.4). Die Prüfungen 1–21 bleiben unverändert.
3. `userspace/share/**` nach §7.4: `js/selftest.js`, `js/selftest_ts.ts`, `js/lib/*`, `js/examples/*`, `python/selftest.py` (Nr. 14–16), `python/examples/json_demo.py`, `README.txt`.
4. **Eigene Prüfung:** C++-Syntaxprüfung der Apps. User-C kompilieren. `selftest.py` und `json_demo.py` mit `python -m py_compile`. Die JS/TS-Dateien sind ASCII und enthalten keine Konstrukte aus §7.10.5 (Sichtprüfung). Die Zeilennummer in TS-Prüfung 9 nach dem letzten Edit kontrollieren.

**Symbole:** `main` in `selftest`, die geänderten `App`-Methoden von TT-Code, TT-Term, TT-AI und TT-Settings.

### 13.6 Integrationsreihenfolge

Alle Pakete laufen parallel. Die Schnittstellen sind über `qjs_port.h` (§7.9.2), `ts_strip.h` (§7.10.1), `tt_ui.h`, `ttos.h`, §10.5–§10.7 und die `build_objects`-Signaturen festgelegt. Innerhalb der Welle legen sched_abi und rust_drivers ihre FROZEN-Port-Header **zuerst** an, sched_abi vendort QuickJS **vor** der Port-Arbeit. Nach der Welle gilt §11.1. Bei Fehlern startet eine **Reparaturwelle** nur mit den betroffenen Ownern und dem Build- bzw. Serial-Log.

### 13.7 Folge-Meilensteine (Vorschau, **nicht** eingefroren, in M5c nicht implementieren)

| Meilenstein | Inhalt | Geplante Schnittstellen |
|---|---|---|
| **M6 Netz & Security** | E1000 (C++), Cargo-Workspace mit vendored `smoltcp`, `net_sec`-Firewall (Default-Deny eingehend, Prozessbindung), Kill-Switch, TT-Sec-Tabs Verbindungen/Scanner/Sniffer, Top-Bar-Widget, TT-AI-Host-Bridge über COM2. Lokales Mini-LLM (llama2.c) als Ring-3-Programm mit `fopen`/`fread` (§10.7). | `ttnet_*`, Section B `c_net_tx`, Socket-Syscalls **ab Nr. 29**, `TTOS_CAP_NET` wird ASK, Python-Modul `socket`, JS `ttos.net` |
| **M7 Release** | dauerhafte Berechtigungen (`/system/sandbox.db`), Tresor-Passwort, SMAP, ACPI-Shutdown mit Zero-Trace, UTF-8-Font, Built-in-Apps nach Ring 3, **Zwischenablage**, 60-FPS-Feinschliff, Release-ISO | Section B `ttos_k_unix_time`, `power.hpp`, **Syscall 28 `CLIPBOARD`** (+ `tt_ui.h`-Erweiterung Copy/Paste) |

---

## 14. Änderungen & Klarstellungen gegenüber Headern und Docs

| ID | Betrifft | Festlegung |
|---|---|---|
| A1–A10 | wie Rev 3 | gelten weiter (u. a. `int 0x80` statt SYSCALL, TTFS v2, `-M pc`, libttos-Owner kernel_core, Dock-Apps in Ring 0) |
| A11–A20 | wie Rev 4 | gelten weiter (u. a. Syscall 27 `TIME`, FPU in Ring 3, `tt_ui.h` FROZEN, Selftest-Baum, Timeout-Anhebung) |
| A21 | Auftrag M5c: „falls nötig CLIPBOARD-Syscall Nr. 28“ | **Nicht nötig** (§0.2). Nr. 28 bleibt reserviert und liefert `NOSYS`, Umsetzung M7. `syscall.h` bleibt unverändert. |
| A22 | Auftrag M5c: „falls nötig `fopen` in libttos“ | **Umgesetzt** als vollständige Datei-Streams mit Puffer-Modell (§10.7). |
| A23 | Rev 4 §7.5 (`.js/.ts` → Hinweis „folgt in M5c“) | ersetzt: Run startet `qjs` |
| A24 | Rev 4 §7.8 (Python ohne `re`/`json`) | aufgehoben: `json`, `re`, `io` aktiv (§7.7). `MICROPY_PY_IO` jetzt 1. |
| A25 | Rev 4 §2.6 Whitelist | erweitert um `extmod/modjson.c`, `extmod/modre.c`, `lib/re1.5/**` |
| A26 | Rev 4 §10.5 (`stdio.h`: „Kein `fopen`“, nur `stdout`/`stderr`) | ersetzt durch §10.5/§10.7 |
| A27 | Rev 4 §11.2 Timeout 150 s | jetzt 240 s |
| A28 | `docs/GUI_AND_APPS.md` (TT-UI für „Python oder TypeScript“) | umgesetzt: JS/TS-API §7.11 ist namensgleich zur Python-API (snake_case), keine camelCase-Aliase |
| A29 | `docs/ROADMAP.md` Phase 5 („MicroPython & QuickJS“) | mit M5c **abgeschlossen** (M5b + M5c) |
| A30 | `PLAN.md` §1 („direkter Run-Button für Python und JavaScript/TypeScript“) | umgesetzt. TypeScript = Typ-Stripping ohne Typprüfung (§7.10). |
| A31 | `PLAN.md` §4 (`userspace/runtimes/` „MicroPython & QuickJS“) | umgesetzt in `userspace/runtimes/{micropython,quickjs}/` mit gleicher Struktur (`upstream/`, `port/`, `app.manifest`) |
| A32 | §1 „Rust für Parser“ | gilt für den Kernel. Der TS-Stripper läuft in Ring 3 im Prozess des Nutzers und ist daher C11 (kein Sicherheitsgewinn durch Rust ohne Kernel-Grenze, kein Rust-Userspace-Toolchain-Pfad vorhanden). |
| A33 | §4.4 Nr. 14 `MMAP_ANON` | Klarstellung (keine Verhaltensänderung, im Code geprüft): aufsteigende Bump-Allokation ohne Lücken ist zugesichert, weil §7.9.5 darauf baut. |
| A34 | §10.3 | neu zugesichert: libttos alloziert vor `main` nichts |