# TTOS 1.0 – Architektur-Spezifikation (Interface-Vertrag)

**Revision 4 · Stand 2026-11-20 · Owner: System-Architekt · Gültig für Meilenstein M5b (Roadmap Phase 5, Runtimes & TT-UI)**

> Verbindlich für Orchestrator und alle Worker. Rangfolge bei Widersprüchen:
> (1) diese Spec → (2) FROZEN-Header (§12.1) → (3) `docs/*.md` → (4) `PLAN.md`.
> Rev 4 ersetzt Rev 3. Alle Verträge aus Rev 3 (M5a) gelten weiter, soweit Rev 4 sie nicht ausdrücklich ändert. Der M5a-Code ist der Ist-Stand und darf nicht regressieren.
> Die Abschnittsnummern §4.3, §4.4, §5.4, §5.6, §6, §6.4, §7, §7.6 und §10 werden von den FROZEN-Headern zitiert und bleiben stabil.
> Die `tasks.json` aus der M5a-Welle ist **veraltet**. Der Orchestrator ersetzt sie nach §0.3.

---

## 0. Lagebild & Auftrag

### 0.1 Ist-Stand (am 20.11.2026 im Repository geprüft)

| Bereich | Stand |
|---|---|
| M5a komplett: Limine v8 + Initrd-Modul, GDT/TSS, IDT inklusive Gate 0x80, Frame-Swap, präemptiver Scheduler (E1–E11), Ring 3 mit getrennten Adressräumen, 27 Syscalls, ELF-Loader, Consoles, Rust-Sandbox mit Popups, TTFS v2 (persistent, PBKDF2, Nonce mit Generation), VFS-Pfad-API, Window-Server mit `ui::App`, 7 modulare Dock-Apps, TT-Shell, libttos, 7 Ring-3-Programme | implementiert |
| `python scripts/build_iso.py --test` (normal) | **bestanden**: alle Marker, Selftest 1–15 ok, 10 = skip (TTFS gesperrt) |
| `python scripts/build_iso.py --test --stealth` | **bestanden**: alle Marker, Selftest 1–15 ok |
| CR-1 (`cr_rust_drivers.md`: ATA liest beim Boot nicht von der Disk) | **erledigt**: `Ata::ata_read_sectors` existiert, `Ata::init(false)` lädt alle 256 Blöcke vor |
| Manuelle Checkliste M5a (Rev 3 §11.5, jetzt §11.6) | vom Nutzer **noch nicht bestätigt** |
| Kernel-FPU | `arch_enable_sse` existiert in `boot.asm`, wird aber nicht aufgerufen. Ring 3 wird mit `-mno-sse` gebaut. Kein FPU-Kontext pro Task. |
| `userspace/runtimes`, `userspace/tt_ui`, `userspace/tt_ai` | leer (nur `.gitkeep`) |
| TT-Code `[ > Run ]` | `.ttsh` → TT-Term, `.py/.js/.ts` → Hinweis „folgt in M5b“ |
| Toolchain | wie Rev 3: `clang`/`clang++`/`ld.lld`/`llvm-ar`/`llvm-objcopy` (C:\Program Files\LLVM\bin), `rustc` nightly, QEMU, Python 3. Es fehlen `nasm`, `xorriso` und `make` (Ersatz: eingebauter Konverter, Python-ISO-Writer, direkter Aufruf). |

### 0.2 Ziel von M5b

Nach M5b sind Python-Skripte unter TTOS echte Ring-3-Programme:

- Ein Skript in TT-Code schreiben, **Run** drücken: Es läuft in TT-Term über `/bin/python.elf` (MicroPython).
- Mit dem Modul `tt_ui` kann ein Skript eigene Desktop-Fenster mit Buttons, Eingabefeldern, Text und Canvas öffnen (Beispiel aus `docs/GUI_AND_APPS.md` §2).
- Möglich wird das durch Gleitkomma in Ring 3 (FXSAVE-Kontext pro Task), eine erweiterte libc mit libm und die C-Bibliothek TT-UI, die auch C-Programme nutzen können.

Abnahme: §11.

**Nicht Teil von M5b** (siehe §13.7):
- QuickJS, JavaScript/TypeScript-Run, Python-Module `re`/`json`/`socket`
- Netzwerk, LLM, persistente Berechtigungen
- AVX/XSAVE, SMP, Threads in Ring 3

### 0.3 Regeln für den Orchestrator

1. Gib genau die 5 Schlüssel `kernel_core`, `sched_abi`, `rust_drivers`, `wm`, `shell_ui` aus. Jeder Schlüssel bekommt genau das Paket §13.1 bis §13.5.
2. Jeder Aufgabentext beginnt mit: *„Lies `.agents/state/architecture_spec.md` (Revision 4) vollständig, insbesondere §0.4, §12 und §13.0. Setze Paket §13.n vollständig um. Keine Rückfragen.“* Danach folgen die Kernpunkte des Pakets, die Ownership-Liste aus §12.2 und die Symbol-Checkliste.
3. Erfinde keine neuen Schnittstellen und verschiebe keine Dateien zwischen Workern.

### 0.4 Regeln für alle Worker (verbindlich)

1. Schreibe nur Dateien aus deiner eigenen Ownership (§12.2). FROZEN-Dateien (§12.1) bleiben unverändert. Brauchst du dort eine Änderung, notiere sie in `.agents/state/cr_<worker>.md` (eine Datei pro Worker).
2. Implementiere **jedes** Symbol, das dein Paket nennt (Checkliste in §13.n). Verboten sind `__attribute__((weak))`, Stubs für Symbole anderer Worker, leere Funktionsrümpfe und „TODO“-Platzhalter.
3. Keine vollständigen Builds nach `build/` während der Welle: Alle Worker teilen sich `build/`. Prüfe deinen Code mit der Selbstprüfung aus §2.5, Ausgaben gehen ins Temp-Verzeichnis. Link-Test und QEMU-Test laufen nach der Welle (§11).
4. C++ im Kernel: keine globalen Objekte mit Konstruktor, keine funktionslokalen `static` mit nichttrivialem Konstruktor, **kein x87/MMX/SSE** (E12), keine Exceptions, kein RTTI. Speicher kommt aus `new`, `kmalloc` oder dem PMM.
5. Texte, die der Kernel oder TT-UI rendert, sind reines **ASCII**. Umlaute werden umschrieben (ae/oe/ue/ss), weil der Font nur 0x20–0x7E kann. Code-Kommentare schreibst du auf Englisch.
6. Rückfragen gibt es nicht. Bei Unklarheit wählst du die konservativste Lösung, die zur Spec passt, und notierst sie in `cr_<worker>.md`.
7. Am Ende berichtest du: die geänderten Dateien, die Ausgabe der Selbstprüfung und deine offenen CRs.
8. **Kein Regress:** Bestehende M5a-Funktionen, -Marker und Selftest-Prüfungen 1–15 müssen unverändert funktionieren.

### 0.5 Hinweise zur Pipeline (für den Nutzer, nicht für Worker)

| ID | Befund | Empfehlung |
|---|---|---|
| P1 | `agent_pipeline.py` überschreibt diese Datei mit der End-Ausgabe des Architekten. Diese Datei **ist** diese End-Ausgabe. | – |
| P2 | Die `WORKERS[...]["dir"]`-Angaben sind grob und überschneiden sich. | Maßgeblich ist §12.2. |
| P3 | `worker_template.md` verweist auf „Header aus `include/`“. | Richtig sind `kernel/include/ttos/abi/`, `userspace/libttos/include/` und `userspace/tt_ui/include/`. |
| P4 | Die veraltete `tasks.json` wird nur ersetzt, wenn der Orchestrator durchläuft. | Bricht er ab, die Datei vor `--resume` löschen. |
| P5 | Die Pipeline baut und testet nichts. | Nach der Welle `python scripts/build_iso.py --test` und `--test --stealth` ausführen (§11). |
| P6 | `build/` und `*.iso` sind in Git eingecheckt. | In `.gitignore` aufnehmen (Entscheidung des Nutzers). |
| P7 | sched_abi braucht für `scripts/fetch_runtimes.py` **einmalig Internetzugang** (§2.6). Danach liegt der MicroPython-Quellcode im Repo. | Den Worker mit Netzwerk laufen lassen oder das Archiv vorher selbst nach `build/downloads/` legen. |

---

## 1. Systemüberblick & Schnittstellen-Matrix

```text
Ring 3   /bin/python.elf (MicroPython + Module ttos, time, tt_ui)    /bin/<prog>.elf (C11)
            │ C-Aufrufe                                                │
         userspace/tt_ui  (TT-UI, §7.6)   ───────────────────────────┤
         userspace/libttos (libc, libm, Syscall-Stubs, §10)  ─────────┘
            │  int 0x80  (§4.4, abi/syscall.h)                       Userspace-ABI (§10)
════════════╪══════════════════════════════════════════════════════════════════════════
Ring 0      ▼
         kernel/syscall   Dispatcher, User-Copy, FD-Tabelle, Prompt-Fluss    (sched_abi)
         kernel/proc      Scheduler, FPU-Kontext, Prozesse, ELF, Consoles    (sched_abi)
         kernel/gui       Window-Server, Canvas, Widgets, Popups             (wm)
         kernel/apps      7 Dock-Apps als ui::App, Spotlight-Launcher       (shell_ui)
         kernel/fs        Vfs-Pfad-API (vfs.cpp) · Initrd (initrd.cpp)     (rust_drivers · sched_abi)
            │  extern "C"  (§8, abi/kernel_rust.h, Section A)
         rust_modules     TTFS v2 · Sandbox-Guard · Crypto                  (rust_drivers)
            │  extern "C"  (Section B)
         kernel/mm, drivers   PMM/VMM/AddressSpace, Heap, ATA, PIT, KBD, RTC  (kernel_core)
         kernel/arch/x86_64   GDT/TSS, boot.asm (kernel_core) · IDT, ISR-Stubs (sched_abi)
════════════════════════════════════════════════════════════════════════════════════════
Boot     Limine v8 → kmain (§3)                                              (kernel_core)
```

| Grenze | Mechanismus | Vertrag | Dateien |
|---|---|---|---|
| Limine → Kernel | Limine-Requests, `limine.conf` | §3 | `main.cpp`, `kernel/include/limine.h`, `boot/limine.conf` |
| ASM ↔ C++ | `extern "C"`, `InterruptFrame` | §4.1, §4.2 | `interrupts.asm`, `boot.asm`, `idt.*`, `gdt.*` |
| Kernel ↔ Ring 3 | `int 0x80`, C11-ABI-Header, FPU-Startzustand | §4.4, §4.5, §10 | `abi/{types,syscall,fs,proc,win,caps}.h`, `ttos.h` |
| C++ ↔ Rust | `extern "C"`, Daten als (ptr, len), Fehlercodes `TTOS_ERR_*` | §8 | `abi/kernel_rust.h`, `rust_modules/abi.rs` |
| C++ ↔ C++ (zwischen Workern) | FROZEN-C++-Header | §4.3, §5–§7 | `proc.hpp`, `address_space.hpp`, `initrd.hpp`, `vfs.hpp`, `wm.hpp`, `ui.hpp`, `registry.hpp`, `rtc.hpp`, `keyboard.hpp` |
| Ring-3-Programm ↔ TT-UI | C11-API | §7.6 | `userspace/tt_ui/include/tt_ui.h` |
| Ring-3-Programm ↔ libc/libm | Standard-C-Header | §10.5, §10.6 | `userspace/libttos/include/*.h` |
| Python-Skript ↔ System | MicroPython-Module `ttos`, `time`, `tt_ui`, `open()` | §7.7 | `userspace/runtimes/micropython/port/` |
| Build ↔ Userspace/Runtime | Verzeichnis-Konvention, Python-Funktion `build_objects` | §2.4, §2.6 | `scripts/build_iso.py`, `scripts/build_micropython.py` |

**Welche Sprache wofür:**
- Assembly nur für Einsprungpunkte, Register-/Stack-Tausch und `setjmp`/`longjmp`.
- C++ für Kernel-Kern, Treiber, GUI und Built-in-Apps.
- **Rust für alles im Kernel, was nicht vertrauenswürdige Bytes parst oder verschlüsselt.**
- C11 für Ring-3-Programme, libttos, libm und TT-UI.
- Python für Nutzer-Skripte und -Apps.

---

## 2. Build- & Toolchain-Vertrag

### 2.1 Kanonischer Build

`python scripts/build_iso.py` ist der **einzige** kanonische Build, unter Windows wie unter Linux. Das `Makefile` delegiert nur.

| Aufruf | Wirkung |
|---|---|
| `python scripts/build_iso.py` | baut Kernel, Rust, libttos (mit libm), TT-UI, alle Programme, `python.elf`, `initrd.tar` und `ttos-1.0.iso` |
| `… --run [--stealth]` | Build, dann QEMU interaktiv (§11.2) |
| `… --test [--stealth]` | Build, dann `build/ttos-test.iso`, dann QEMU headless, dann Marker-Prüfung (§11.3). Exit-Code 0 = bestanden. |
| `… --build-dir <pfad>` | alle Zwischen- und Ausgabedateien landen in `<pfad>` statt in `build/` |

Ausgaben wie in Rev 3: `build/ttos.elf`, `build/libttos_rust.a`, `build/user/<prog>.elf` (neu: `python.elf`), `build/initrd.tar`, `build/ttfs.img` (wird nie überschrieben) und `ttos-1.0.iso`. Mit `--test` zusätzlich `build/ttos-test.iso`, `build/ttfs-test.img` (frisch genullt) und `build/serial-test.log`.

### 2.2 Flags

- **Kernel C++:** unverändert, inklusive `-mno-80387 -mno-mmx -mno-sse -mno-sse2 -mno-red-zone -mcmodel=kernel -fno-threadsafe-statics -fcheck-new`.
- **Rust:** unverändert (ein Crate `rust_modules/lib.rs`, `staticlib`, `panic=abort`, `code-model=kernel`, `-sse,-sse2`, kein Cargo, keine externen Crates).
- **Userspace C (C11), geändert in M5b:**
  - Compiler: `--target=x86_64-unknown-none-elf -std=c11 -O2 -g -Wall -Wextra -ffreestanding -fno-stack-protector -fno-pic -fno-pie -mcmodel=small -ffunction-sections -fdata-sections -Ikernel/include -Iuserspace/libttos/include -Iuserspace/tt_ui/include`
  - Die Flags `-mno-80387 -mno-mmx -mno-sse -mno-sse2` **entfallen**. Ziel ist die x86-64-Baseline (SSE2, kein AVX). `-mavx*` und `-march=` sind verboten.
  - `.S`-Dateien übersetzt `clang` mit dem integrierten Assembler.
- **MicroPython (nur für Upstream- und Port-Quellen):** die Userspace-Flags mit diesen Abweichungen:
  - `-std=gnu11` statt `-std=c11`
  - zusätzlich `-Iuserspace/runtimes/micropython/port -Iuserspace/runtimes/micropython/upstream -I<build>/user_obj/micropython`
  - Für Upstream-Dateien dürfen Warnungen per `-Wno-…` abgeschaltet werden, für Port-Dateien nicht.
- **Userspace-Link (geändert):**
  ```text
  ld.lld -m elf_x86_64 -nostdlib -static -z max-page-size=0x1000 --gc-sections -T userspace/libttos/user.ld -e _start \
         <Programm-Objekte> <TT-UI-Objekte> <libm-Objekte> <libttos-Objekte> -o build/user/<name>.elf
  ```
  Alle Bibliotheken werden als Objektliste gelinkt (kein Archiv). Unbenutzte Sektionen entfernt `--gc-sections`.
  - TT-UI-Objekte: `userspace/tt_ui/src/*.c`
  - libm-Objekte: `userspace/libttos/src/math/*.c`
  - libttos-Objekte: `userspace/libttos/src/*.c` und `*.S`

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
| `userspace/share/**` | `share/**` (neu: `share/python/**`) |

Format von `initrd.tar`: POSIX-**ustar**, wie in Rev 3 (Pfade ohne führenden `/`, Verzeichnisse mit Typ `5`, `mtime=0`, sortiert). Insgesamt höchstens 256 Einträge (Grenze der Initrd).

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
Link   : ld.lld wie §2.2 mit Objekten in <TEMP> (nur für eigene Testprogramme, nie nach build/)
```

### 2.6 Runtime-Vendoring & Build-Schnittstelle MicroPython (Owner sched_abi)

**Version:** MicroPython **v1.24.1**. Sie ist fest gepinnt, ein Wechsel geht nur über eine Spec-Revision.

**`scripts/fetch_runtimes.py`:** Dieses Skript ist der einzige Schritt mit Netzwerkzugriff. Es läuft nur manuell, nie im Build.
1. Download von `https://github.com/micropython/micropython/archive/refs/tags/v1.24.1.tar.gz` nach `build/downloads/`. Liegt die Datei dort schon, wird nicht erneut geladen.
2. SHA-256 prüfen gegen `userspace/runtimes/runtimes.lock` (Format: `micropython 1.24.1 sha256=<hex>`). Fehlt die Zeile, wird sie geschrieben, mit der Meldung `TOFU: hash recorded`. Weicht der Hash ab, folgt ein Abbruch mit Exit-Code 1.
3. Nach `userspace/runtimes/micropython/upstream/` extrahiert werden **nur** `py/**`, `shared/runtime/gchelper*`, `LICENSE` und `README.md`. Das Ziel wird vorher geleert.
4. Danach `userspace/runtimes/micropython/upstream/VERSION` schreiben, Inhalt `1.24.1`.

Der extrahierte Baum **wird ins Repository eingecheckt**. Der Build läuft offline. Upstream-Dateien werden nie verändert, Anpassungen gehören nach `port/`.

**`scripts/build_micropython.py`:** Python-Schnittstelle (FROZEN-Signatur), aufgerufen von `build_iso.py`.

```python
def build_objects(build_dir: Path, clang: str, user_cflags: list[str]) -> list[Path]:
    """Generate MicroPython headers and compile upstream py/ + port/ sources.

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
- Quellen: Alle `upstream/py/*.c` dürfen kompiliert werden, nicht benötigte werden in einer expliziten Ausschlussliste in `build_micropython.py` geführt. Dazu kommen alle `port/*.c` und `port/*.S` sowie der benötigte `shared/runtime/gchelper*`.
- `build_iso.py` (kernel_core) linkt `bin/python.elf` aus diesen Objekten plus TT-UI-, libm- und libttos-Objekten (§2.2) und legt `userspace/runtimes/micropython/app.manifest` als `bin/python.manifest` ab.

---

## 3. Boot-Vertrag

### 3.1 Limine-Requests (unverändert)

Base Revision 2, Protokoll v8, `kernel/include/limine.h` = offizieller v8-Header. Requests: Framebuffer, Memmap, Kernel-File/Cmdline, HHDM, Bootloader-Info, Module (Revision 0). Als Initrd gilt das erste Modul, dessen `path` auf `initrd.tar` endet. Fehlt es: `TTOS_INITRD_MISSING`, der Kernel läuft ohne `/bin` und `/share` weiter.

### 3.2 `boot/limine.conf` (unverändert)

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

### 3.3 Kernel-Cmdline (unverändert)

| Token | Bedeutung |
|---|---|
| `mode=normal` / `mode=stealth` | Boot-Modus. Fehlt das Token, gilt `normal`. |
| `selftest=1` | startet `/bin/selftest.elf` |

Unbekannte Tokens werden ignoriert.

### 3.4 Boot-Reihenfolge in `kmain` (normativ, Änderungen in **fett**)

| # | Schritt | Marker (Serial, Teilstring) |
|---|---|---|
| 1 | `Serial::init`, Prüfung der Limine-Revision, Cmdline parsen | – |
| 2 | `Gdt::init`, `Idt::init` (inklusive Gate 0x80) | – |
| 3 | `Pmm::init`, `Vmm::init` (SMEP, falls verfügbar), `Heap::init` + Prüfung, **danach `arch_enable_sse()`** | – |
| 4 | `Rtc::init` (ein Fehlschlag ist nur eine Warnung) | – |
| 5 | `Initrd::init(module)` | `TTOS_INITRD_OK files=<n>` |
| 6 | `Ata::init(stealth)`, danach `Vfs::init(stealth)`. Bei `false` nur eine Warnung. | `TTOS_TTFS_OK mode=<normal\|stealth> disk=<0\|1> unlocked=<0\|1>` |
| 7 | `ttsb_init()` | `TTOS_SANDBOX_OK` |
| 8 | `Framebuffer::init`, `Timer::init`, `Keyboard::init`, `Cursor::init` | – |
| 9 | `proc::init()`: **erzeugt zuerst das FPU-Template (E12)**, dann den Rest | **`TTOS_FPU_OK mode=fxsave`**, danach `TTOS_SCHED_OK` (beide loggt proc) |
| 10 | `Compositor::init(stealth, heap_ok)` | `TTOS_WM_OK windows=16 apps=7` |
| 11 | `Idt::enable_interrupts()` | `TTOS_BOOT_OK` |
| 12 | wenn `selftest=1`: `proc::boot_selftest()` | `TTOS_PROC_SPAWN pid=1 name=selftest`, danach `TTOS_USER_OK` |
| 13 | Hauptschleife (§3.5) | – |

### 3.5 Hauptschleife von pid 0 (unverändert)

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

### 4.2 IDT & ISR-Stub-Vertrag (Owner sched_abi)

**`ttos::arch::InterruptFrame`** (FROZEN, `idt.hpp`), 176 Bytes:

| Offset | Felder (je 8 Byte) |
|---|---|
| 0x00 | r15, r14, r13, r12, r11, r10, r9, r8 |
| 0x40 | rbp, rdi, rsi, rdx, rcx, rbx, rax |
| 0x78 | vector, error_code |
| 0x88 | rip, cs, rflags, rsp, ss |

**Ablauf im Stub (unverändert):**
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
   - Aus Ring 3: Der Prozess wird beendet, Exit-Code nach §10.4. **Neu in M5b:** Vektor 16 (#MF) und 19 (#XM) → −8. Log: `TTOS_PROC_FAULT pid=<n> vec=<v> rip=0x<hex> addr=0x<cr2>`. Danach Scheduler.
   - Aus Ring 0: `TTOS_PANIC vec=<v> rip=…`, Registerdump, `arch_halt`. Das gilt auch für Vektor 7 (#NM), der nie auftreten darf (E12).
2. **IRQ:** Spurious-Prüfung, Handler, EOI, Scheduler-Hook.
3. **0x80:** Syscall-Dispatcher, dann Scheduler-Hook.

**ASM-Exporte:**
- In `interrupts.asm` (sched_abi): `gdt_load`, `tss_load`, `idt_load`, `isr_stub_table[48]`, `isr_stub_128`.
- In `boot.asm` (kernel_core): `arch_halt`, `arch_pause`, `arch_enable_sse`.
  - `arch_enable_sse` löscht CR0.EM, setzt CR0.MP und setzt CR4.OSFXSR und CR4.OSXMMEXCPT.
  - **Ab M5b ruft `kmain` die Funktion genau einmal in Schritt 3 auf.**
  - CR0.TS wird nie gesetzt.

**IRQ-Handler:** IF=0, kurz, nur eigene Ringpuffer und Zähler. Sie rufen nie `proc`, `Wm`, `Vfs`, Rust, `kmalloc` oder `new` auf.

### 4.3 Ausführungsmodell (normativ, zitiert von `proc.hpp` und `kernel_rust.h`)

- **E1 Hardware:** Eine CPU, 8259-PIC, PIT mit 1 kHz. Kein SMP, kein APIC.
- **E2 pid 0:** Der Boot-Kontext umfasst `kmain`-Schleife, Compositor, Built-in-Apps und alle Aufrufe von `Vfs` und Rust aus der GUI. pid 0 läuft in Ring 0 auf dem Limine-Stack, mit dem Kernel-PML4.
- **E3 User-Tasks:** eigener Adressraum (§5.1), 16-KiB-Kernel-Stack (4 PMM-Seiten, HHDM), genau ein Thread pro Prozess, **dazu eine FPU-Seite (E12)**.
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
- **E7 Blockieren = Neustart:** Wie in Rev 3.
  - `frame->rip -= 2`, `rax` bleibt gleich der Syscall-Nummer.
  - Der Task wird BLOCKED mit `retry_at = now + min(10 ms, Restzeit)`.
  - Neustart-Kontext `{nr, rip, start_ms, deadline_ms, prompt_id, prompt_cap}`. Passen `nr` oder `rip` beim Wiedereintritt nicht mehr, wird er verworfen.
  - Timeouts zählen ab dem ersten Eintritt.
- **E8 Abbau beim Ende eines Prozesses** (EXIT, KILL, FAULT), in genau dieser Reihenfolge:
  1. Der Task wird ZOMBIE und kommt aus der Run-Queue.
  2. Ist er der aktuelle Task: `as_activate(nullptr)`.
  3. **Ist er FPU-Owner: `fpu_owner = nullptr`, ohne zu speichern (E12).**
  4. FDs schließen (bei EXIT werden Puffer zurückgeschrieben, bei KILL/FAULT verworfen).
  5. `as_destroy(as)`
  6. `Wm::proc_exited(pid)`
  7. `ttsb_proc_unregister(pid)`
  8. `console_release`
  9. Kinder an pid 0 umhängen.
  10. `TTOS_PROC_EXIT pid=<n> code=<c>`

  Kernel-Stack und **FPU-Seite** gibt erst das Abräumen frei (beide werden genullt). Abgeräumt wird über `WAIT`, `poll_exit` oder automatisch nach 60 s bei Elternprozess pid 0.
- **E9 CR3/TSS/FPU:**
  - Vor dem Wechsel zu einem User-Task: `as_activate(task->as)`, `Gdt::set_kernel_stack(task->kstack_top)` und der **FPU-Wechsel nach E12**.
  - Vor dem Wechsel zu pid 0: `as_activate(nullptr)`. Die FPU wird dabei nicht angefasst.
- **E10 IRQ-Kontext:** IRQ-Handler gelten als nebenläufig. Geteilte Daten sind ausschließlich SPSC-Ringpuffer oder monotone Zähler.
- **E11 Dauer von Syscalls:** keine unbeschränkten Schleifen. Die längste Operation ist eine TTFS-Datei mit 48 KiB.
- **E12 FPU/SSE-Kontext (neu in M5b, Owner sched_abi):**
  1. **Kernel ist FPU-frei:** Kernel-C++, Rust und Kernel-Assembly führen **nie** x87-, MMX- oder SSE-Befehle aus. Erlaubte Ausnahmen sind nur `fninit`, `ldmxcsr`, `fxsave64` und `fxrstor64` in `kernel/proc/` (Template und Wechsel) sowie `arch_enable_sse`. Daraus folgt: Der FPU-Zustand eines User-Tasks bleibt in den Registern, während Syscalls, IRQs und pid 0 laufen.
  2. **FPU-Bereich:** Jeder User-Task besitzt eine eigene PMM-Seite (Zugriff über HHDM). Deren erste 512 Byte sind der FXSAVE-Bereich (64-Byte-aligned). Beim Spawn wird der Bereich aus dem Template kopiert. Schlägt die Allokation fehl, liefert `spawn` `NOMEM`.
  3. **Template:** `proc::init()` erzeugt das Template einmal mit `fninit`, `ldmxcsr 0x1F80` und `fxsave64 template`, danach folgt der Log `TTOS_FPU_OK mode=fxsave`. Das ergibt FCW 0x037F, MXCSR 0x1F80 (alle Exceptions maskiert, Round-to-Nearest) und alle x87/XMM-Register gleich 0.
  4. **Owner-Wechsel:** Es gibt eine globale Variable `fpu_owner` (Task* oder `nullptr`). Beim Wechsel im Scheduler zu einem User-Task T mit `T ≠ fpu_owner`:
     - ist `fpu_owner` ein lebender User-Task: `fxsave64 [fpu_owner->fpu_area]`
     - danach `fxrstor64 [T->fpu_area]` und `fpu_owner = T`

     Beim Wechsel zu pid 0 passiert nichts.
  5. **Isolation:** Ein Task sieht nie den FPU-Zustand eines anderen Tasks. Neue Tasks starten mit dem Template, und vor jedem Lauf von T ist dessen eigener Bereich geladen.
  6. **Exceptions:** #MF und #XM aus Ring 3 → Exit-Code −8 (§10.4). #NM tritt nie auf (CR0.TS bleibt 0). Kommt er doch, folgt aus Ring 0 eine Panic und aus Ring 3 ein Fault mit −11.

### 4.4 Syscall-ABI (Grenze Kernel ↔ Ring 3, `abi/syscall.h` FROZEN)

**Konvention:**
- Aufruf über `int 0x80`.
- `rax` = Nummer, Argumente in `rdi, rsi, rdx, r10, r8, r9`.
- Rückgabe in `rax`: ≥ 0 bei Erfolg, `TTOS_ERR_*` bei Fehler.
- Alle anderen Register bleiben erhalten, **inklusive x87/SSE-Zustand**.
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
| 14 | `MMAP_ANON(len)` | – | – | auf 4 KiB aufgerundet, RW+NX, genullt, insgesamt ≤ `USER_MMAP_LIMIT` (256 MiB), sonst `NOMEM` → User-VA |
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
| **27** | **`TIME()`** | – | – | **neu:** Sekunden seit 1970-01-01 00:00:00, gerechnet aus `Rtc::now()` (lokale Zeit, keine Zeitzone, Schaltjahre nach Gregor). Liefert `Rtc::now` false → `IO`. |
| ≥ 28 | – | – | – | `NOSYS` |

¹ Bei `OPEN` gilt `write`, sobald `flags` eines von `WRITE`, `CREATE`, `TRUNC` oder `APPEND` enthält.

**FD-Regeln (unverändert):** `TTOS_FD_MAX` = 16. 0–2 sind Console bzw. Serial. Jeder FD ≥ 3 hat einen eigenen Puffer (≤ `FILE_MAX`, `kmalloc`), Offset, Flags, Dirty-Bit und normalisierten Pfad. Beim Freigeben wird der Puffer genullt.

### 4.5 Grenze Kernel ↔ User: Speicherzugriffe (unverändert)

1. Jeder User-Zeiger wird **vor** dem Zugriff mit `as_is_user_range(as_current(), ptr, len, write)` geprüft, sonst `FAULT`. Bei `len == 0` ist jeder Zeiger erlaubt.
2. Eingaben werden genau einmal in Kernel-Puffer kopiert (Schutz gegen TOCTOU).
3. Strings kommen als (ptr, len): `len > TTOS_PATH_MAX-1` → `NAMETOOLONG`, eingebettetes NUL → `INVAL`.
4. Ausgabe-Structs werden erst nach Erfolg geschrieben, vollständig und mit genulltem Padding.
5. Kernel-Stack-Budget pro Syscall: ≤ 2 KiB lokal.

---

## 5. Speicher, Initrd, VFS, TTFS, Treiber (unverändert gegenüber Rev 3)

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

Format und Semantik bleiben wie in Rev 3:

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

- **`Rtc::now`:** konsistent gelesen (Update-in-Progress, BCD und 12h werden behandelt). QEMU läuft mit `-rtc base=localtime`. Ab M5b ist `Rtc::now` auch die Quelle für Syscall 27.
- **Timer:** unverändert.
- **ATA:** PIO auf dem Primary Master. `Ata::init(false)` lädt das Image in die RAM-Kopie (CR-1). Schreiben spiegelt auf die Disk, außer im Stealth-Modus. Kanonisch ist `-M pc`.

---

## 6. Window-Server & TT-UI (Kernel-Toolkit, Owner wm, unverändert gegenüber Rev 3)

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

`app_for_path` liefert den ersten Treffer. Eine `.py`-Datei öffnet sich also in TT-Code und wird dort mit Run ausgeführt.

### 7.2 Built-in-Apps (Ring 0)

Der Umfang aus Rev 3 bleibt erhalten:
- **TT-Term:** Shell, Scrollback, Verlauf, Tab-Vervollständigung, Console-Prozesse, Ctrl+C/D/L
- **TT-Code:** Editor, Hervorhebung, `Ctrl+S`/`Ctrl+N`, Pfadleiste, Rückfrage vor dem Schließen
- **TT-Files:** Seitenleiste, Liste, Dateioperationen, Unlock-Hinweis
- **TT-Sec:** Sandbox, Hash, Hex, Firewall-Platzhalter
- **TT-AI:** Offline-Regelmodus
- **TT-Monitor:** Prozesse, CPU, RAM, Fenster, Beenden
- **TT-Settings:** Darstellung, Tastatur, TTFS, Ueber

**Änderungen in M5b (shell_ui):**

| App | Änderung |
|---|---|
| **TT-Code** | `[ > Run ]` nach §7.5. Die Hinweistexte „folgt in M5b“ und „Ausfuehren nur fuer .ttsh in M5a“ entfallen. |
| **TT-Term** | `on_open_path`: `*.py` → `python <pfad>`. Implizites Ausführen von `.py` nach §7.3. `help` nennt `python`. |
| **TT-AI** | Die Regel „starte <prog>“ funktioniert auch mit `python`. Das Banner bleibt („LLM folgt in Phase 6“). |
| **TT-Settings/Ueber** | zusätzlich eine Zeile `Python: MicroPython 1.24.1` |

### 7.3 TT-Shell (in TT-Term)

Die eingebauten Befehle aus Rev 3 bleiben unverändert: `help clear echo history pwd cd ls mkdir rm mv cp touch cat stat ps kill run open theme sysinfo date lock sha256 caps exit`.

**Ausführungsregeln (Reihenfolge):**
1. eingebauter Befehl
2. Erstes Wort endet auf `.py` (ohne Groß-/Kleinschreibung) und die Datei existiert relativ zu cwd: Start von `/bin/python.elf <normalisierter Pfad> <restliche Argumente>`. **Neu in M5b.**
3. Es existiert `/bin/<wort>.elf`: Start mit den Argumenten.
4. sonst die Meldung `Unbekannter Befehl: <wort>`

Weitere Regeln:
- `.ttsh`-Skripte werden Zeile für Zeile ausgeführt, `#` leitet einen Kommentar ein.
- cwd gilt pro Terminal und startet bei `/home`.
- Prompt: `ttos:<cwd>$ `.
- Argumente werden an Leerzeichen getrennt, es gibt keine Quotes (Grenze von `SPAWN`).

### 7.4 Ring-3-Programme in `/bin`

| Programm | Owner | Manifest-Caps | Verhalten |
|---|---|---|---|
| `selftest` | shell_ui | console gui fs_read fs_write proc sysinfo | automatischer Systemtest §11.4 (Prüfungen 1–21) |
| `hello`, `sysinfo`, `spin`, `crash`, `writer`, `paint` | shell_ui | wie Rev 3 | unverändert |
| `fpustress` | shell_ui | console | **neu**, FPU-Isolationstest (§11.5) |
| `mathtest` | rust_drivers | console | **neu**, libm-Referenztest (§10.6). Exit 0 oder die Nummer des ersten fehlgeschlagenen Falls. |
| `uidemo` | wm | gui | **neu**, zeigt alle TT-UI-Widgets: Label, Button-Zähler, Input mit Echo in die Textbox, Checkbox blendet den Canvas ein/aus, Progress per Timer (alle 100 ms), Canvas zum Malen. Exit beim Schließen. |
| `python` | sched_abi | console gui fs_read fs_write sysinfo | **neu**, MicroPython (§7.7) |

**`userspace/share/` (shell_ui):**
- `README.txt` (um Python ergänzt)
- `examples/hello.ttsh`
- `python/selftest.py` (§11.4 Nr. 21)
- `python/lib/mathutil.py`: `add(a,b)`, `mean(seq)`, `clamp(x,lo,hi)`
- `python/examples/hallo.py` (Konsole: Name per `input()` einlesen, Begrüßung ausgeben)
- `python/examples/ui_hello.py` (das Beispiel aus `docs/GUI_AND_APPS.md` §2, Texte in ASCII)
- `python/examples/rechner.py` (Taschenrechner mit Buttons 0–9, + − × ÷, =, C und Anzeige-Label)
- `python/examples/uhr.py` (Canvas-Analoguhr, Timer 1 s, Zeit aus `time.localtime()`)

Alle Dateien sind ASCII.

### 7.5 Run-Integration (Owner shell_ui)

| Datei in TT-Code | Wirkung von `[ > Run ]` |
|---|---|
| `.ttsh` | wie Rev 3: ausführen in TT-Term |
| `.py` | 1. Ungespeicherte Änderungen werden gespeichert (`Vfs::write_all`). Bei Fehler: `notify(ERROR, Vfs::strerror(rc))`, Abbruch. 2. Enthält der Pfad ein Leerzeichen: `notify(ERROR, "Pfad mit Leerzeichen wird nicht unterstuetzt")`, Abbruch. 3. `enqueue_term_command("python <pfad>")` und `Wm::launch("term")`. |
| `.js`, `.ts` | `notify(WARN, "JavaScript-Runtime folgt in M5c")` |
| sonst | `notify(INFO, "Ausfuehren nur fuer .ttsh und .py")` |

Neue Dateien ohne Pfad müssen zuerst gespeichert werden. In diesem Fall öffnet sich die Pfadleiste wie bei `Ctrl+S`.

**Hinweis für Nutzer:** `python` braucht für Dateizugriffe `fs_read`/`fs_write`. Beim ersten Zugriff pro Lauf erscheint ein Popup, weil Berechtigungen erst ab M7 dauerhaft gespeichert werden.

### 7.6 TT-UI – Widget-Bibliothek für Ring 3 (`userspace/tt_ui/include/tt_ui.h` FROZEN, Implementierung wm)

**Zweck:** eine deklarative, leichtgewichtige Widget-API für C-Programme. Das Python-Modul `tt_ui` (§7.7) und später QuickJS (M5c) nutzen sie ebenfalls. Der Header ist die vollständige Signaturliste. Hier steht das Verhalten.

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
| `upstream/` | MicroPython v1.24.1, unverändert (§2.6) |
| `port/mpconfigport.h` | Konfiguration (siehe unten) |
| `port/mphalport.h`, `port/mphalport.c` | HAL: `mp_hal_stdout_tx_strn` → `ttos_write(1)`, `mp_hal_ticks_ms` → `ttos_uptime_ms`, `mp_hal_delay_ms` → `ttos_sleep_ms` |
| `port/main.c` | `main(argc, argv)`: GC-Heap, Skript- und REPL-Modus, Exit-Codes |
| `port/gccollect.c` | `gc_collect` über `gchelper` und Stack-Scan |
| `port/file.c` | `open()` und Datei-Objekt, Import-Reader, `mp_import_stat` |
| `port/modttos.c`, `port/modtime.c`, `port/modtt_ui.c` | die eingebauten Module (siehe unten) |
| `port/qstrdefsport.h` | Port-Qstrs |
| `app.manifest` | `name=python`, `caps=console,gui,fs_read,fs_write,sysinfo`, `description=MicroPython 1.24.1` |

**Konfiguration (Pflicht):**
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
  - `MICROPY_PY_THREAD=0`, `MICROPY_PY_IO=0` (`open` stellt der Port, siehe unten)
- `sys.platform == "ttos"`.
- GC-Heap: 4 MiB per `ttos_mmap_anon`. Schlägt das fehl, gibt es eine Meldung auf fd 2 und Exit 3.

**Aufruf & Exit-Codes:**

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
| `sys` | `argv`, `path`, `exit`, `platform`, `version`, `implementation`, `stdout.write`, `stderr.write` |
| `math` | Standard von MicroPython (nutzt libm, §10.6) |
| `gc`, `micropython` | Standard |
| `time` | `time()` → int aus `ttos_time()` (bei Fehler `OSError`), `ticks_ms()`, `ticks_diff(a,b)`, `sleep(s)` (float erlaubt), `sleep_ms(ms)`, `localtime([secs])` → `(year, month, mday, hour, minute, second, weekday 0=Mo, yearday)` |
| `ttos` | `getpid()`, `uptime_ms()`, `log(msg)`, `sysinfo()` → dict (`uptime_ms mem_total mem_used heap_total heap_used proc_count cpu_load_permille screen_w screen_h stealth ttfs_unlocked theme_dark version`), `procs()` → Liste von dicts (`pid parent state name cpu_ticks mem_bytes`), `listdir(path="/home")` → Liste von Namen (vollständig über READDIR-Schleife), `stat(path)` → dict (`size type("file"\|"dir") read_only`), `mkdir(path)`, `remove(path)`, `rename(a, b)`, `cap_request(keyword)` → bool |
| `tt_ui` | siehe unten |

Fehler aus Syscalls werden zu `OSError(code, ttos_strerror(code))`.

**Python-API `tt_ui`** (bindet §7.6, Signaturen normativ, Keyword-Argumente erlaubt):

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

### 7.8 Bekannte Einschränkungen M5b (bewusst)

- Python ohne `re`, `json`, `os`, `socket`, Threads und `.mpy`. Skripte und Dateien ≤ 48 KiB.
- Kein KeyboardInterrupt: Ctrl+C in TT-Term beendet den Prozess.
- Berechtigungs-Popups bei jedem Python-Lauf, der Dateien liest oder schreibt (M7: dauerhafte Rechte).
- TT-UI ohne Mausrad, Layout-Manager und Unicode-Font.
- Die Built-in-Apps bleiben in Ring 0.

---

## 8. Grenze C++ ↔ Rust (`abi/kernel_rust.h` FROZEN, unverändert)

### 8.1 Regeln

- **R1–R6** aus dem Header gelten: einziger Definierer, keine weak-Symbole, keine User-Zeiger, (ptr, len)-Strings, nicht blockierend, ohne Allokation, ohne Locks (E5), `TTOS_ERR_*` als Fehlercodes, Spiegelung in `abi.rs`.
- **R7:** Nur `kernel/fs/vfs.cpp` ruft `ttfs_rust_*` auf.
- **R8:** Der Panic-Handler schreibt `TTOS_PANIC rust: <datei>:<zeile>` und hält mit `cli; hlt` an. Kein `unwrap` auf Eingaben.
- **R9:** Null-Zeiger und Längen werden geprüft.
- **R10:** Typen-Mapping: `bool`↔`bool`, `size_t`↔`usize`, `uintN_t`↔`uN`, Out-Structs als `#[repr(C)]`.
- **R11:** genau ein `SyncCell`-Zustand pro Modul. Schlüsselmaterial wird volatil genullt.
- **R12 (neu):** Der Rust-Code bleibt FPU-frei (E12). Das Target-Feature `-sse,-sse2` bleibt, Gleitkommatypen sind im Crate verboten.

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
- In M5b wird **kein** Rust-Code geändert.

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

### 9.4 Ablauf bei Syscalls mit Prompt (Owner sched_abi)

1. `cap` bestimmen, dann `r = ttsb_check(pid, cap)`.
2. Das Ergebnis entscheidet:
   - `ALLOW`: ausführen.
   - `DENY`: `PERM`.
   - `ASK` ohne offenen Prompt: `Wm::prompt_open`. Bei `id < 0` → `PERM`. Sonst blockieren (E7).
3. Beim Neustart: `prompt_state`.
   - 0 → weiter blockieren.
   - 1 → `resolve(true)`, weiter mit Schritt 1.
   - 2 → `resolve(false)`, `PERM`.
4. **Vorab-Freigabe im Selftest-Modus (erweitert in M5b):**
   - Nur wenn der Kernel mit `selftest=1` gestartet wurde.
   - `boot_selftest` gibt dem Selftest alle deklarierten Caps per `ttsb_resolve(pid, cap, true)` frei, Bit für Bit.
   - **Neu:** Jeder Prozess, der danach von einem Prozess aus dem Selftest-Baum gestartet wird, gehört ebenfalls zum Baum (internes Task-Flag, wird bei `spawn` vererbt). Er bekommt direkt nach `ttsb_proc_register` dieselbe Vorab-Freigabe seiner **eigenen** deklarierten Caps. Log: `TTOS_PROC_PREGRANT pid=<n> caps=0x<hex>`.
   - Damit laufen `python` und `mathtest` im Headless-Test ohne Popup. Außerhalb von `selftest=1` gibt es keine Vorab-Freigabe.

### 9.5 Invarianten (alle Worker)

- **Speicherrechte:** W^X für User-Seiten. Kernel-ELF: `.text` RX, `.rodata` R, `.data/.bss` RW+NX. SMEP, falls verfügbar.
- **User-Zeiger:** nur über §4.5. Keine Kernel-Adresse erreicht Ring 3.
- **Speicher nullen:** Neue User-Frames, freigegebene Frames, Kernel-Stacks, **FPU-Seiten**, Datei-Puffer, Passwort-Puffer und der VMK beim Sperren werden genullt.
- **FPU-Isolation (neu):** Kein Task kann Register-Inhalte eines anderen Tasks lesen (E12.5).
- **Stealth:** Kein Block wird auf Disk geschrieben.
- **Popups:** Nur der Kernel zeichnet sie. Sie liegen oben, Erlauben geht nur per Maus. TT-UI-Fenster sind normale User-Fenster mit Kernel-Dekoration und können Popups weder verdecken noch ersetzen.
- **ELF-Loader** (unverändert):
  - `ET_EXEC`, `EM_X86_64`, `ELFCLASS64`, LE
  - `PT_LOAD` in `[0x400000, +16 MiB)`, `p_filesz ≤ p_memsz`, kein W+X, `e_entry` in einem X-Segment
  - kein `PT_INTERP`/`PT_DYNAMIC`, Überlaufprüfung
  - Verstoß → `NOEXEC`

### 9.6 Bekannte Einschränkungen (bewusst)

- Built-in-Apps laufen ungeprüft in Ring 0.
- Berechtigungen sind nicht dauerhaft, kein zweites Tresor-Passwort, kein SMAP, kein ASLR.
- TTFS: Tag-Tabelle ohne Rollback-Schutz, kein Journal. Standard-Passwort `ttos`.
- Die Vorab-Freigabe im Selftest-Modus ist eine reine Testfunktion. Release-ISOs (M7) booten nie mit `selftest=1`.

---

## 10. Userspace-ABI (libttos, `ttos.h` FROZEN; Implementierung kernel_core, libm rust_drivers)

### 10.1 Startzustand eines Prozesses (normativ, setzt sched_abi)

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

**FPU (neu):** FCW = 0x037F, MXCSR = 0x1F80, alle x87- und XMM-Register = 0 (Template, E12.3).

**`crt0`:** ruft `main(argc, argv)` auf, ohne die Ausrichtung zu ändern. Beim Eintritt in `main` gilt `rsp ≡ 8 (mod 16)`, wie die SysV-ABI es verlangt. Danach `ttos_exit(rückgabewert)`.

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
- **`printf`-Familie:**
  - fd 1, 256-Byte-Zeilenpuffer
  - Ganzzahlformate wie Rev 3
  - **neu:** `%f %F %e %E %g %G` für `double` (Default-Präzision 6, Präzision ≤ 17)
  - Die Ausgabe ist auf mindestens 15 signifikante Stellen genau und kaufmännisch gerundet. `inf`, `nan` und `-0.0` werden korrekt ausgegeben.
- **`malloc`:** First-Fit auf `ttos_mmap_anon`, 16-Byte-Alignment, `free` fasst Nachbarn zusammen, überlaufsicher.
- **`ttos_strerror`:** dieselben Texte wie `Vfs::strerror`.

### 10.4 Exit-Codes

| Ursache | Code |
|---|---|
| `main`-Rückgabe oder `ttos_exit`/`exit` | der Wert selbst |
| `KILL` | −9 |
| #PF, #GP, #SS, #NM und sonstige Exceptions | −11 |
| #UD | −4 |
| #DE, **#MF, #XM** | −8 |
| **`abort()`, fehlgeschlagenes `assert`** | **−6** |

### 10.5 Standard-C-Header (neu, Owner kernel_core, außer `math.h`)

Die Header liegen in `userspace/libttos/include/` neben `ttos.h`. Jeder bindet `ttos.h` nicht ein, sondern nur `<stddef.h>`, `<stdint.h>` und `<stdarg.h>` von clang. Die Deklarationen sind mit `ttos.h` kompatibel. `<stddef.h> <stdint.h> <stdarg.h> <stdbool.h> <limits.h> <float.h>` liefert clang selbst.

| Header | Inhalt (Pflicht) |
|---|---|
| `string.h` | `memcpy memmove memset memcmp memchr strlen strnlen strcmp strncmp strcpy strncpy strlcpy strcat strncat strchr strrchr strstr strspn strcspn strpbrk strdup strndup strerror` (`strerror(int)` liefert `ttos_strerror`) |
| `stdlib.h` | `malloc calloc realloc free abs labs llabs div strtol strtoul strtoll strtoull strtod strtof atoi atol atof qsort bsearch abort exit _Exit atexit (≤ 8) getenv (→ NULL) rand srand (LCG, RAND_MAX 0x7FFFFFFF)`, `EXIT_SUCCESS EXIT_FAILURE`, `MB_CUR_MAX 1` |
| `stdio.h` | `FILE` (opak, nur `stdout`/`stderr`), `printf fprintf vprintf vfprintf snprintf vsnprintf sprintf puts fputs putchar fputc putc fwrite fflush`, `EOF`. `stdout` ist zeilengepuffert, `stderr` ungepuffert (fd 2). `exit` leert `stdout`. Kein `fopen`. |
| `ctype.h` | `isdigit isalpha isalnum isspace isupper islower isxdigit isprint isgraph ispunct iscntrl toupper tolower` (nur ASCII) |
| `assert.h` | `assert(e)` → `__ttos_assert_fail(#e, __FILE__, __LINE__)`: Meldung auf fd 2, dann Exit −6. Mit `NDEBUG` leer. `static_assert`. |
| `errno.h` | `extern int errno;` und `EDOM ERANGE EINVAL ENOMEM ENOENT EIO` (positive Werte) |
| `setjmp.h` | `jmp_buf` (8 × `uint64_t`: rbx rbp r12 r13 r14 r15 rsp rip), `setjmp`/`longjmp` in `src/setjmp.S`. `longjmp(env, 0)` liefert 1. |
| `alloca.h` | `#define alloca(n) __builtin_alloca(n)` |
| `inttypes.h` | `PRId8…PRId64`, `PRIu*`, `PRIx*`, `PRIX*`, `PRIdPTR`, `PRIuPTR`, `PRIxPTR` (LP64: 64 Bit = `"l"`) |
| `time.h` | `time_t` (int64), `time(time_t*)` → `ttos_time`, `clock()` → ms, `CLOCKS_PER_SEC 1000` |
| `math.h` | §10.6 (Owner rust_drivers) |

`strtod` beherrscht dezimal mit Exponent, `inf`/`infinity`/`nan` (ohne Groß-/Kleinschreibung) und hexadezimale Gleitkommazahlen. Erlaubter Fehler ≤ 1 ULP. Bei Überlauf: `errno = ERANGE`.

### 10.6 libm (neu, Owner rust_drivers)

**Dateien:** `userspace/libttos/include/math.h` und `userspace/libttos/src/math/*.c`, alle C11 und FPU-basiert (SSE2). Eine Portierung aus **musl** (MIT) ist erlaubt und erwünscht. In dem Fall steht in jeder Datei ein Herkunftskommentar, und `userspace/libttos/src/math/COPYRIGHT.musl` enthält den Lizenztext. `long double` wird nicht verwendet.

**`math.h` – Pflichtumfang:**
- Makros: `HUGE_VAL INFINITY NAN FP_NAN FP_INFINITE FP_ZERO FP_SUBNORMAL FP_NORMAL`, `M_E M_LOG2E M_LOG10E M_LN2 M_LN10 M_PI M_PI_2 M_PI_4 M_1_PI M_2_PI M_2_SQRTPI M_SQRT2 M_SQRT1_2`, `isnan isinf isfinite signbit fpclassify isnormal` (über `__builtin_*`)
- Funktionen (`double`):
  - `fabs floor ceil trunc round lround rint lrint nearbyint fmod remainder modf frexp ldexp scalbn copysign nan fmin fmax fdim`
  - `sqrt cbrt hypot pow exp exp2 expm1 log log2 log10 log1p`
  - `sin cos tan asin acos atan atan2 sinh cosh tanh asinh acosh atanh`
  - `erf erfc tgamma lgamma`
- Funktionen (`float`): `sqrtf fabsf floorf ceilf` (MicroPython braucht sie nicht, QuickJS in M5c teilweise schon)

**Genauigkeit:** ≤ 1 ULP für `sqrt` (über `sqrtsd`, exakt), `floor`, `ceil`, `trunc`, `fmod`, `frexp`, `ldexp`, `copysign` und `fabs` (alle exakt). Für alle anderen gilt ≤ 2 ULP. Sonderwerte (±0, ±inf, nan) wie C99 Annex F.

**`/bin/mathtest`** (rust_drivers):
- mindestens 60 Referenzfälle aus fest einkompilierten Werten
- exakte Funktionen (siehe Genauigkeit) bitgenau, alle übrigen mit relativer Toleranz 1e-15
- Sonderwerte werden bitgenau geprüft
- Ausgabe `mathtest <n> FAIL <name>` bzw. `mathtest ok <anzahl>`
- Exit 0 oder die Nummer des ersten Fehlers

---

## 11. Integration, Test & Abnahme

### 11.1 Ablauf nach der Welle

1. `python scripts/build_iso.py --test`
2. `python scripts/build_iso.py --test --stealth`

Ein Link-Fehler geht an den Owner des fehlenden Symbols (§12.2). Ein fehlender Marker oder eine fehlende Pflichtzeile geht an den Owner aus §11.3/§11.4.

### 11.2 QEMU (kanonisch, unverändert)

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

Timeout: **150 s** (bisher 90 s). Abbruch bei `TTOS_USER_OK`, `TTOS_USER_FAIL` oder `TTOS_PANIC`. Das Standard-CPU-Modell `qemu64` hat SSE2 und FXSR.

### 11.3 Erwartete Marker & Pflichtzeilen (Owner der Prüfung: kernel_core in `build_iso.py`)

**Marker (Reihenfolge verbindlich):**

| # | Marker | Normal | Stealth |
|---|---|---|---|
| 1 | `TTOS_INITRD_OK files=` | ✓ | ✓ |
| 2 | `TTOS_TTFS_FORMAT reason=empty` | ✓ | – |
| 3 | `TTOS_TTFS_OK mode=` | `mode=normal disk=1 unlocked=0` | `mode=stealth disk=0 unlocked=1` |
| 4 | `TTOS_SANDBOX_OK` | ✓ | ✓ |
| 5 | **`TTOS_FPU_OK mode=fxsave`** | ✓ | ✓ |
| 6 | `TTOS_SCHED_OK` | ✓ | ✓ |
| 7 | `TTOS_WM_OK` | ✓ | ✓ |
| 8 | `TTOS_BOOT_OK` | ✓ | ✓ |
| 9 | `TTOS_PROC_SPAWN pid=1 name=selftest` | ✓ | ✓ |
| 10 | `TTOS_USER_OK` | ✓ | ✓ |

**Pflichtzeilen (neu, beliebige Reihenfolge, müssen vor `TTOS_USER_OK` stehen):**
- `[selftest] 16 fpu_basic ok`
- `[selftest] 17 fpu_isolation ok`
- `[selftest] 19 tt_ui ok`
- `[selftest] 20 libm ok`
- `[selftest] 21 python ok`
- `PY_SELFTEST OK`

**Verboten** in beiden Läufen: `TTOS_PANIC`, `CPU EXCEPTION`, `TTOS_USER_FAIL`, `TTOS_TTFS_CORRUPT`, `PY_SELFTEST FAIL`, `mathtest` mit `FAIL`.

### 11.4 Prüfumfang von `selftest` (Owner shell_ui)

Logformat wie bisher: `[selftest] <n> <name> ok|skip|FAIL`. Der Exit-Code ist die Nummer der ersten fehlgeschlagenen Prüfung, oder 0. Die Prüfungen 1–15 bleiben **unverändert** (Rev 3). Neu sind:

| Nr | Name | Prüfung |
|---|---|---|
| 16 | `fpu_basic` | `volatile double` 1.5 × 2.25 = 3.375 · `snprintf("%.3f", 3.14159)` = `"3.142"` · `"%g"` von 0.0001 = `"0.0001"` · `"%e"` von 12345.678 = `"1.234568e+04"` · `strtod("2.5e3")` = 2500.0 mit `end` am Ende · \|sqrt(2)² − 2\| ≤ 4.5e-16 · `setjmp`/`longjmp(jb, 7)` liefert 7 |
| 17 | `fpu_isolation` | 1. Eigenes MXCSR mit RC = 3 (Round toward zero) setzen. 2. `spawn("/bin/fpustress.elf","1")` und `spawn("/bin/fpustress.elf","2")` gleichzeitig starten. 3. Beide `wait` → 0. 4. Prüfen, dass das eigene MXCSR noch RC = 3 hat, dann 0x1F80 zurücksetzen. |
| 18 | `time` | `ttos_time()`: bei `IO` → skip. Sonst ≥ 1 704 067 200 (2024-01-01). Ein zweiter Aufruf nach `sleep_ms(1100)` liefert t+1 oder t+2. |
| 19 | `tt_ui` | `ttui_window_create("st", 200, 120)` ≠ NULL · Label, Button und Input anlegen (IDs ≥ 1, paarweise verschieden) · `set_text`/`get_text`-Rundlauf auf Label und Input · `set_value(progress, 150)` → `get_value` = 100 · `ttui_pump(0)` ≥ 0 · `ttui_close` · `ttui_get_text` danach → `BADF` · `ttui_window_destroy` |
| 20 | `libm` | `spawn("/bin/mathtest.elf")` + `wait` → 0 |
| 21 | `python` | 1. `spawn("/bin/python.elf", "/share/python/selftest.py")`. 2. Warten mit `WAIT_NOHANG` und `sleep_ms(50)`, höchstens 40 s. 3. Status 0. 4. Bei Timeout: `kill` und FAIL. |

**`/share/python/selftest.py`** (shell_ui):
- Jede Prüfung gibt `[py] <n> <name> ok|skip` aus.
- Bei Erfolg: `PY_SELFTEST OK` und `sys.exit(0)`.
- Beim ersten Fehler: `PY_SELFTEST FAIL <n>` und `sys.exit(n)`.

| n | Prüfung |
|---|---|
| 1 | Ganzzahlen: `7//2==3`, `-7//2==-4`, `2**100 == 1267650600228229401496703205376` |
| 2 | Float: `abs(0.1+0.2-0.3) < 1e-15`, `"%.2f" % 3.14159 == "3.14"`, `f"{2.5:.1f}" == "2.5"`, `str(1.5) == "1.5"` |
| 3 | `math`: `sqrt(16)==4.0`, `abs(sin(pi/2)-1) < 1e-12`, `floor(-1.5) == -2` |
| 4 | Strings: `split`, `join`, `lower`, `strip`, f-String mit Ausdruck, `str.format` |
| 5 | Listen-, Dict- und Set-Comprehensions, `sorted(key=…)`, Slicing |
| 6 | `try/except/finally`-Reihenfolge, eigene Exception-Klasse, `ZeroDivisionError` |
| 7 | Klassen mit Vererbung, `super()`, `__str__` |
| 8 | Generatoren und Closures |
| 9 | `import mathutil` (aus `/share/python/lib`), dann `mathutil.add(2,3) == 5` |
| 10 | `ttos.getpid() > 0`, `ttos.sysinfo()["version"] == "TTOS 1.0"`, `"bin" in ttos.listdir("/")` |
| 11 | Ist `sysinfo()["ttfs_unlocked"]` gesetzt: `/tmp/py_st.txt` schreiben, lesen, `ttos.remove`. Sonst **skip**. |
| 12 | `time.ticks_ms()` steigt nach `time.sleep_ms(20)` um ≥ 20 |
| 13 | `tt_ui`: `w = tt_ui.Window("py", 200, 120)`, `l = w.add_label("x", 10, 10)`, `l.set_text("ok")`, `l.get_text() == "ok"`, `tt_ui.pump(0)`, `w.close()` |

### 11.5 `fpustress` (Owner shell_ui)

- Aufruf `fpustress <s>` mit s ∈ 1..9, sonst Exit 2.
- Ablauf:
  1. MXCSR-RC = s mod 4 setzen.
  2. In **einem** `asm volatile`-Block die Register xmm0–xmm15 mit dem Muster `s·1000 + i + 0.5` laden.
  3. Eine Zählschleife von etwa 2 ms ohne Funktionsaufrufe laufen lassen.
  4. Alle 16 Register zurückschreiben und vergleichen.
  5. Schritte 2–4 wiederholen, bis 150 ms (Uptime) vergangen sind. Zusätzlich jedes Mal prüfen, ob MXCSR-RC noch stimmt.
- Ergebnis: Ausgabe `fpustress <s> ok` und Exit 0, sonst `fpustress <s> FAIL` und Exit 1.

### 11.6 Manuelle Checkliste (nach bestandenem `--test`)

**Offen aus M5a (vom Nutzer noch zu bestätigen):**
- [ ] Normal-Boot: Unlock-Dialog erscheint, `ttos` entsperrt.
- [ ] Alle 7 Dock-Apps öffnen und schließen sich. `Alt+Tab`, `Alt+F4`, `F2` und `Ctrl+Alt+T` funktionieren.
- [ ] TT-Term: `ls /bin`, `hello a b`, `sysinfo`. `writer` mit Popup Erlauben und Ablehnen. `spin` per Ctrl+C beenden. `paint` öffnen und schließen.
- [ ] TT-Monitor und TT-Sec funktionieren. SHA-256 von `abc` = `ba7816bf…15ad`.
- [ ] Spotlight: „term“ → Enter, „> ls“.
- [ ] Persistenz: Datei in `/home/documents` anlegen, neu starten, entsperren: Die Datei ist noch da.
- [ ] Stealth: `ttfs.img` ist nach der Sitzung bitgleich.

**Neu in M5b:**
- [ ] TT-Term: `python` öffnet die REPL. `1+1` → `2`, `[x*x for x in range(4)]`, `import math; math.pi`. Ctrl+D beendet.
- [ ] TT-Code: `/home/projects/hallo.py` mit `print("Hallo", 6*7)` anlegen, **Run** → TT-Term zeigt `Hallo 42`. Das `fs_read`-Popup erscheint und lässt sich erlauben.
- [ ] `python /share/python/examples/ui_hello.py`: Das Fenster erscheint, Eingabe und Button aktualisieren das Label. Schließen beendet den Prozess.
- [ ] `rechner.py` rechnet `12+30=` → `42`. `uhr.py` läuft sekundengenau.
- [ ] `uidemo`: Alle Widgets reagieren, und `F2` färbt das Fenster passend zum Theme um.
- [ ] Ein Fehler im Skript (`1/0`) zeigt einen Traceback mit Zeilennummer in TT-Term. TTOS läuft weiter.
- [ ] TT-Monitor zeigt `python` mit Speicherbedarf. „Beenden“ funktioniert.

---

## 12. Ownership

### 12.1 FROZEN (nur der Architekt ändert)

| Datei | Umfang |
|---|---|
| `kernel/include/ttos/abi/{types,syscall,fs,proc,win,caps,kernel_rust}.h` | komplett (`syscall.h` in Rev 4: Nr. 27 `TIME`) |
| `kernel/proc/proc.hpp`, `kernel/mm/address_space.hpp`, `kernel/fs/initrd.hpp`, `kernel/fs/vfs.hpp` | komplett |
| `kernel/gui/wm.hpp`, `kernel/gui/ui.hpp`, `kernel/apps/registry.hpp`, `kernel/drivers/rtc.hpp` | komplett |
| `userspace/libttos/include/ttos.h` | komplett (Rev 4: `ttos_time`, Gleitkomma-Vermerk, `printf`-Formate) |
| **`userspace/tt_ui/include/tt_ui.h`** | **komplett (neu in Rev 4)** |
| `kernel/drivers/keyboard.hpp` | nur `KeySpecial`, `KeyEvent` und öffentliche Methoden |
| `kernel/arch/x86_64/idt.hpp` | nur `InterruptFrame`, `IrqHandlerFn` und öffentliche `Idt`-Methoden |
| `scripts/build_micropython.py` | nur die Signatur von `build_objects` (§2.6) |
| `docs/**`, `PLAN.md`, diese Datei | komplett |

### 12.2 Schreibrechte pro Worker (exklusiv)

**kernel_core**
- `boot/**`, `Makefile`, `scripts/**` (außer `scripts/fetch_runtimes.py` und `scripts/build_micropython.py`)
- `kernel/main.cpp`, `kernel/linker.ld`, `kernel/include/limine.h`, `kernel/rust_glue.cpp`, `kernel/cxxrt.cpp`
- `kernel/arch/x86_64/{boot.asm,gdt.hpp,gdt.cpp,io.hpp}`
- `kernel/mm/**` (außer `address_space.hpp`)
- `kernel/drivers/{serial,timer,keyboard,rtc,ata}.{hpp,cpp}` (FROZEN-Teile ausgenommen)
- `userspace/libttos/**` (außer `include/ttos.h`, `include/math.h` und `src/math/**`)

**sched_abi**
- `kernel/arch/x86_64/{idt.hpp,idt.cpp,interrupts.asm}`
- `kernel/proc/**` (außer `proc.hpp`), `kernel/syscall/**`, `kernel/fs/initrd.cpp`
- **`userspace/runtimes/**`, `scripts/fetch_runtimes.py`, `scripts/build_micropython.py`**

**rust_drivers**
- `rust_modules/**`, `kernel/fs/vfs.cpp`
- **`userspace/libttos/include/math.h`, `userspace/libttos/src/math/**`, `userspace/apps/mathtest/**`**

**wm**
- `kernel/gui/**` (außer `wm.hpp`, `ui.hpp`), `kernel/drivers/framebuffer.{hpp,cpp}`
- **`userspace/tt_ui/**` (außer `include/tt_ui.h`), `userspace/apps/uidemo/**`**

**shell_ui**
- `kernel/apps/**` (außer `registry.hpp`)
- `userspace/apps/**` (außer `mathtest/` und `uidemo/`), `userspace/share/**`

In M5b schreibt niemand in `userspace/tt_ai/`, `docs/`, `.agents/prompts/` oder `agent_pipeline.py`. Neue interne Header sind erlaubt, wenn sie im eigenen Bereich liegen und nur dort eingebunden werden.

### 12.3 Abhängigkeiten zur Link-Zeit

| Konsument | benötigt von |
|---|---|
| kernel_core (`main.cpp`) | sched_abi (`Initrd`, `proc::init/idle/boot_selftest`), rust_drivers (`Vfs::init`, `ttsb_init`), wm (`Compositor`, `Cursor`, `Framebuffer`) |
| kernel_core (`build_iso.py`) | sched_abi (`build_micropython.build_objects`), alle Userspace-Quellen |
| sched_abi | kernel_core (`as_*`, `Gdt`, `Timer`, `Pmm`, `Heap`, `Rtc::now`), rust_drivers (`ttsb_*`, `Vfs`), wm (`Wm::uwin_*`, `prompt_*`, `proc_exited`) |
| sched_abi (`python.elf`) | kernel_core (libttos, Standard-Header), rust_drivers (libm), wm (TT-UI) |
| rust_drivers | kernel_core (`ttos_k_log`, `ttos_k_uptime_ms`, `c_block_*`, libttos für `mathtest`), sched_abi (`Initrd`) |
| wm | shell_ui (`apps::*`), sched_abi (`proc::spawn/kill`), rust_drivers (`ttsb_cap_*`, `Vfs`), kernel_core (`Rtc`, `Keyboard`, `Timer`, libttos für TT-UI) |
| shell_ui | wm (`ui::*`, `Wm::*`, TT-UI), sched_abi (`proc::*`, Console, `python.elf`), rust_drivers (`Vfs`, `ttsb_*`, `ttcrypto_sha256`, libm, `mathtest.elf`), kernel_core (libttos, `Rtc`, `Keyboard`, `Pmm`, `Heap`, `Timer`) |

---

## 13. Arbeitspakete M5b

### 13.0 Definition of Done (für alle Pakete)

1. Alle Symbole der Checkliste sind implementiert, signaturgleich mit den FROZEN-Headern.
2. Selbstprüfung (§2.5) für **jede** geänderte oder neue Datei ist grün, ohne Warnungen aus `-Wall -Wextra` in eigenem Code.
3. Keine Datei außerhalb der eigenen Ownership wurde verändert. Keine weak-Symbole, keine Platzhalter.
4. Die Marker und Pflichtzeilen aus §3.4 und §11.3, für die der Worker zuständig ist, werden exakt so geloggt.
5. Kein Regress gegenüber M5a (§0.4.8).
6. Abschlussbericht wie in §0.4.7.

M5a (Rev 3 §13.1–§13.5) ist abgeschlossen. Die dort gelisteten Symbole bestehen und behalten ihre Signaturen.

### 13.1 `kernel_core`: Boot-SSE, libc, Build

1. `kernel/main.cpp`: In Schritt 3 nach der Heap-Prüfung `arch_enable_sse()` genau einmal aufrufen (§3.4). Sonst keine Änderung der Boot-Reihenfolge.
2. `userspace/libttos/`:
   - die Standard-Header aus §10.5 (ohne `math.h`) mit Implementierungen in `src/`
   - `src/setjmp.S`
   - `printf`-Gleitkomma (§10.3), `strtod`/`strtof`/`atof`
   - `qsort`, `bsearch`, `abort`, `exit`/`atexit`, `__ttos_assert_fail`, `errno`
   - `time`/`clock`, `ttos_time` (Syscall 27)
   - Der veraltete Header-Kommentar in `crt0.S` und den Quellen („no floating point“) entfällt.
3. `scripts/build_iso.py`:
   - Userspace-Flags und Link nach §2.2: ohne `-mno-*`, mit `-Iuserspace/tt_ui/include`, mit `src/math/*.c` und `tt_ui/src/*.c`
   - `bin/python.elf` über `build_micropython.build_objects` (§2.6) plus `bin/python.manifest`. Eine `RuntimeError` bricht den Build mit ihrer Meldung ab (Exit ≠ 0).
   - `share/python/**` in die Initrd
   - Marker-Liste und Pflichtzeilen nach §11.3, Test-Timeout 150 s
   - Das `Makefile` delegiert weiterhin nur.
4. **Eigene Prüfung:** ein kleines Testprogramm in `<TEMP>`, das die neuen libc-Funktionen nutzt, mit §2.2 kompilieren und linken (nicht in die Initrd). `python scripts/build_iso.py --build-dir <TEMP>/kc` erst nach der Welle.

**Symbole:**
- alle Funktionen aus §10.5: `string.h`, `stdlib.h`, `stdio.h`, `ctype.h`, `assert.h` (`__ttos_assert_fail`), `errno.h` (`errno`), `setjmp.h`, `time.h`
- `ttos_time`
- Gleitkommaformate in `vsnprintf`

### 13.2 `sched_abi`: FPU-Kontext, Syscall 27, Selftest-Baum, MicroPython

1. **E12 komplett:**
   - FPU-Seite pro Task (Allokation beim Spawn, Nullen und Freigabe beim Abräumen)
   - Template in `proc::init()` mit Marker `TTOS_FPU_OK mode=fxsave` vor `TTOS_SCHED_OK`
   - `fpu_owner`-Wechsel in `schedule()`
   - Teardown-Schritt 3 aus E8
2. `idt.cpp`: Ring-3-Vektoren 16/19 → −8, Vektor 7 → −11 bzw. Panic (§4.2).
3. `kernel/syscall/`: `TIME` (27) über `Rtc::now()` mit eigener Gregor-Umrechnung, ≥ 28 → `NOSYS`.
4. **Selftest-Baum** (§9.4.4): vererbtes Task-Flag, Vorab-Freigabe direkt nach der Registrierung, Log `TTOS_PROC_PREGRANT`.
5. **MicroPython:**
   - `scripts/fetch_runtimes.py` ausführen und das Ergebnis einchecken (`upstream/`, `runtimes.lock`)
   - `scripts/build_micropython.py` mit der FROZEN-Signatur
   - `userspace/runtimes/micropython/port/**` und `app.manifest` nach §7.7, inklusive der Module `ttos`, `time`, `tt_ui`, `open()`, REPL, Import und Exit-Codes
   - Ohne Netzwerk: CR in `cr_sched_abi.md`, alle übrigen Punkte trotzdem fertigstellen.
6. **Eigene Prüfung:**
   - `python scripts/build_micropython.py --build-dir <TEMP>/mp` grün
   - Testlink von `python.elf` in `<TEMP>` mit den libttos-, libm- und TT-UI-Objekten, soweit diese schon existieren. Fehlende fremde Symbole notiert der Bericht, Stubs gibt es nicht.

**Symbole:**
- `build_objects`
- `main` (Port), `mp_hal_stdout_tx_strn`, `mp_hal_ticks_ms`, `mp_hal_delay_ms`, `gc_collect`, `mp_import_stat`, `mp_lexer_new_from_file`, `mp_builtin_open_obj`
- die Modul-Objekte `ttos`, `time` und `tt_ui`
- intern: FPU-Wechsel, `TIME`-Handler

### 13.3 `rust_drivers`: libm & mathtest

1. `userspace/libttos/include/math.h` und `src/math/*.c` nach §10.6, dazu `COPYRIGHT.musl`, falls portiert wird.
2. `userspace/apps/mathtest/main.c` und `app.manifest` (`caps=console`) nach §10.6.
3. Rust-Crate: **keine Änderung** (R12). `rustc`-Selbstprüfung als Regressionstest.
4. **Eigene Prüfung:** Jede Datei mit den Userspace-Flags kompilieren. `mathtest` in `<TEMP>` gegen libttos linken, soweit vorhanden.

**Symbole:**
- alle Funktionen aus §10.6
- `main` in `mathtest`

### 13.4 `wm`: TT-UI-Bibliothek & uidemo

1. `userspace/tt_ui/src/*.c`: alle Funktionen aus `tt_ui.h` mit dem Verhalten aus §7.6:
   - Font-Kopie, Theme-Farben, Widgets, Fokus, UTF-8-Umschreibung
   - Dirty-Rendering, Timer, `pump`/`run`
2. `userspace/apps/uidemo/main.c` und `app.manifest` (`caps=gui`) nach §7.4.
3. Kernel: keine Pflichtänderung. Kernel-Korrekturen im eigenen Bereich nur, wenn TT-UI sie braucht, und nur ohne Änderung von FROZEN-Headern.
4. **Eigene Prüfung:** alle Dateien kompilieren. `uidemo` in `<TEMP>` gegen libttos linken, soweit vorhanden.

**Symbole:** alle 37 Funktionen aus `tt_ui.h`, `main` in `uidemo`.

### 13.5 `shell_ui`: Run, Shell, Selftest, Beispiele

1. TT-Code `[ > Run ]` nach §7.5, TT-Term-Regeln nach §7.2 und §7.3, TT-Settings „Ueber“ um die Python-Zeile ergänzen.
2. `userspace/apps/selftest/main.c`: Prüfungen 16–21 (§11.4). Die Prüfungen 1–15 bleiben unverändert.
3. `userspace/apps/fpustress/` (§11.5) mit `app.manifest` (`caps=console`).
4. `userspace/share/python/**` (selftest.py, lib/mathutil.py, examples/*) und die Ergänzung von `README.txt` (§7.4).
5. **Eigene Prüfung:** C++-Syntaxprüfung der Apps. User-C kompilieren. `selftest.py` mit dem Host-Python auf Syntax prüfen (`python -m py_compile`), aber ohne Ausführung.

**Symbole:** `main` in `selftest` und `fpustress`, die geänderten `App`-Methoden von TT-Code, TT-Term und TT-Settings.

### 13.6 Integrationsreihenfolge

Alle Pakete laufen parallel. Die Schnittstellen sind über `ttos.h`, `tt_ui.h`, `syscall.h`, §10.5/§10.6 und die `build_objects`-Signatur festgelegt. Nach der Welle gilt §11.1. Bei Fehlern startet eine **Reparaturwelle** nur mit den betroffenen Ownern und dem Build- bzw. Serial-Log.

### 13.7 Folge-Meilensteine (Vorschau, **nicht** eingefroren, in M5b nicht implementieren)

| Meilenstein | Inhalt | Geplante Schnittstellen |
|---|---|---|
| **M5c JavaScript** | QuickJS (gepinnt, vendored wie §2.6) als `/bin/qjs.elf` mit `tt_ui` (gleiche API, `new tt_ui.Window(...)`) und `ttos`. TypeScript per Typ-Stripping (Subset) vor der Ausführung. Run in TT-Code für `.js/.ts`. Python-Module `json` und `re` aus `extmod`. | eventuell `CLIPBOARD`-Syscall (Nr. 28), `fopen` in libttos |
| **M6 Netz & Security** | E1000 (C++), Cargo-Workspace mit vendored `smoltcp`, `net_sec`-Firewall (Default-Deny eingehend, Prozessbindung), Kill-Switch, TT-Sec-Tabs Verbindungen/Scanner/Sniffer, Top-Bar-Widget, TT-AI-Host-Bridge über COM2 | `ttnet_*`, Section B `c_net_tx`, Socket-Syscalls ab Nr. 29+, `TTOS_CAP_NET` wird ASK, Python-Modul `socket` |
| **M7 Release** | dauerhafte Berechtigungen (`/system/sandbox.db`), Tresor-Passwort, SMAP, ACPI-Shutdown mit Zero-Trace, UTF-8-Font, Built-in-Apps nach Ring 3, 60-FPS-Feinschliff, Release-ISO | Section B `ttos_k_unix_time`, `power.hpp` |

---

## 14. Änderungen & Klarstellungen gegenüber Headern und Docs

| ID | Betrifft | Festlegung |
|---|---|---|
| A1–A10 | wie Rev 3 | gelten weiter (u. a. `int 0x80` statt SYSCALL, TTFS v2, `-M pc`, libttos-Owner kernel_core, Dock-Apps in Ring 0) |
| A11 | `abi/syscall.h` | **Neu:** `TTOS_SYS_TIME` = 27, `TTOS_SYS_COUNT` = 28 (§4.4). Bereits im Header umgesetzt. |
| A12 | `ttos.h` | Der Satz „No floating point … compile with -mno-sse“ ist ersetzt durch den FPU-Vermerk (E12, §2.2). Neu: `ttos_time`, `printf`-Gleitkommaformate. Owner-Kommentar korrigiert (kernel_core, libm rust_drivers). Bereits im Header umgesetzt. |
| A13 | `userspace/tt_ui/include/tt_ui.h` | **Neu und FROZEN** (§7.6). Bereits angelegt. |
| A14 | `docs/GUI_AND_APPS.md` §2 (TT-UI-Beispiel) | Bleibt gültig. Die Python-API §7.7 ist eine Obermenge. Gerendert wird ASCII (Umlaute werden umschrieben). |
| A15 | `docs/ROADMAP.md` Phase 5 („MicroPython & QuickJS“) | aufgeteilt: MicroPython + TT-UI = **M5b**, QuickJS = **M5c** |
| A16 | `PLAN.md` §4 (`userspace/runtimes/`, `userspace/tt_ui/`) | Umgesetzt wie geplant. `tt_ui` ist eine C-Bibliothek mit Python-Bindung in der Runtime. |
| A17 | Rev 3 §4.2 („`arch_enable_sse` darf nicht aufgerufen werden“) | aufgehoben: Aufruf in Schritt 3 (§3.4) |
| A18 | Rev 3 §9.4.4 (Vorab-Freigabe nur für den Selftest) | erweitert auf den Selftest-Baum, nur bei `selftest=1` |
| A19 | Rev 3 §12.2 (`userspace/apps/**` komplett shell_ui) | Ausnahmen: `mathtest/` (rust_drivers) und `uidemo/` (wm) |
| A20 | Rev 3 §11.2 Timeout 90 s | jetzt 150 s |