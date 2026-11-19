# TTOS 1.0 – Architektur-Spezifikation (Interface-Vertrag)

**Revision 3 · Stand 2026-11-19 · Owner: System-Architekt · Gültig für Meilenstein M5a (Roadmap Phase 5, Kern)**

> Verbindlich für Orchestrator und alle Worker. Rangfolge bei Widersprüchen:
> (1) diese Spec → (2) FROZEN-Header (§12.1) → (3) `docs/*.md` → (4) `PLAN.md`.
> Die `tasks.json` vom 18.11.2026 ist **ungültig** (SYSCALL/SYSRET, falsche Struct-Größen, `ttnet_*`). Sie widerspricht §4.4, §5.4 und §8.
> Die Abschnittsnummern §4.3, §5.4, §5.6, §6, §6.4 und §7 werden von den FROZEN-Headern zitiert und bleiben stabil.

---

## 0. Lagebild & Auftrag

### 0.1 Ist-Stand (am 19.11.2026 im Repository geprüft)

| Bereich | Stand |
|---|---|
| Limine v8 (base revision 2), GDT+TSS (IST1), IDT (48 Gates), 8259-PIC, PIT 1 kHz, COM1-Serial | implementiert |
| PMM (Bitmap, Secure Zeroing), VMM (4-Level, NX), Kernel-Heap (wächst über PMM, `new`/`delete`) | implementiert |
| Framebuffer (Double Buffer), 8×16-Font (nur ASCII 0x20–0x7E), PS/2-Tastatur (DE/US), PS/2-Maus + Cursor | implementiert |
| Compositor: Top-Bar, Dock, 7 **hart kodierte** App-Fenster, Spotlight-Attrappe, Unlock-Dialog | implementiert, monolithisch in `compositor.cpp` (1 544 Zeilen) |
| ATA-PIO (Primary Master) + PMM-RAM-Disk, Stealth-Write-Block | implementiert |
| Rust-TTFS (ChaCha20-Poly1305, 256 Blöcke à 4 KiB, 64 Inodes) | implementiert, **formatiert bei jedem Boot neu**. Die Nonce hängt nur von der Blocknummer ab: Bei persistentem Volume kommt es zu Nonce-Reuse (siehe §5.5). Die KDF ist selbstgebaut. |
| Phase-5-Schnittstellen: `abi/*.h`, `proc.hpp`, `address_space.hpp`, `initrd.hpp`, `vfs.hpp` (Pfad-API), `wm.hpp`, `ui.hpp`, `registry.hpp`, `rtc.hpp`, `keyboard.hpp`, `libttos/include/ttos.h` | **nur FROZEN-Header, keine Implementierung** |
| Ring 3, Scheduler, Syscalls, Sandbox, Initrd, Userspace-Programme | fehlen |
| C++-Syntaxprüfung aller `kernel/**/*.cpp` und aller FROZEN-Header (als C++20 und als C11), dazu `rustc` auf das Crate | grün |
| Build-Umgebung | Windows nativ: `python scripts/build_iso.py`. Vorhanden: `clang++`/`ld.lld` (C:\Program Files\LLVM\bin), `rustc` nightly mit Target `x86_64-unknown-none`, QEMU (C:\Program Files\qemu). **Es fehlen** `nasm` (der eingebaute NASM→GAS-Konverter springt ein, siehe §2.3), `xorriso` (der Python-ISO-Writer springt ein) und `make`. |

### 0.2 Ziel von M5a

Nach M5a bootet TTOS in den Desktop. Dort laufen echte Ring-3-Programme aus `/bin`, präemptiv und mit getrennten Adressräumen. Jeder privilegierte Zugriff läuft über den Rust-Sandbox-Guard, und bei Bedarf erscheint ein Berechtigungs-Popup, das der Kernel selbst zeichnet. Die 7 Dock-Apps sind modulare `ttos::ui::App`-Klassen. TT-Term startet Programme mit Konsole. TTFS ist persistent und kryptografisch korrekt. Die Abnahme regelt §11.

**Nicht Teil von M5a** (siehe §13.7): FPU/SSE in Ring 3, MicroPython/QuickJS, Userspace-TT-UI-Bibliothek, Netzwerk und Firewall, LLM, ACPI-Shutdown, SMP/APIC, persistente Berechtigungen.

### 0.3 Regeln für den Orchestrator

1. Gib genau die 5 Schlüssel `kernel_core`, `sched_abi`, `rust_drivers`, `wm`, `shell_ui` aus. Jeder Schlüssel bekommt genau das Paket §13.1 bis §13.5.
2. Jeder Aufgabentext beginnt mit: *„Lies `.agents/state/architecture_spec.md` vollständig, insbesondere §0.4, §12 und §13.0. Setze Paket §13.n vollständig um. Keine Rückfragen.“* Danach folgen die Kernpunkte des Pakets, die Ownership-Liste aus §12.2 und die Symbol-Checkliste.
3. Erfinde keine neuen Schnittstellen und verschiebe keine Dateien zwischen Workern.

### 0.4 Regeln für alle Worker (verbindlich)

1. Schreibe nur Dateien aus deiner eigenen Ownership (§12.2). FROZEN-Dateien (§12.1) bleiben unverändert. Brauchst du dort eine Änderung, notiere sie in `.agents/state/cr_<worker>.md` (eine Datei pro Worker).
2. Implementiere **jedes** Symbol, das deine FROZEN-Header deklarieren (Checkliste in §13.n). Verboten sind `__attribute__((weak))`, Stubs für Symbole anderer Worker, leere Funktionsrümpfe und „TODO“-Platzhalter.
3. Keine vollständigen Builds während der Welle: Alle Worker teilen sich `build/`. Prüfe deinen Code nur mit der Selbstprüfung aus §2.5, Ausgaben gehen ins Temp-Verzeichnis. Link-Test und QEMU-Test laufen erst nach der Welle (§11).
4. C++ im Kernel: keine globalen Objekte mit Konstruktor, keine funktionslokalen `static` mit nichttrivialem Konstruktor, kein FPU/SSE, keine Exceptions, kein RTTI. Speicher kommt aus `new`, `kmalloc` oder dem PMM.
5. Texte, die der Kernel rendert, sind reines **ASCII**. Umlaute werden umschrieben (ae/oe/ue/ss), weil der Font nur 0x20–0x7E kann. Code-Kommentare schreibst du auf Englisch.
6. Rückfragen gibt es nicht. Bei Unklarheit wählst du die konservativste Lösung, die zur Spec passt, und notierst sie in `cr_<worker>.md`.
7. Am Ende berichtest du: die geänderten Dateien, die Ausgabe der Selbstprüfung und deine offenen CRs.

### 0.5 Hinweise zur Pipeline (für den Nutzer, nicht für Worker)

| ID | Befund | Empfehlung |
|---|---|---|
| P1 | `agent_pipeline.py` überschreibt diese Datei mit der End-Ausgabe des Architekten. Diese Datei **ist** diese End-Ausgabe. Der alte Fehler, bei dem eine Chat-Antwort in der Spec landete, ist damit behoben. | – |
| P2 | Die `WORKERS[...]["dir"]`-Angaben sind grob und überschneiden sich (z. B. `kernel` bei zwei Workern). | Maßgeblich ist §12.2. |
| P3 | `worker_template.md` verweist auf „Header aus `include/`“. Dieser Ordner ist leer. | Richtig ist `kernel/include/ttos/abi/` plus die Header aus §12.1. |
| P4 | Die veraltete `tasks.json` wird nur ersetzt, wenn der Orchestrator durchläuft. | Bricht der Orchestrator ab, die Datei vor `--resume` löschen. |
| P5 | Die Pipeline baut und testet nichts. | Nach der Welle `python scripts/build_iso.py --test` und `--test --stealth` ausführen (§11). |
| P6 | `build/*.o`, `build/ttos.elf` und `ttos-1.0.iso` sind in Git eingecheckt. | `build/` und `*.iso` in `.gitignore` aufnehmen (Entscheidung des Nutzers). |

---

## 1. Systemüberblick & Schnittstellen-Matrix

```text
Ring 3   /bin/<prog>.elf  (C11 + libttos, statisch, 0x400000)
            │  int 0x80  (§4.4, abi/syscall.h)                       Userspace-ABI (§10)
════════════╪══════════════════════════════════════════════════════════════════════════
Ring 0      ▼
         kernel/syscall   Dispatcher, User-Copy, FD-Tabelle, Prompt-Fluss    (sched_abi)
         kernel/proc      Scheduler, Prozesse, ELF-Loader, Consoles          (sched_abi)
         kernel/gui       Window-Server, Canvas, Widgets, Popups             (wm)
         kernel/apps      7 Dock-Apps als ui::App, Spotlight-Launcher       (shell_ui)
         kernel/fs        Vfs-Pfad-API (vfs.cpp) · Initrd (initrd.cpp)     (rust_drivers · sched_abi)
            │  extern "C"  (§8, abi/kernel_rust.h, Section A)
         rust_modules     TTFS v2 · Sandbox-Guard · Crypto                  (rust_drivers)
            │  extern "C"  (Section B)
         kernel/mm, drivers   PMM/VMM/AddressSpace, Heap, ATA, PIT, KBD, RTC  (kernel_core)
         kernel/arch/x86_64   GDT/TSS (kernel_core) · IDT, ISR-Stubs, Frame-Swap (sched_abi)
════════════════════════════════════════════════════════════════════════════════════════
Boot     Limine v8 → kmain (§3)                                              (kernel_core)
```

| Grenze | Mechanismus | Vertrag | Dateien |
|---|---|---|---|
| Limine → Kernel | Limine-Requests, `limine.conf` | §3 | `main.cpp`, `kernel/include/limine.h`, `boot/limine.conf` |
| ASM ↔ C++ | `extern "C"`, `InterruptFrame` | §4.1, §4.2 | `interrupts.asm`, `boot.asm`, `idt.*`, `gdt.*` |
| Kernel ↔ Ring 3 | `int 0x80`, C11-ABI-Header | §4.4, §4.5, §10 | `abi/{types,syscall,fs,proc,win,caps}.h`, `ttos.h` |
| C++ ↔ Rust | `extern "C"`, Daten als (ptr, len), Fehlercodes `TTOS_ERR_*` | §8 | `abi/kernel_rust.h`, `rust_modules/abi.rs` |
| C++ ↔ C++ (zwischen Workern) | FROZEN-C++-Header | §4.3, §5–§7 | `proc.hpp`, `address_space.hpp`, `initrd.hpp`, `vfs.hpp`, `wm.hpp`, `ui.hpp`, `registry.hpp`, `rtc.hpp`, `keyboard.hpp` |
| Build ↔ Userspace | Verzeichnis-Konvention, Initrd | §2.4 | `scripts/build_iso.py` |

**Welche Sprache wofür:**
- Assembly nur für Einsprungpunkte und Register-/Stack-Tausch.
- C++ für Kernel-Kern, Treiber, GUI und Apps.
- **Rust für alles, was nicht vertrauenswürdige Bytes parst oder verschlüsselt**: TTFS-Strukturen, Manifeste, Krypto, ab M6 auch Netzwerkpakete.
- C11 für Ring-3-Programme.

---

## 2. Build- & Toolchain-Vertrag

### 2.1 Kanonischer Build

`python scripts/build_iso.py` ist der **einzige** kanonische Build, unter Windows wie unter Linux. Das `Makefile` ruft nur noch `python3 scripts/build_iso.py` auf, mit denselben Optionen.

| Aufruf | Wirkung |
|---|---|
| `python scripts/build_iso.py` | baut Kernel, Rust, libttos, alle Programme, `initrd.tar` und `ttos-1.0.iso` |
| `… --run [--stealth]` | Build, dann QEMU interaktiv (§11.2) |
| `… --test [--stealth]` | Build, dann `build/ttos-test.iso`, dann QEMU headless, dann Marker-Prüfung (§11.3). Exit-Code 0 = bestanden. |
| `… --build-dir <pfad>` | alle Zwischen- und Ausgabedateien landen in `<pfad>` statt in `build/` |

Ausgaben: `build/ttos.elf`, `build/libttos_rust.a`, `build/user/<prog>.elf`, `build/initrd.tar`, `build/ttfs.img` (1 MiB, wird nur angelegt, wenn es fehlt, und **nie** überschrieben), `ttos-1.0.iso`. Mit `--test` zusätzlich `build/ttos-test.iso`, `build/ttfs-test.img` (bei jedem Lauf frisch genullt) und `build/serial-test.log`.

### 2.2 Flags

- **Kernel C++:** die bisherigen Flags aus `build_iso.py`, **zusätzlich** `-fno-threadsafe-statics -fcheck-new`. Include-Pfade: `-Ikernel/include -Ikernel`.
- **Rust:** die bisherigen `rustc`-Flags (ein Crate `rust_modules/lib.rs`, `staticlib`, `panic=abort`, `code-model=kernel`, `-sse,-sse2`). Kein Cargo, keine externen Crates in M5a.
- **Kernel-Link:** wie bisher. `kernel/linker.ld` bricht per `ASSERT` ab, wenn `.init_array`, `.ctors` oder `.fini_array` nicht leer sind.
- **Userspace C (C11):**
  - Compiler: `--target=x86_64-unknown-none-elf -std=c11 -O2 -g -Wall -Wextra -ffreestanding -fno-stack-protector -fno-pic -fno-pie -mcmodel=small -mno-80387 -mno-mmx -mno-sse -mno-sse2 -ffunction-sections -fdata-sections -Ikernel/include -Iuserspace/libttos/include`
  - `.S`-Dateien übersetzt `clang` mit dem integrierten Assembler (Userspace braucht kein NASM).
- **Userspace-Link:** `ld.lld -m elf_x86_64 -nostdlib -static -z max-page-size=0x1000 --gc-sections -T userspace/libttos/user.ld -e _start <libttos-Objekte> <Programm-Objekte> -o build/user/<name>.elf`

### 2.3 NASM-Subset für `kernel/**/*.asm` (Pflicht)

Ohne NASM wandelt `build_iso.py:nasm_to_gas()` die Dateien zeilenweise in GAS (`.intel_syntax noprefix`) um. Jede `.asm` muss deshalb **gleichzeitig gültiges NASM und nach der Umwandlung gültiges GAS** sein.

- **Erlaubt:**
  - Direktiven: `section .text|.rodata|.data|.bss`, `global sym`, `extern sym`, `align N`, `dq ausdruck`
  - globale Labels `name:` und lokale Labels `.name:`
  - Intel-Befehle mit Register- oder Speicheroperanden, deren Größe aus einem Register folgt, z. B. `mov rax, [rdi+8]`
  - `[rel sym]` (wird zu `[rip + sym]`) und Hex-Zahlen `0x..`
- **Verboten:**
  - Makros (`%macro`, `%define`, `%rep`), `equ`, `times`, `struc`
  - `db`, `dw`, `dd`, `resb` (nur `dq` ist erlaubt)
  - Größenangaben wie `byte`, `word`, `dword`, `qword` (stattdessen Register verwenden)
  - `$`, numerische lokale Labels, `;` innerhalb von Strings

### 2.4 Userspace-Konvention

| Quelle | Ziel in `initrd.tar` |
|---|---|
| `userspace/libttos/src/*.c, *.S` | wird in jedes Programm gelinkt |
| `userspace/apps/<name>/*.c` | `bin/<name>.elf` (`<name>` = `[a-z0-9_]{1,24}`) |
| `userspace/apps/<name>/app.manifest` | `bin/<name>.manifest` (optional, §9.2) |
| `userspace/share/**` | `share/**` |

Format von `initrd.tar`: POSIX-**ustar** (Python `tarfile`, `format=USTAR_FORMAT`). Pfade ohne führenden `/`. Verzeichnis-Einträge haben Typ `5` und ein abschließendes `/`, Dateien Typ `0`. `mtime=0`, `uid`/`gid` = 0. Die Reihenfolge ist sortiert, damit das Archiv reproduzierbar ist. Ein Unterordner von `userspace/apps/` ohne `.c`-Datei wird ignoriert.

### 2.5 Selbstprüfung pro Worker (schreibt nichts nach `build/`)

```text
C++   : "C:/Program Files/LLVM/bin/clang++.exe" <Kernel-Flags §2.2> -fsyntax-only <datei.cpp>
Header: Datei mit nur '#include "<header>"' anlegen und wie C++ prüfen. ABI-Header zusätzlich als C11:
        clang --target=x86_64-unknown-none-elf -std=c11 -ffreestanding -Ikernel/include -fsyntax-only
Rust  : rustc <Rust-Flags §2.2> --emit=metadata -o <TEMP>/ttos_rust.rmeta rust_modules/lib.rs
User C: clang <Userspace-Flags §2.2> -fsyntax-only <datei.c>
ASM   : python -c "import sys;sys.path.insert(0,'scripts');import build_iso as b;from pathlib import Path;b.nasm_to_gas(Path('<datei.asm>'),Path(r'<TEMP>/x.s'))"
        clang++ --target=x86_64-unknown-none-elf -c <TEMP>/x.s -o <TEMP>/x.o
```

---

## 3. Boot-Vertrag

### 3.1 Limine-Requests (Base Revision 2, Protokoll v8)

`kernel/include/limine.h` wird durch den offiziellen v8-Header ersetzt, eine Kopie von `build/limine/limine.h`. Die bestehenden Requests bleiben erhalten (Framebuffer, Memmap, Kernel-File/Cmdline, HHDM, Bootloader-Info). **Neu** kommt `limine_module_request` dazu (Revision 0).

Als Initrd gilt das erste Modul, dessen `path` auf `initrd.tar` endet. Fehlt es, loggt der Kernel `TTOS_INITRD_MISSING` und läuft ohne `/bin` und `/share` weiter.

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

Das ISO enthält `/boot/initrd.tar`, und zwar auf **beiden** ISO-Pfaden: über xorriso und über den Python-Writer.

Für die Test-ISO wird eine angepasste Kopie der Konfiguration erzeugt: `timeout: 0`, dazu `default_entry: 1` (normal) oder `2` (stealth), und an jede `cmdline` wird ` selftest=1` angehängt.

### 3.3 Kernel-Cmdline

Die Cmdline besteht aus Tokens, getrennt durch Leerzeichen:

| Token | Bedeutung |
|---|---|
| `mode=normal` / `mode=stealth` | Boot-Modus. Fehlt das Token, gilt `normal`. |
| `selftest=1` | startet `/bin/selftest.elf` |

Unbekannte Tokens werden ignoriert.

### 3.4 Boot-Reihenfolge in `kmain` (normativ)

| # | Schritt | Marker (Serial, Teilstring) |
|---|---|---|
| 1 | `Serial::init`, Prüfung der Limine-Revision, Cmdline parsen | – |
| 2 | `Gdt::init`, `Idt::init` (inklusive Gate 0x80, §4.2) | – |
| 3 | `Pmm::init`, `Vmm::init` (SMEP aktivieren, falls `CPUID.7.EBX[7]` gesetzt), `Heap::init` + Prüfung | – |
| 4 | `Rtc::init` (ein Fehlschlag ist nur eine Warnung) | – |
| 5 | `Initrd::init(module)` | `TTOS_INITRD_OK files=<n>` |
| 6 | `Ata::init(stealth)`, danach `Vfs::init(stealth)`. Liefert `Vfs::init` false, gibt es **keinen Halt**, nur eine Warnung. | `TTOS_TTFS_OK mode=<normal\|stealth> disk=<0\|1> unlocked=<0\|1>` |
| 7 | `ttsb_init()` | `TTOS_SANDBOX_OK` |
| 8 | `Framebuffer::init`, `Timer::init`, `Keyboard::init`, `Cursor::init` | – |
| 9 | `proc::init()` | `TTOS_SCHED_OK` (wird von proc geloggt) |
| 10 | `Compositor::init(stealth, heap_ok)` | `TTOS_WM_OK windows=16 apps=7` (wird von wm geloggt) |
| 11 | `Idt::enable_interrupts()` | `TTOS_BOOT_OK` |
| 12 | wenn `selftest=1`: `proc::boot_selftest()` | `TTOS_PROC_SPAWN pid=1 name=selftest`, danach `TTOS_USER_OK` |
| 13 | Hauptschleife (§3.5) | – |

### 3.5 Hauptschleife von pid 0

Die Schleife läuft endlos und wiederholt diese Schritte:

1. `Cursor::poll_and_update()`
2. Alle Tastatur-Events über `Keyboard::poll_event` abholen und an `Compositor::handle_key_event` übergeben.
3. `Compositor::tick_and_render()`
4. `proc::idle()` aufrufen. Das ersetzt das bisherige `hlt` und ist der **einzige** Safe-Point, siehe §4.3.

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
- Es gibt kein `swapgs` und keine FS/GS-Basis, Ring 3 hat kein TLS. Der Kernel braucht keine Per-CPU-Daten (nur eine CPU).

### 4.2 IDT & ISR-Stub-Vertrag (Grenze ASM ↔ C++, Owner sched_abi)

**`ttos::arch::InterruptFrame`** (FROZEN, `idt.hpp`), 176 Bytes:

| Offset | Felder (je 8 Byte) |
|---|---|
| 0x00 | r15, r14, r13, r12, r11, r10, r9, r8 |
| 0x40 | rbp, rdi, rsi, rdx, rcx, rbx, rax |
| 0x78 | vector, error_code |
| 0x88 | rip, cs, rflags, rsp, ss (von der CPU gepusht, im Long Mode immer inklusive SS:RSP) |

**Ablauf im Stub (normativ):**
1. Der Stub pusht `error_code`: entweder `0` oder den Wert der CPU.
2. Er pusht `vector`.
3. Er springt nach `isr_common_stub`.
4. Dort werden `rax` … `r15` gepusht, dann folgt `cld`.
5. `mov rdi, rsp` übergibt den Frame.
6. `call isr_dispatch`.
7. **`mov rsp, rax`**: Hier findet der Frame-Swap statt.
8. Alle Register werden gepoppt, dann folgen `add rsp, 16` und `iretq`.

**C++-Einsprung:**
```text
extern "C" ttos::arch::InterruptFrame* isr_dispatch(ttos::arch::InterruptFrame* frame);
```
Die Funktion gibt den Frame zurück, der fortgesetzt werden soll. Das ist entweder `frame` selbst oder der gespeicherte Frame eines anderen Tasks, der oben auf dessen Kernel-Stack liegt (bei pid 0: auf dem Limine-Boot-Stack).

**Gates:**

| Vektor | Ziel | Typ |
|---|---|---|
| 0–31 | Exceptions | 0x8E (Vektor 8 nutzt IST1) |
| 32–47 | IRQs | 0x8E |
| 0x80 | `isr_stub_128` (neues globales Label) | **0xEE** (DPL 3, Interrupt-Gate, also IF=0 im Kernel) |

**Reihenfolge in `isr_dispatch`:**
1. **Vektor < 32**, unterschieden nach der Herkunft:
   - Aus Ring 3 (`cs & 3 == 3`): Der Prozess wird beendet (Exit-Codes in §10.4). Log: `TTOS_PROC_FAULT pid=<n> vec=<v> rip=0x<hex> addr=0x<cr2>`. Danach Scheduler.
   - Aus Ring 0: `TTOS_PANIC vec=<v> rip=…`, Registerdump, `arch_halt`.
2. **IRQ:** Prüfung auf Spurious-IRQ, dann der Handler, dann EOI, dann der Scheduler-Hook.
3. **0x80:** Syscall-Dispatcher, dann der Scheduler-Hook.

**ASM-Exporte:**
- In `interrupts.asm` (sched_abi): `gdt_load`, `tss_load`, `idt_load`, `isr_stub_table[48]`, `isr_stub_128`. `gdt_load` und `tss_load` ruft `gdt.cpp` von kernel_core auf. Signatur und Verhalten bleiben unverändert.
- In `boot.asm` (kernel_core): `arch_halt`, `arch_pause`, `arch_enable_sse`. `arch_enable_sse` darf in M5a **nicht** aufgerufen werden.

**IRQ-Handler** (registriert über `Idt::register_irq_handler`):
- laufen mit IF=0 und sind kurz
- verändern nur ihre eigenen Ringpuffer und Zähler
- rufen **nie** `proc`, `Wm`, `Vfs`, Rust, `kmalloc` oder `new` auf

### 4.3 Ausführungsmodell (normativ, zitiert von `proc.hpp` und `kernel_rust.h`)

- **E1 Hardware:** Eine CPU, 8259-PIC, PIT mit 1 kHz. Es gibt kein SMP und keinen APIC.
- **E2 pid 0:** pid 0 ist der Boot-Kontext. Er umfasst `kmain`-Schleife, Compositor, Built-in-Apps und alle Aufrufe von `Vfs` und Rust aus der GUI. pid 0 läuft in Ring 0 auf dem Limine-Stack, mit dem Kernel-PML4.
- **E3 User-Tasks:** Jeder User-Task hat einen eigenen Adressraum (§5.1) und einen 16-KiB-Kernel-Stack (4 PMM-Seiten, Zugriff über HHDM). Pro Prozess gibt es genau einen Thread.
- **E4 Wechselpunkte:** Tasks wechseln **nur** beim Rücksprung aus einem IRQ oder Syscall, über den Frame-Swap aus §4.2.
  - pid 0 wird **ausschließlich** innerhalb von `proc::idle()` verdrängt. `idle()` setzt das Flag `idle_safe`, führt `sti; hlt` aus und löscht das Flag nach der Rückkehr.
  - Unterbricht ein IRQ pid 0 außerhalb dieses Safe-Points, erhöht der Scheduler nur Zähler und gibt denselben Frame zurück.
- **E5 Gegenseitiger Ausschluss:** User-Code und Syscalls laufen nur, während pid 0 in `idle()` geparkt ist. Code von pid 0 und Syscall-Code überlappen sich also **nie**. Syscalls laufen mit IF=0.
  - Folge: Kernel-Tabellen (proc, Wm, Heap, Vfs, Rust-State) brauchen **keine Locks**.
  - Einzige Ausnahme sind IRQ-Handler (E10).
  - Kein Kernel-Code darf diese Invariante aufweichen. Verboten sind insbesondere `sti` außerhalb von `idle()` im Syscall-Pfad und Kernel-Threads.
- **E6 Scheduling-Politik** (Hook nach jedem IRQ und Syscall, Owner sched_abi):
  1. Der Frame des aktuellen Tasks wird gesichert.
  2. pid 0 wird gewählt, wenn es in `idle()` steht **und** mindestens eine dieser Bedingungen gilt:
     - seit dem letzten Lauf von pid 0 kam ein Tastatur- oder Maus-IRQ (IRQ1/IRQ12),
     - pid 0 lief seit ≥ 16 ms nicht mehr,
     - kein User-Task ist READY.
  3. Sonst läuft der aktuelle User-Task weiter, solange er READY ist und seine Zeitscheibe (< `TIMESLICE_MS` = 10) nicht verbraucht hat.
  4. Sonst kommt der nächste READY-User-Task per Round-Robin dran. Vorher werden Tasks geweckt, deren `retry_at` erreicht ist.
  5. Gibt es keinen solchen Task, läuft pid 0.

  Zur Abrechnung: Jeder Timer-Tick zählt auf den laufenden Task. Steht pid 0 in `idle()` und läuft kein User-Task, zählt er auf `idle_ticks`.
- **E7 Blockieren = Neustart:** Kann ein Syscall nicht sofort fertig werden (Liste in §4.4, Spalte „Blockiert“), gilt:
  - Der Dispatcher setzt `frame->rip -= 2` (Länge von `int 0x80` = `CD 80`) und lässt `rax` gleich der Syscall-Nummer.
  - Der Task wird BLOCKED mit `retry_at = now + min(10 ms, Restzeit)`. Ereignisquellen dürfen ihn früher wecken.
  - Pro Task gibt es einen Neustart-Kontext `{nr, rip, start_ms, deadline_ms, prompt_id, prompt_cap}`. Passen `nr` oder `rip` beim Wiedereintritt nicht mehr, wird er verworfen.
  - Timeouts zählen ab dem **ersten** Eintritt.
- **E8 Abbau beim Ende eines Prozesses** (EXIT, KILL, FAULT), in genau dieser Reihenfolge:
  1. Der Task wird ZOMBIE und kommt aus der Run-Queue.
  2. Ist er der aktuelle Task: `as_activate(nullptr)`.
  3. FDs schließen: Bei EXIT werden geänderte Puffer zurückgeschrieben, bei KILL und FAULT verworfen.
  4. `as_destroy(as)`.
  5. `Wm::proc_exited(pid)`: Fenster und Surfaces freigeben, offene Prompts ablehnen.
  6. `ttsb_proc_unregister(pid)`.
  7. `console_release`.
  8. Kinder an pid 0 umhängen.
  9. Log: `TTOS_PROC_EXIT pid=<n> code=<c>`.

  Den Kernel-Stack gibt erst das Abräumen frei, nie während auf ihm noch Code läuft. Abgeräumt wird über `WAIT` des Elternprozesses, über `poll_exit` (wenn der Elternprozess pid 0 ist) oder automatisch nach 60 s (ebenfalls bei Elternprozess pid 0).
- **E9 CR3/TSS:** Vor dem Wechsel zu einem User-Task: `as_activate(task->as)` und `Gdt::set_kernel_stack(task->kstack_top)`. Vor dem Wechsel zu pid 0: `as_activate(nullptr)`.
- **E10 IRQ-Kontext:** IRQ-Handler laufen auch zwischen pid-0-Code und Syscalls und gelten deshalb als **nebenläufig**. Daten, die sie teilen, sind ausschließlich SPSC-Ringpuffer (Tastatur, Maus) oder monotone Zähler (`Timer::ticks`).
- **E11 Dauer von Syscalls:** Ein Syscall darf keine unbeschränkte Schleife enthalten. Die längste erlaubte Operation ist eine TTFS-Datei mit 48 KiB.

### 4.4 Syscall-ABI (Grenze Kernel ↔ Ring 3, `abi/syscall.h` FROZEN)

**Konvention:**
- Aufruf über `int 0x80`.
- `rax` = Nummer, Argumente in `rdi, rsi, rdx, r10, r8, r9`.
- Rückgabe in `rax`: ≥ 0 bei Erfolg, `TTOS_ERR_*` bei Fehler.
- Alle anderen Register bleiben erhalten.
- Relative Pfade gelten relativ zu `/home`. Es gibt kein `chdir`.

**Legende:**
- **Cap**: benötigte Capability, geprüft vor der Aktion (§9.4). `read`/`write` bedeutet: Die Capability ergibt sich aus `ttsb_cap_for_path(normalisierter Pfad, write)`.
- **Blockiert**: „ja“ = kann warten. „Prompt“ = kann nur wegen eines Berechtigungs-Popups warten. „–“ = blockiert nie.

| Nr | Syscall | Cap | Blockiert | Semantik / Fehler |
|---|---|---|---|---|
| 0 | `EXIT(code)` | – | – | E8 (Puffer werden zurückgeschrieben). Kehrt nie zurück. |
| 1 | `YIELD()` | – | – | gibt die Zeitscheibe ab → 0 |
| 2 | `SLEEP_MS(ms)` | – | ja | wartet, bis `uptime ≥ Start+ms`. `ms > 3 600 000` → `INVAL`, `ms = 0` wirkt wie YIELD. → 0 |
| 3 | `GETPID()` | – | – | pid |
| 4 | `UPTIME_MS()` | – | – | ms seit Boot |
| 5 | `WRITE(fd,buf,len)` | fd 1/2: CONSOLE | ja (Console voll) | fd 1/2 mit Console: schreibt ≥ 1 Byte in den Console-Ring. Ohne Console: Serial-Zeilen mit Präfix `[pid N] `. fd ≥ 3: in den Puffer ab Offset, nur mit `O_WRITE` (sonst `BADF`), über `FILE_MAX` hinaus → `TOOBIG`. fd 0 → `BADF`. |
| 6 | `READ(fd,buf,len)` | fd 0: CONSOLE | ja (keine Eingabe) | fd 0: gibt ≥ 1 vorhandenes Byte zurück, 0 bei EOF (`console_in_closed` und leer) oder ohne Console. fd ≥ 3: ab Offset, 0 = EOF, nur mit `O_READ`. fd 1/2 → `BADF`. |
| 7 | `OPEN(path,len,flags)` | read / write¹ | Prompt | Pfad normalisiert (§5.4). `READ` und/oder `WRITE` ist Pflicht (sonst `INVAL`). `CREATE` legt an (der Parent muss existieren). `TRUNC` leert. `APPEND` setzt den Offset ans Ende. Verzeichnis → `ISDIR`. Datei > `FILE_MAX` → `TOOBIG`. Die Datei wird ganz in einen Kernel-Puffer gelesen. → fd 3…15, sonst `LIMIT`. |
| 8 | `CLOSE(fd)` | – | – | ein geänderter Puffer wird mit `Vfs::write_all` zurückgeschrieben. Dessen Fehler kommt zurück, der fd ist trotzdem frei. fd 0–2 → 0 (No-op). |
| 9 | `STAT(path,len,out)` | read | Prompt | `ttos_stat_t` (aus `VfsStat`: `size`, `inode`, `perms`, `type`, `read_only`) |
| 10 | `READDIR(path,len,out,max,start)` | read | Prompt | Einträge ab Index `start` in der Sortierung von §5.4. `max ≤ 64` pro Aufruf. → Anzahl (0 = Ende). |
| 11 | `MKDIR(path,len)` | write | Prompt | `EXIST`, `NOENT` (Parent fehlt), `ROFS` |
| 12 | `UNLINK(path,len)` | write | Prompt | Datei oder leeres Verzeichnis. Geschützt → `PERM`, nicht leer → `NOTEMPTY`. |
| 13 | `RENAME(from,flen,to,tlen)` | write (beide Pfade) | Prompt | Das Ziel darf nicht existieren (`EXIST`). |
| 14 | `MMAP_ANON(len)` | – | – | auf 4 KiB aufgerundet, RW+NX, genullt. Insgesamt ≤ `USER_MMAP_LIMIT`, sonst `NOMEM`. → User-VA |
| 15 | `SPAWN(path,len,args,alen)` | PROC | Prompt | `args ≤ 255` Byte, durch Leerzeichen getrennt, ≤ 15 Argumente, keine Quotes. Das Kind erbt die Console des Aufrufers, Parent ist der Aufrufer. → pid. Fehler: `NOEXEC`, `NOENT`, `LIMIT`. |
| 16 | `WAIT(pid,status*,flags)` | – | ja | nur direkte Kinder (sonst `SRCH`). `WAIT_NOHANG` → `AGAIN`. Schreibt den Exit-Code (wenn `status ≠ NULL`) und räumt den Prozess ab. → pid |
| 17 | `KILL(pid)` | PROC | Prompt | nur direkte Kinder (sonst `PERM`). → 0 |
| 18 | `PROC_LIST(out,max)` | SYSINFO | – | `ttos_proc_info_t[]`, pid 0 zuerst (`name "kernel"`, `is_kernel=1`). → Anzahl |
| 19 | `SYSINFO(out)` | SYSINFO | – | `ttos_sysinfo_t` (Quellen: `Pmm`, `Heap`, `proc`, `Framebuffer`, `Vfs::stats()`, `Wm::is_dark()`) |
| 20 | `WIN_CREATE(desc,info)` | GUI | – | §6.5. Mehr als `TTOS_WIN_MAX_PER_PROC` → `LIMIT`. → Handle ≥ 1 |
| 21 | `WIN_PRESENT(h,dirty\|NULL)` | GUI | – | markiert den Bereich als beschädigt → 0. Fremdes oder ungültiges Handle → `BADF`. |
| 22 | `WIN_POLL(h,ev,timeout_ms)` | GUI | ja (bei `timeout ≠ 0`) | 1 = Event geliefert, 0 = Timeout oder kein Event |
| 23 | `WIN_DESTROY(h)` | GUI | – | entfernt die Surface aus dem Adressraum, dann `Wm::uwin_destroy` → 0 |
| 24 | `WIN_SET_TITLE(h,title,len)` | GUI | – | über 55 Byte wird gekürzt → 0 |
| 25 | `CAP_REQUEST(cap)` | – | Prompt | genau ein definiertes Bit (sonst `INVAL`) → 1 oder `PERM` |
| 26 | `LOG(msg,len)` | – | – | Serial `[TTOS][USER] [pid N] <msg>`, über 256 Byte wird gekürzt → 0 |
| ≥ 27 | – | – | – | `NOSYS` |

¹ Bei `OPEN` gilt `write`, sobald `flags` eines von `WRITE`, `CREATE`, `TRUNC` oder `APPEND` enthält.

**Weitere Regeln:**
- Pro Prozess gibt es `TTOS_FD_MAX` = 16 FDs. 0–2 sind Console bzw. Serial.
- Jeder FD ≥ 3 besitzt einen eigenen Puffer (`kmalloc`, ≤ `FILE_MAX`), seinen Offset, seine Flags, ein Dirty-Bit und den normalisierten Pfad.
- Der Puffer wird beim Freigeben genullt (Secure-Free des Heaps).

### 4.5 Grenze Kernel ↔ User: Speicherzugriffe

1. Jeder User-Zeiger wird **vor** dem Zugriff geprüft: `as_is_user_range(as_current(), ptr, len, write)`, sonst `TTOS_ERR_FAULT`. Bei `len == 0` ist jeder Zeiger erlaubt.
2. Eingaben werden **genau einmal** in Kernel-Puffer kopiert. Danach arbeitet der Kernel nur noch mit der Kopie (Schutz gegen TOCTOU).
3. Strings kommen als (ptr, len):
   - `len > TTOS_PATH_MAX-1` → `NAMETOOLONG`
   - eingebettetes NUL → `INVAL`
4. Ausgabe-Structs werden erst nach Erfolg geschrieben, und zwar vollständig, inklusive genullter Padding-Felder.
5. Kernel-Stack-Budget pro Syscall: ≤ 2 KiB lokal. Größere Puffer kommen vom Heap.

---

## 5. Speicher, Initrd, VFS, TTFS, Treiber

### 5.1 Speicher & Adressräume (`address_space.hpp` FROZEN, Owner kernel_core)

- `Pmm`, `Vmm` und `Heap` behalten ihre bisherigen öffentlichen APIs unverändert.

**User-Layout (untere Hälfte):**

| Bereich | Adresse | Größe | Rechte |
|---|---|---|---|
| ELF-Image | ab `0x400000` | ≤ 16 MiB | je Segment R, RX oder RW (W^X) |
| Anonymer Speicher | `0x1000_0000_0000` + Bump | ≤ 256 MiB | RW+NX |
| Fenster-Surfaces | `0x2000_0000_0000` + Slot · 16 MiB | Slot 0–3 | RW+NX, nicht dem Adressraum gehörend |
| Stack | `USER_STACK_TOP` − 64 KiB bis `USER_STACK_TOP` | 64 KiB | RW+NX, darunter eine ungemappte Guard-Page |

**Semantik der `as_*`-Funktionen:**
- `as_map_anon` liefert genullte Frames, die dem Adressraum gehören.
- `AS_WRITE|AS_EXEC` → `false` (W^X).
- NX wird gesetzt, wenn `Vmm::nx_enabled()` gilt.
- `as_unmap` nullt eigene Frames, bevor es sie freigibt.
- `as_destroy` gibt eigene Frames und alle Page-Tables frei, aber **keine** Frames aus `as_map_phys`.
- `as_activate` gleicht die PML4-Einträge 256–511 mit dem Kernel-PML4 ab.
- `as_is_user_range` prüft Present, User und (bei `write`) Writable für jede Seite und `va+len ≤ USER_SPACE_END`, ohne Überlauf.

### 5.2 Initrd (`initrd.hpp` FROZEN, Owner sched_abi)

- USTAR wird gelesen über `name` + `prefix`, Typ `0` bzw. `\0` als Datei, `5` als Verzeichnis. Andere Typen werden ignoriert.
- Maximal 256 Einträge. Fehlende Eltern-Verzeichnisse werden ergänzt.
- `data` zeigt in das Modul (HHDM, nur lesbar). Der Modulspeicher gehört nicht dem PMM.
- Top-Level-Verzeichnisse der Initrd (in M5a `bin` und `share`) blenden gleichnamige TTFS-Pfade aus.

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
   - Ergebnis: absolut, ohne `/` am Ende (außer bei `/`).
   - Leerer Pfad → `INVAL`. Zu lang → `NAMETOOLONG`. Eine Komponente > 63 → `NAMETOOLONG`.
2. **Routing:** Ist die erste Komponente ein Top-Level-Verzeichnis der Initrd, geht der Zugriff an die Initrd. Sonst geht er an TTFS. Die **einzige** C++-Datei, die `ttfs_rust_*` aufruft, ist `kernel/fs/vfs.cpp`.
3. **Initrd-Einträge:**
   - nur lesbar: Schreiboperationen → `ROFS`
   - `stat` liefert `read_only=1`, `in_initrd=1`, `inode_id=0`, `perms=USER_READ`
4. **TTFS gesperrt:** TTFS-Pfade → `LOCKED`. `stat("/")` gelingt immer. `list("/")` liefert dann nur die Initrd-Verzeichnisse und `OK`.
5. **`list`:**
   - Verzeichnisse zuerst, dann nach Name, ohne Groß-/Kleinschreibung.
   - `/` vereint den TTFS-Root mit den Initrd-Verzeichnissen (bei gleichem Namen gewinnt die Initrd).
   - Ist `max` zu klein: `out_count = max`, Rückgabe `OK` (abgeschnitten).
6. **`read_all`:** Ist die Datei größer als `cap` → `TOOBIG`. Bei `cap > Länge` wird NUL angehängt.
7. **`write_all`:**
   - Existiert die Datei, wird sie mit `ttfs_rust_overwrite` ersetzt.
   - Sonst wird sie im Parent angelegt, mit `FILE` und `USER_READ|USER_WRITE`, unter `/home/vault` zusätzlich `VAULT_ENC`.
   - Der Parent muss existieren (sonst `NOENT`).
8. **`append`:** `read_all` + `write_all`, insgesamt ≤ `FILE_MAX` (sonst `TOOBIG`).
9. **`mkdir`:** `EXIST`, `NOENT`.
10. **`remove`:** Datei oder leeres Verzeichnis, geschützte Pfade → `PERM`.
11. **`rename`:** Quelle in der Initrd → `ROFS`, Ziel existiert → `EXIST`, Verzeichnis in den eigenen Teilbaum verschieben → `INVAL`.
12. **`copy`:** nur Dateien. Die Quelle darf in der Initrd oder in TTFS liegen. Das Ziel wird wie bei `write_all` angelegt oder überschrieben.
13. **`initrd_file`:** Zugriff ohne Kopie für den ELF-Loader.
14. **`change_password`:** reicht an `ttfs_rust_change_password` durch.
15. **`strerror`:** liefert für jeden `TTOS_ERR_*` einen deutschen Text in ASCII, z. B. `"Zugriff verweigert"` oder `"Datei existiert nicht"`. Unbekannte Codes → `"Unbekannter Fehler"`.
16. Die alte Inode-API (`lookup_path`, `list_dir`, `read_file`, `write_file`, `stats`, `unlock`, `lock`, `is_unlocked`, `init`) bleibt unverändert, mit neuen Semantiken gemäß §8. Neuer Code nutzt nur die Pfad-API.

### 5.5 TTFS v2 (Owner rust_drivers): Format & Semantik

**Warum v2:** In v1 ist die Nonce gleich der Blocknummer. Sobald ein Volume persistent ist, verschlüsselt jedes erneute Schreiben eines Blocks mit demselben Schlüssel und derselben Nonce. Bei ChaCha20-Poly1305 ist das ein Totalverlust: Die Plaintext-XORs werden sichtbar, und Tags lassen sich fälschen. Bisher gibt es keine persistenten v1-Volumes, weil v1 bei jedem Boot formatiert. Ein Formatwechsel kostet also nichts.

**Layout (Blöcke à 4 KiB, insgesamt 256 = `Ata::BLOCK_COUNT`):**

| Block | Inhalt |
|---|---|
| 0 | Superblock, Klartext |
| 1 | Freispeicher-Bitmap |
| 2–5 | Inode-Tabelle (64 × 256 B) |
| 6 | Journal (reserviert, in M5a unbenutzt) |
| 7–8 | Tag-Tabelle, Klartext: 256 Einträge à 32 B `{tag[16], gen u64 LE, reserved[8]}` |
| 9–255 | Daten (247 Blöcke) |

**Superblock v2:**
- Die Offsets aus `docs/TTFS_SPEC.md` gelten weiter.
- `version = 2`.
- Zusätzliche Felder:

| Offset | Feld |
|---|---|
| `0x88` | `kdf_id u32` (1 = PBKDF2-HMAC-SHA256) |
| `0x8C` | `kdf_iterations u32` (Standard 20 000) |
| `0x90` | `tag_table_start u64` (= 7) |
| `0x98` | `tag_table_blocks u64` (= 2) |
| `0xA0` | `data_start u64` (= 9) |
| `0xA8` | `sb_digest[32]` = SHA-256 über Bytes `0x00..0xA8` |

**Kryptografie:**
- Die Nonce eines Blocks ist `block_idx (u32 LE) ‖ gen (u64 LE)`. `gen` ist ein Schreibzähler für das ganze Volume. Beim Mount wird er auf `max(gen der Tag-Tabelle) + 1024` gesetzt, danach bei jedem Blockschreiben erhöht.
- AAD = `block_idx` als u64 LE.
- KEK = PBKDF2-HMAC-SHA256(Passwort, `kdf_salt`, `kdf_iterations`, 32 B).
- Der VMK wird mit KEK und `master_nonce[0..12]` gewrappt (AEAD). Bei jedem Rewrap gibt es eine neue zufällige `master_nonce`.
- Zufall: RDRAND, falls vorhanden. Sonst ein ChaCha20-DRBG, geseedet aus TSC-Jitter, Salt und Uptime.

**Mount-Semantik von `ttfs_rust_init`:**

| Fall | Verhalten |
|---|---|
| Stealth | immer frisch formatiert, zufälliger VMK, sofort entsperrt, ausschließlich auf der RAM-Disk |
| Normal: Block 0 komplett null oder ohne Magic | wird formatiert, Standard-Passwort `"ttos"`, Log `TTOS_TTFS_FORMAT reason=empty`, danach gesperrt |
| Normal: Magic ok, `version=2`, Digest ok | Mount, gesperrt |
| Normal: sonst (v1, Digest falsch) | **nicht** formatieren. Log `TTOS_TTFS_CORRUPT`. Das Volume gilt als nicht verfügbar: Unlock scheitert, alle Operationen → `IO`. Rückgabe trotzdem `true`. |

`false` kommt nur zurück, wenn das Blockgerät fehlt.

**Weitere Semantik:**
- `ttfs_rust_lock` nullt den VMK.
- `ttfs_rust_unlink` überschreibt freigegebene Blöcke verschlüsselt mit Nullen, bevor es die Bitmap freigibt (sicheres Löschen).
- Zeitstempel sind in M5a `0`.
- Grenzen: 64 Inodes, 12 direkte Blöcke pro Datei, also ≤ 48 KiB. Es gibt keine indirekten Blöcke und keine Absturzkonsistenz (bekannte Einschränkung).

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
| 1C | ENTER (Ziffernblock) |
| 1D | rechte Strg-Taste (→ `ctrl`) |
| 38 | **AltGr** |

- **F-Tasten:** F1–F10 = 3B–44, F11 = 57, F12 = 58.
- **AltGr im DE-Layout:** Die Taste setzt **nicht** `alt`. Sie erzeugt diese Zeichen:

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

  Das ist Pflicht, damit sich in TT-Code und TT-Term programmieren lässt.
- **Auto-Repeat:** Typematic-Wiederholungen erzeugen weitere `pressed=true`-Events. Break-Codes erzeugen `pressed=false`.
- **Strg:** Solange Strg gedrückt ist, ist `ch` der ungeshiftete Kleinbuchstabe der Taste.
- **Spezialtasten:** Bei ihnen ist `ch = 0`.
- **Nur ASCII:** `ch` liegt immer in 0x20–0x7E oder ist 0. Umlaut-Tasten liefern 0.

### 5.7 RTC, Timer, ATA

- **`Rtc::now`:** konsistent gelesen (Update-in-Progress beachtet, zweimal lesen und vergleichen, BCD und 12h werden umgerechnet). QEMU läuft mit `-rtc base=localtime`.
- **Timer:** unverändert, `Timer::ticks()` und `uptime_ms()` sind die Zeitquellen.
- **ATA:** unverändert. Persistenz braucht `-M pc` und ein IDE-Primary-Master-Image (§11.2). Bei `q35` gibt es keine Legacy-IDE-Ports, dann fällt der Treiber auf die RAM-Disk zurück.

---

## 6. Window-Server & TT-UI (Kernel-Toolkit, Owner wm)

### 6.1 Komponenten

| Komponente | Aufgabe |
|---|---|
| `Compositor` | Pixel-Pipeline, Dirty-Rects, Dekorationen, Top-Bar, Dock, Overlays |
| `Wm` (FROZEN-Fassade) | API für alle anderen Worker |
| `ui.hpp` (FROZEN) | Basisklasse `App`, `Canvas`, Widgets, Text-Modelle |

Die öffentliche API, die `main.cpp` nutzt, bleibt stabil:
- `Compositor::init`, `handle_key_event`, `tick_and_render`
- `Framebuffer::init`, `width`, `height`, `bpp`, `pitch`
- `Cursor::init`, `poll_and_update`

Die bisher hart kodierten App-Inhalte (`draw_window_content`, die Files-Logik, `AppId`) **entfallen** aus dem Compositor. Sie ziehen nach `kernel/apps/` um (shell_ui).

### 6.2 Fenstermodell

- Höchstens `Wm::MAX_WINDOWS` = 16 Fenster. IDs sind global eindeutig, ≥ 1, und werden nicht wiederverwendet.
- Zwei Arten von Fenstern:
  - **Built-in-Fenster:** Sie hosten eine `App`. Pro `app_id` gibt es höchstens eine Instanz. Die Größe kommt aus der Registry. Mindestgröße des Inhalts: 320×200. Resize über einen 12×12-Griff unten rechts.
  - **User-Fenster:** Sie hosten eine Surface (§6.5) und haben eine feste Größe.
- Dekorationen zeichnet immer der Kernel: Titelleiste 36 px, Ampel-Buttons (Schließen, Minimieren, Maximieren), Schatten, Radius 10. Maximieren füllt den Bereich zwischen Top-Bar und Dock. User-Fenster lassen sich nur minimieren und schließen.
- Ein Klick in ein Fenster holt es nach vorn und gibt ihm den Fokus.

**Lebenszyklus einer App:**
1. `launch` → `AppInfo.create()`
2. Fenster anlegen
3. `on_create(win)`
4. `paint`
5. Beim Schließen: `on_close_request()`. Liefert die App `true`, wird das Fenster entfernt und das App-Objekt per `delete` freigegeben. `Window::close()` wird bis zum Ende des laufenden Callbacks aufgeschoben.

### 6.3 Rendering

- Höchstens 60 FPS (`Timer::consume_frame_tick`).
- Pro Frame wird die Vereinigung aller beschädigten Bereiche neu gezeichnet. `App::paint` zeichnet immer den ganzen Inhalt, der `Canvas` schneidet auf Inhalt ∩ Schaden zu.
- `on_tick` kommt alle 100 ms an jedes Fenster.
- User-Surfaces liest der Compositor beim Rendern direkt über die HHDM, ohne Kopie. Tearing ist in M5a erlaubt.

### 6.4 Globale Shortcuts & Eingabe-Routing (normativ)

| Taste | Aktion |
|---|---|
| `Alt+Space` | Spotlight ein/aus |
| `Alt+Tab` | Fokus zum nächsten nicht minimierten Fenster |
| `Alt+F4` | Schließ-Anfrage an das fokussierte Fenster |
| `Ctrl+Alt+T` | `Wm::launch("term")` |
| `F2` | Theme hell/dunkel (bestehendes Verhalten) |
| `Esc` | schließt Spotlight oder Systemmenü, **nur** wenn eines davon offen ist |

F1 ist **nicht** mehr global belegt.

**Priorität** (von oben nach unten):
1. Berechtigungs-Popup: Es nimmt nur `Esc` an (= Ablehnen) und Mausklicks.
2. Unlock-Dialog
3. Spotlight
4. globale Shortcuts
5. fokussiertes Fenster: `App::on_key` bekommt nur `pressed`-Events. Ein User-Fenster bekommt `TTOS_EV_KEY_DOWN`.

**Maus:**
- Events gehen an das Fenster unter dem Cursor.
- Ein Drag, der im Inhalt beginnt, bleibt beim Fenster, bis die Taste losgelassen wird.
- Doppelklick: ≤ 400 ms und ≤ 4 px.
- Mausrad: IntelliMouse-Handshake (Sample-Rate 200, 100, 80, dann ID 3 prüfen). Klappt der Handshake nicht, gibt es keine `WHEEL`-Events.

### 6.5 User-Fenster (Vertrag mit sched_abi)

`WIN_CREATE` läuft so ab:
1. `Wm::uwin_create(pid, desc, &phys, &pages, &info)`:
   - Die Größe wird auf `TTOS_WIN_MIN/MAX` geklemmt.
   - `stride_px = width`.
   - Die Surface ist physisch zusammenhängend (`Pmm::alloc_pages`) und genullt.
2. Die Syscall-Schicht wählt einen freien Slot (0–3) des Prozesses und ruft `as_map_phys(as, USER_SURFACE_BASE + slot·USER_SURFACE_SLOT, phys, pages, AS_WRITE)` auf.
3. Sie setzt `info.surface` und kopiert `info` zum User.
4. Schlägt das Mapping fehl, folgt `Wm::uwin_destroy`, Rückgabe `NOMEM`.

**Events:**
- Pro Fenster gibt es einen Ring mit `TTOS_WIN_EVENT_QUEUE` = 64 Einträgen.
- Folgen zwei `MOUSE_MOVE` direkt aufeinander, werden sie zusammengefasst (das letzte ersetzt das vorige).
- Ist der Ring voll, fällt das **älteste** Event weg.
- Koordinaten sind relativ zum Inhalt.
- `FOCUS_IN/OUT` beim Fokuswechsel.
- `REDRAW` nach einem Theme-Wechsel und nach dem Wiederherstellen aus dem Dock.

**Schließen:** Ein Klick auf Schließen erzeugt `TTOS_EV_CLOSE`. Existiert das Fenster 5 s später noch, ruft wm `proc::kill(owner)` auf.

**Zuständigkeiten beim Abbau:**
- `uwin_destroy` gibt die Surface frei. Die Syscall-Schicht hat das Mapping vorher entfernt.
- `proc_exited` räumt alles ab, was zur pid gehört.

Die Startposition neuer Fenster ist kaskadiert ab (120, 80) in Schritten von +28 px.

### 6.6 Berechtigungs-Popups (Vertrag mit sched_abi und rust_drivers)

- `prompt_open(pid, name, cap)` stellt ein Popup in eine FIFO-Warteschlange (≤ 8 Einträge, sonst `TTOS_ERR_LIMIT`) und gibt die Prompt-ID zurück.
- Angezeigt wird immer nur ein Popup: modal, mittig, immer oberste Ebene. Inhalt:

```text
<name> (PID <n>) moechte:
<ttsb_cap_describe(cap)>
Berechtigung: <ttsb_cap_keyword(cap)>      Automatisch abgelehnt in <s> s
[ Ablehnen ]  [ Erlauben ]
```

- **Erlauben geht nur per Mausklick.** `Esc` lehnt ab, `Enter` wird ignoriert. So kann ein Tastendruck nicht versehentlich etwas freigeben.
- Nach `TTOS_PROMPT_TIMEOUT_MS` (30 s) gilt das Popup als abgelehnt. Stirbt der Prozess, ebenfalls.
- `prompt_state` liefert 0 (offen), 1 (erlaubt) oder 2 (abgelehnt). Ein endgültiger Zustand wird genau einmal ausgeliefert und danach freigegeben.
- Log: `TTOS_PROMPT pid=<n> cap=<kw> result=<allow|deny|timeout>`.

### 6.7 Top-Bar, Dock, Overlays

- **Top-Bar (28 px):**
  - Links: das `[TT]`-Menü mit „Ueber TTOS“, „TT-Settings“, „Theme wechseln“ und „TTFS sperren“ (`Vfs::lock`). Daneben der Titel des fokussierten Fensters.
  - Rechts:
    - das Badge `STEALTH: RAM-ONLY` (violett) oder `TTFS: gesperrt` bzw. `TTFS: offen`
    - `FW: --` in Grau (Platzhalter bis M6)
    - die Schaltfläche `[AI]`, die `open_spotlight(nullptr)` aufruft
    - die Uhr `HH:MM` aus `Rtc` (Fallback: Uptime)
- **Dock:** Registry-Reihenfolge (§7.1), Glyphe und Farbe aus `AppInfo`, ein Punkt unter laufenden Apps. Ein Klick ruft `launch` auf und stellt ein minimiertes Fenster wieder her.
- **Spotlight:**
  - Ein `LineEdit` liefert bei jeder Änderung bis zu 8 Treffer über `apps::launcher_query`.
  - ↑/↓ wählt aus, `Enter` ruft `launcher_activate` auf, `Esc` schließt.
- **Toasts:** Wm::notify, oben rechts, 3 s, höchstens 4 gestapelt.
- **Unlock-Dialog:** Er erscheint beim Boot, wenn TTFS gesperrt ist, und auf Anfrage über `show_unlock_dialog`. Das Passwortfeld wird nach Gebrauch genullt.

---

## 7. Apps

### 7.1 Registry & Dock-Reihenfolge (`registry.hpp` FROZEN, Owner shell_ui)

| Index | `id` | Titel | Glyphe | Standardgröße | Erweiterungen |
|---|---|---|---|---|---|
| 0 | `term` | TT-Term | `>_` | 720×440 | `ttsh` |
| 1 | `code` | TT-Code | `{}` | 820×540 | `txt py js ts c h cpp hpp rs md cfg conf ttsh` |
| 2 | `files` | TT-Files | `[]` | 760×480 | – |
| 3 | `sec` | TT-Sec | `#` | 780×500 | – |
| 4 | `ai` | TT-AI | `AI` | 600×460 | – |
| 5 | `monitor` | TT-Monitor | `%` | 760×480 | – |
| 6 | `settings` | TT-Settings | `*` | 640×460 | – |

**Hinweis zu `ttsh`:** Die Endung steht bei `term` und bei `code`. `app_for_path` gibt den **ersten** Treffer in Registry-Reihenfolge zurück, also `term`. Ein Doppelklick führt das Skript aus, Bearbeiten geht über TT-Code.

### 7.2 Umfang der Built-in-Apps in M5a (Ring 0, pid 0, nur über `ui.hpp`, `wm.hpp`, `vfs.hpp`, `proc.hpp`, `kernel_rust.h`)

| App | Pflichtumfang M5a |
|---|---|
| **TT-Term** | TT-Shell (§7.3), 500 Zeilen Scrollback, Verlauf mit ↑/↓, Tab-Vervollständigung für Befehle und Pfade. Vordergrundprozess mit Console: Zeilen gehen per `console_write_in` hinein, Ausgabe kommt per `console_read_out` (in `on_tick` und nach jeder Taste). Ctrl+C beendet per `proc::kill`, Ctrl+D schließt per `console_close_in`, Ctrl+L leert. `on_open_path`: Verzeichnis → `cd`, `*.elf` → ausführen, `*.ttsh` → Skript ausführen. |
| **TT-Code** | `TextBuffer`-Editor mit Zeilennummern und Syntax-Hervorhebung für py, js/ts, c/h/cpp/hpp, rs, ttsh. `Ctrl+S` speichert über `Vfs::write_all`, `Ctrl+N` legt eine neue Datei an. Pfadleiste mit `LineEdit` zum Öffnen. Vor dem Schließen mit ungesicherten Änderungen kommt eine Rückfrage. Der Button `[ > Run ]` führt `.ttsh` in TT-Term aus und meldet bei `.py/.js/.ts` per `notify(WARN)` „Python/JS-Runtime folgt in M5b“. |
| **TT-Files** | Seitenleiste mit Home, Projects, Documents, Vault, Apps, System, Programme (`/bin`), Share und Tmp. Listenansicht (Name, Typ, Größe, Badge „RO“ für Initrd). Doppelklick: Verzeichnis öffnen, `*.elf` → `Wm::launch("term", path)`, sonst `Wm::open_path`. Neuer Ordner, neue Datei, Umbenennen (Inline-`LineEdit`), Löschen mit Bestätigung, Kopieren und Einfügen. Ist TTFS gesperrt, erscheint ein Hinweis mit Button „Entsperren“ (`Wm::show_unlock_dialog`). |
| **TT-Sec** | Tabs: **Sandbox** (pro Prozess die deklarierten und erteilten Capabilities als Keywords, mit Widerruf über `ttsb_resolve(pid,cap,false)`), **Hash** (SHA-256 von Text oder Datei per `ttcrypto_sha256`, hex), **Hex** (nur lesend, Datei ≤ 48 KiB, 16 Byte pro Zeile mit ASCII-Spalte, ELF- und TTFS-Magic farbig), **Firewall** (Platzhalter mit deaktivierten Bedienelementen, Text „Netzwerk-Stack folgt in Phase 6“). |
| **TT-AI** | Chat-Ansicht mit regelbasiertem **Offline-Modus**: „oeffne <app>“, „dunkel“/„hell“, „starte <prog>“, „zeige prozesse“, „suche <text>“ (`launcher_query`), „hilfe“. Bei unbekanntem Text kommt eine freundliche Erklärung. Banner „Offline-Regelmodus – LLM folgt in Phase 6“. Nimmt ASSISTANT-Texte aus Spotlight entgegen. |
| **TT-Monitor** | Prozesstabelle (`proc::list`: pid, Name, Zustand, CPU-Ticks, Speicher, Caps), CPU-Last als Sparkline (60 Werte, 1 pro s, aus `total_ticks`/`idle_ticks`), RAM (`Pmm`), Heap, Fensterliste (`Wm::list_windows`), Button „Beenden“ (`proc::kill`, nicht für pid 0). |
| **TT-Settings** | **Darstellung** (Hell/Dunkel über `Wm::set_dark`), **Tastatur** (DE/US über `Keyboard::set_layout`), **TTFS** (Status, Sperren, Passwort ändern mit drei Passwort-`LineEdit`s über `Vfs::change_password` – danach werden alle Puffer genullt), **Ueber** (Version, Boot-Modus, RAM, Uptime, Bildschirm). |

### 7.3 TT-Shell (in TT-Term)

**Eingebaute Befehle:**

| Bereich | Befehle |
|---|---|
| Allgemein | `help`, `clear`, `echo <text> [> datei \| >> datei]`, `history` |
| Verzeichnisse | `pwd`, `cd <pfad>`, `ls [-l] [pfad]`, `mkdir <p>`, `rm <p>`, `mv <a> <b>`, `cp <a> <b>`, `touch <p>` |
| Dateien | `cat <p>`, `stat <p>` |
| Prozesse | `ps`, `kill <pid>`, `run <prog\|pfad> [args]` |
| Desktop | `open <pfad>`, `theme [hell\|dunkel]` |
| System | `sysinfo`, `date`, `lock`, `sha256 <datei\|-t text>`, `caps <pid>`, `exit` |

Weitere Regeln:
- **Implizites Ausführen:** Ist das erste Wort kein eingebauter Befehl und existiert `/bin/<wort>.elf`, wird dieses Programm gestartet.
- **Skripte:** Zeilen in `.ttsh` werden der Reihe nach ausgeführt. `#` leitet einen Kommentar ein.
- **cwd:** Das Arbeitsverzeichnis gilt pro Terminal-Instanz und startet bei `/home`.
- **Prompt:** `ttos:<cwd>$ `.

### 7.4 Ring-3-Programme in `/bin` (Owner shell_ui, Quellen in `userspace/apps/<name>/`)

| Programm | Manifest-Caps | Verhalten |
|---|---|---|
| `selftest` | console gui fs_read fs_write proc sysinfo | automatischer Systemtest (§11.4), Exit-Code 0 = ok |
| `hello` | console | gibt „Hallo von Ring 3! pid=N“ und alle argv aus, Exit 0 |
| `sysinfo` | console sysinfo | gibt `ttos_sysinfo_t` und die Prozessliste formatiert aus |
| `spin` | console | rechnet in einer Endlosschleife und gibt alle ~500 ms einen Punkt aus (Test für Präemption) |
| `crash` | console | schreibt nach Adresse 0 (Test: Exit-Code −11, Kernel läuft weiter) |
| `writer` | console fs_write | hängt eine Zeile an `/home/documents/log.txt` an. Demo für das Popup. |
| `paint` | gui | 480×320-Fenster, ein Klick malt farbige Quadrate, `C` leert, bei `EV_CLOSE` folgt Exit. Zeigt den Weg über User-Fenster. |

`userspace/share/`: `README.txt` (Einführung, ASCII) und `examples/hello.ttsh` (Demo der Shell).

---

## 8. Grenze C++ ↔ Rust (`abi/kernel_rust.h` FROZEN)

### 8.1 Regeln

- R1 bis R6 aus dem Header gelten unverändert: einziger Definierer, keine weak-Symbole, keine User-Zeiger, (ptr, len)-Strings, nicht blockierend, ohne Allokation, ohne Locks (dank E5), `TTOS_ERR_*` als Fehlercodes, Spiegelung in `abi.rs`. Dazu kommen:
- **R7:** Nur `kernel/fs/vfs.cpp` ruft `ttfs_rust_*` auf. `ttsb_*` und `ttcrypto_*` dürfen die in §8.2 genannten Aufrufer nutzen.
- **R8:** Der Rust-Panic-Handler schreibt `TTOS_PANIC rust: <datei>:<zeile>` über `ttos_k_log` und hält dann mit `cli; hlt` an. Kein Export darf absichtlich in Panic laufen. Indizes werden geprüft, `unwrap` auf Eingaben ist verboten.
- **R9:** Jeder Export prüft Null-Zeiger und Längen. Bei `ptr == NULL && len > 0` gibt er `TTOS_ERR_INVAL` bzw. 0/false zurück.
- **R10:** Typen-Mapping:

| C | Rust |
|---|---|
| `bool` | `bool` |
| `size_t` | `usize` |
| `uintN_t`/`intN_t` | `uN`/`iN` |
| `const uint8_t*` | `*const u8` |
| Out-Struct | `*mut T` mit `#[repr(C)]` |

- **R11:** Es gibt genau einen globalen Zustand pro Modul, im `SyncCell`-Muster (bestehend). Kein `static mut`. Schlüsselmaterial wird nach Gebrauch genullt (volatile Writes).

### 8.2 Funktionstabelle

| Funktion(en) | Implementiert in | Aufgerufen von | Kontext |
|---|---|---|---|
| `ttfs_rust_init/is_unlocked/unlock/lock/get_stats/lookup_path/list_dir/read_file/write_file` (A.1) | `rust_modules/ttfs` | `vfs.cpp` | pid 0 oder Syscall |
| `ttfs_rust_stat/lookup_child/overwrite/unlink/rename/change_password/was_formatted` (A.2) | `rust_modules/ttfs` | `vfs.cpp` | pid 0 oder Syscall |
| `ttsb_init` | `rust_modules/sandbox` | `kmain` | Boot |
| `ttsb_proc_register/unregister` | `rust_modules/sandbox` | `kernel/proc` | pid 0 oder Syscall |
| `ttsb_check`, `ttsb_cap_for_path` | `rust_modules/sandbox` | `kernel/syscall` | Syscall |
| `ttsb_resolve` | `rust_modules/sandbox` | `kernel/syscall` (Ergebnis eines Prompts), `kernel/proc` (Vorab-Freigabe für den Selftest), TT-Sec (Widerruf) | pid 0 oder Syscall |
| `ttsb_granted/declared` | `rust_modules/sandbox` | `kernel/proc` (`list`), TT-Sec, TT-Monitor | pid 0 oder Syscall |
| `ttsb_cap_describe/keyword` | `rust_modules/sandbox` | `kernel/gui` (Popup), TT-Sec, TT-Monitor, TT-Shell | pid 0 |
| `ttcrypto_sha256` | `rust_modules/crypto` | TT-Sec, TT-Shell, Rust-intern | pid 0 |
| `c_block_read/write` (B) | `kernel/drivers/ata.cpp` (besteht) | Rust TTFS | – |
| `ttos_k_log`, `ttos_k_uptime_ms` (B) | `kernel/rust_glue.cpp` (kernel_core) | Rust | – |

**Rückgabe-Semantik der A.1-Funktionen in M5a:**
- `ttfs_rust_read_file` liefert `min(size, max_len)` Bytes, bei Fehlern `TTOS_ERR_*` (`LOCKED`, `NOENT`, `ISDIR`).
- `ttfs_rust_write_file` liefert 0, wenn der Name existiert, der Parent kein Verzeichnis ist oder ein Fehler auftritt.
- `ttfs_rust_lookup_path` erwartet absolute TTFS-Pfade, `/` liefert 1.
- `list_dir` sortiert nicht (das übernimmt `Vfs`).

### 8.3 `rust_modules/abi.rs` (einzige Quelle für ABI-Typen in Rust)

**Inhalt:**
- alle `TTOS_ERR_*`, `TTOS_PATH_MAX`, `TTOS_NAME_MAX`, `TTOS_FILE_MAX`
- `TTOS_CAP_*`, `TTOS_CAP_AUTO_GRANT`, `TTSB_ALLOW/DENY/ASK`, `TTOS_PROMPT_TIMEOUT_MS`
- `TTOS_FT_*`, `TTOS_PERM_*`
- `#[repr(C)] TtfsStats` (64 B) und `TtfsNode` (96 B)

Größen werden per `const _: () = assert!(size_of::<T>() == N)` geprüft, Feld-Offsets per `core::mem::offset_of!`.

`ttfs/mod.rs` nutzt diese Typen. Die bisherigen eigenen Duplikate `TtfsStats` und `VfsDirEntry` in `ttfs` entfallen.

### 8.4 Crate-Struktur

| Datei | Inhalt |
|---|---|
| `lib.rs` | `#![no_std]`, Module `abi`, `klog`, `crypto`, `ttfs`, `sandbox`, Panic-Handler (R8) |
| `klog.rs` | Wrapper um `ttos_k_log` und `ttos_k_uptime_ms` |
| `crypto/mod.rs` | ChaCha20 und Poly1305 (aus `ttfs` verschoben), SHA-256, HMAC-SHA256, PBKDF2-HMAC-SHA256, Export `ttcrypto_sha256` |
| `ttfs/mod.rs` (+ Untermodule nach Bedarf) | TTFS v2 |
| `sandbox/mod.rs` | Policy-Engine (§9) |

`net_sec/` bleibt in M5a leer.

---

## 9. Sandbox & Security

### 9.1 Policy von `ttsb_check(pid, cap)`, Reihenfolge der Prüfungen

| # | Bedingung | Ergebnis |
|---|---|---|
| 1 | `pid == 0` | ALLOW |
| 2 | `cap` ist nicht genau ein Bit aus `TTOS_CAP_ALL_DEFINED` | DENY |
| 3 | pid unbekannt | DENY |
| 4 | `cap ∈ {NET, FS_SYSTEM}` (M5a) | DENY |
| 5 | nicht im Manifest deklariert | DENY |
| 6 | erteilt | ALLOW |
| 7 | abgelehnt | DENY |
| 8 | sonst | ASK |

- Beim Registrieren wird `deklariert ∩ AUTO_GRANT` sofort erteilt.
- `ttsb_resolve(pid,cap,true)` erteilt und entfernt die Ablehnung. `ttsb_resolve(pid,cap,false)` lehnt ab und widerruft eine Erteilung.
- Entscheidungen gelten so lange, wie der Prozess lebt.
- Kindprozesse erben **nichts**. Es gilt ihr eigenes Manifest.
- Der Tabellenplatz hat `MAX_PROCS` = 32 Einträge (pid, Name, deklariert, erteilt, abgelehnt).

### 9.2 Manifest-Grammatik (`bin/<name>.manifest`)

- ASCII, höchstens 1024 Byte, eine Zeile `key=value` pro Eintrag, `#` leitet einen Kommentar ein. Leerzeichen um Schlüssel und Wert werden ignoriert.
- Schlüssel:
  - `name`: höchstens 31 Zeichen
  - `caps`: durch Kommas getrennte Keywords `console gui fs_read fs_write fs_system proc sysinfo net vault`
  - `description`
- Unbekannte Schlüssel oder Keywords werden ignoriert und per `ttos_k_log` geloggt.
- Ohne Manifest gilt nur `TTOS_CAP_CONSOLE`.
- Das Parsen übernimmt **Rust** (`ttsb_proc_register`).

### 9.3 Zuordnung Pfad → Capability (`ttsb_cap_for_path`, präzisiert, Änderung A1)

| Normalisierter Pfad | lesen | schreiben |
|---|---|---|
| `/home/vault` und darunter | VAULT | VAULT |
| `/system…`, `/models…` | FS_SYSTEM | FS_SYSTEM |
| `/home…`, `/tmp…` | FS_READ | FS_WRITE |
| alle übrigen Pfade (`/`, `/apps…`, `/bin…`, `/share…`, neue Top-Level-Pfade) | FS_READ | **FS_SYSTEM** |

Die Prüfung arbeitet mit Komponenten: `/homex` ist **nicht** `/home`. Daraus folgt: Ring-3-Programme können in M5a nur unter `/home` und `/tmp` schreiben.

### 9.4 Ablauf bei Syscalls mit Prompt (Owner sched_abi)

1. Die benötigte `cap` wird bestimmt (§4.4), dann `r = ttsb_check(pid, cap)`.
2. Das Ergebnis entscheidet:
   - `ALLOW`: Die Aktion wird ausgeführt.
   - `DENY`: Rückgabe `TTOS_ERR_PERM`.
   - `ASK` ohne offenen Prompt im Neustart-Kontext: `id = Wm::prompt_open(pid, name, cap)`.
     - Liefert der Aufruf `id < 0`, wird `TTOS_ERR_PERM` zurückgegeben, ohne die Entscheidung zu speichern.
     - Sonst werden `prompt_id` und `prompt_cap` gemerkt, und der Syscall blockiert (E7).
3. Beim Neustart mit offenem Prompt: `s = Wm::prompt_state(id)`.
   - `0` → weiter blockieren.
   - `1` → `ttsb_resolve(pid,cap,true)`, Prompt-Kontext löschen, weiter mit Schritt 1.
   - `2` → `ttsb_resolve(pid,cap,false)`, Kontext löschen, Rückgabe `TTOS_ERR_PERM`.
4. `boot_selftest` gibt nach dem Spawn alle deklarierten Caps des Selftests per `ttsb_resolve(...,true)` vorab frei. Das ist eine Entscheidung des Kernels, kein Popup.

### 9.5 Invarianten (alle Worker)

- **Speicherrechte:** W^X für User-Seiten. Kernel-ELF: `.text` RX, `.rodata` R, `.data/.bss` RW+NX. NX überall dort, wo nicht ausgeführt wird. SMEP, falls die CPU es kann.
- **User-Zeiger:** nur über §4.5. Kein Kernel-Zeiger und keine Kernel-Adresse erreicht Ring 3.
- **Speicher nullen:** Neue User-Frames sind genullt. Freigegebene Frames, Kernel-Stacks, Datei-Puffer und Passwort-Puffer werden genullt. Der VMK wird beim Sperren genullt.
- **Stealth:** Es wird kein einziger Block auf Disk geschrieben (`Ata::is_write_blocked`, TTFS nur auf der RAM-Disk).
- **Popups:** Nur der Kernel zeichnet sie. Sie liegen immer oben, und Erlauben geht nur per Maus.
- **ELF-Loader:**
  - Pflicht: `ET_EXEC`, `EM_X86_64`, `ELFCLASS64`, Little Endian.
  - `PT_LOAD` liegt komplett in `[0x400000, 0x400000+16 MiB)`. `p_filesz ≤ p_memsz`. Kein Segment hat `PF_W` und `PF_X` zugleich. `e_entry` liegt in einem ausführbaren Segment.
  - `PT_INTERP` und `PT_DYNAMIC` werden abgelehnt.
  - Alle Offsets werden auf Überlauf geprüft.
  - Jeder Verstoß → `TTOS_ERR_NOEXEC`.

### 9.6 Bekannte Einschränkungen in M5a (bewusst)

- Built-in-Apps laufen in Ring 0 und werden nicht von der Sandbox geprüft.
- Berechtigungen werden nicht dauerhaft gespeichert, und der Tresor fragt kein zweites Passwort ab.
- Kein SMAP und kein ASLR.
- TTFS: Die Tag-Tabelle ist nicht gegen Rollback geschützt, und es gibt kein Journal.
- Das Standard-Passwort `ttos` muss der Nutzer in TT-Settings ändern.

---

## 10. Userspace-ABI (libttos, `ttos.h` FROZEN, Implementierung kernel_core)

### 10.1 Startzustand eines Prozesses (normativ, setzt sched_abi)

**Stack-Aufbau** (von `USER_STACK_TOP` nach unten):
1. die Argument-Strings (NUL-terminiert)
2. auf 8 Byte ausgerichtet `argv[0..argc]`, wobei `argv[argc] = NULL`
3. `rsp`: 16-Byte-aligned unterhalb von `argv`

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

**`crt0` (`_start`):** ruft `main(argc, argv)` auf, ohne die Ausrichtung zu ändern, und übergibt den Rückgabewert an `ttos_exit`.

### 10.2 `userspace/libttos/user.ld`

- `ENTRY(_start)`, Basis `0x400000`.
- Drei `PT_LOAD`-Segmente, jedes 4-KiB-aligned: `.text` (R+X), `.rodata` (R), `.data`+`.bss` (R+W).
- Verworfen werden `.eh_frame*`, `.note*`, `.comment`.
- Kein `PT_INTERP`, kein `PT_DYNAMIC`.

### 10.3 Verhalten von libttos

- **Syscall-Stubs:** Inline-`int $0x80`, `r10` als 4. Argument, Clobber nur `"memory"`, Rückgabe roh (≥ 0 oder `TTOS_ERR_*`). Es gibt kein `errno`.
- **Pfad-Wrapper:** übergeben `(ptr, strlen)`.
- **`ttos_readline`:** liest fd 0 byteweise bis `\n` (das `\n` wird verworfen). Rückgabe ist die Länge, 0 bedeutet EOF, `<0` einen Fehler. Eine zu lange Zeile wird abgeschnitten, der Rest bis `\n` verworfen.
- **`printf`:**
  - schreibt auf fd 1 über einen 256-Byte-Puffer, der bei `\n` und bei vollem Puffer geleert wird (Zeilen bleiben unzerteilt)
  - Formate: `%d %i %u %x %X %c %s %p %%`
  - Längen: `l`, `ll`, `z`
  - Breite und die Flags `-` und `0`
- **`malloc`:** First-Fit auf Blöcken aus `ttos_mmap_anon` (≥ 64 KiB pro Block), 16-Byte-Alignment, `free` fasst Nachbarn zusammen, `realloc`/`calloc` sind überlaufsicher.
- **`ttos_strerror`:** liefert dieselben deutschen ASCII-Texte wie `Vfs::strerror` (§5.4).
- **Fließkomma:** gibt es nicht.

### 10.4 Exit-Codes

| Ursache | Code |
|---|---|
| `main`-Rückgabe oder `ttos_exit` | der Wert selbst |
| `KILL` | −9 |
| #PF, #GP, #SS und sonstige Exceptions | −11 |
| #UD | −4 |
| #DE | −8 |

---

## 11. Integration, Test & Abnahme

### 11.1 Ablauf nach der Welle

1. `python scripts/build_iso.py --test`
2. `python scripts/build_iso.py --test --stealth`

Ein Link-Fehler (`undefined symbol`) geht an den Owner aus §12.2. Ein fehlender Marker geht an den Owner aus §3.4 bzw. §11.3.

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

Timeout: 90 s. Abbruch, sobald `TTOS_USER_OK`, `TTOS_USER_FAIL` oder `TTOS_PANIC` im Log steht.

### 11.3 Erwartete Marker (Reihenfolge verbindlich)

| # | Marker | Normal | Stealth |
|---|---|---|---|
| 1 | `TTOS_INITRD_OK files=` | ✓ | ✓ |
| 2 | `TTOS_TTFS_FORMAT reason=empty` | ✓ (frisches Image) | – |
| 3 | `TTOS_TTFS_OK mode=` | `mode=normal disk=1 unlocked=0` | `mode=stealth disk=0 unlocked=1` |
| 4 | `TTOS_SANDBOX_OK` | ✓ | ✓ |
| 5 | `TTOS_SCHED_OK` | ✓ | ✓ |
| 6 | `TTOS_WM_OK` | ✓ | ✓ |
| 7 | `TTOS_BOOT_OK` | ✓ | ✓ |
| 8 | `TTOS_PROC_SPAWN pid=1 name=selftest` | ✓ | ✓ |
| 9 | `TTOS_USER_OK` | ✓ | ✓ |

Verboten in beiden Läufen: `TTOS_PANIC`, `CPU EXCEPTION`, `TTOS_USER_FAIL`, `TTOS_TTFS_CORRUPT`.

### 11.4 Prüfumfang von `selftest`

`selftest` loggt jede Prüfung über `ttos_log` als `[selftest] <n> <name> ok|skip|FAIL`. Der Exit-Code ist die Nummer der ersten fehlgeschlagenen Prüfung, oder 0.

| Nr | Prüfung |
|---|---|
| 1 | `getpid > 0` |
| 2 | `uptime` steigt |
| 3 | `sleep_ms(50)` dauert ≥ 50 ms |
| 4 | `write(1, …)` gelingt (ohne Console geht die Ausgabe auf Serial) |
| 5 | `mmap_anon(64 KiB)` lässt sich schreiben und lesen. `malloc`/`free`/`realloc` funktionieren. |
| 6 | `stat("/bin/hello.elf")` liefert `read_only=1`. `open("/bin/hello.elf", O_READ)` gelingt, die ELF-Magic wird gelesen. |
| 7 | `open("/bin/x", O_WRITE\|O_CREATE)` → `PERM` (FS_SYSTEM, §9.3) |
| 8 | `open("/home/vault/x", O_READ)` → `PERM` (nicht deklariert) |
| 9 | `cap_request(TTOS_CAP_NET)` → `PERM` |
| 10 | TTFS-Rundlauf in `/tmp/selftest`: mkdir, write+close, read, rename, readdir, unlink, rmdir. Liefert `stat("/tmp")` den Fehler `LOCKED`, wird die Prüfung als **skip** gewertet (Normalmodus beim Boot). |
| 11 | `spawn("/bin/hello.elf","a b")` + `wait` → Status 0 |
| 12 | `spawn("/bin/spin.elf")`, dann `sleep_ms(100)`. `proc_list` enthält den Prozess mit `cpu_ticks > 0` (Präemption). `kill` → 0, `wait` → −9. |
| 13 | `spawn("/bin/crash.elf")` + `wait` → −11 |
| 14 | `win_create(200×120)`: Surface füllen, `present`, `poll(NONBLOCK)` ∈ {0,1}, `set_title`, `destroy` → 0. `destroy` auf ein ungültiges Handle → `BADF`. |
| 15 | `sysinfo`: `proc_count ≥ 2`, `mem_total > 0`, `version` = "TTOS 1.0" |

### 11.5 Manuelle Checkliste (nach bestandenem `--test`)

- [ ] Normal-Boot: Unlock-Dialog erscheint, `ttos` entsperrt.
- [ ] Alle 7 Dock-Apps öffnen und schließen sich. `Alt+Tab`, `Alt+F4`, `F2` und `Ctrl+Alt+T` funktionieren.
- [ ] TT-Term:
  - [ ] `ls /bin`, `hello a b` und `sysinfo` funktionieren.
  - [ ] `writer` zeigt ein Popup. **Erlauben** führt dazu, dass die Datei existiert. Ein neuer Lauf mit **Ablehnen** liefert die Fehlermeldung.
  - [ ] `spin` lässt sich mit Ctrl+C beenden.
  - [ ] `paint` öffnet ein Fenster, das auf Klicks malt. Schließen beendet den Prozess.
- [ ] TT-Monitor zeigt Prozesse und CPU-Last, „Beenden“ funktioniert. TT-Sec/Sandbox zeigt die Caps, Widerruf funktioniert. Der SHA-256 von `abc` ist `ba7816bf…15ad`.
- [ ] Spotlight: „term“ → Enter öffnet TT-Term, „> ls“ führt den Befehl aus.
- [ ] Persistenz: Datei in `/home/documents` anlegen, neu starten, entsperren: Die Datei ist noch da.
- [ ] Stealth: `ttfs.img` ist nach der Sitzung bitgleich (Hash vorher und nachher vergleichen).

---

## 12. Ownership

### 12.1 FROZEN (nur der Architekt ändert; Implementierungen müssen sich exakt daran halten)

| Datei | Umfang |
|---|---|
| `kernel/include/ttos/abi/{types,syscall,fs,proc,win,caps,kernel_rust}.h` | komplett |
| `kernel/proc/proc.hpp` | komplett |
| `kernel/mm/address_space.hpp` | komplett |
| `kernel/fs/initrd.hpp` | komplett |
| `kernel/fs/vfs.hpp` | komplett |
| `kernel/gui/wm.hpp`, `kernel/gui/ui.hpp` | komplett |
| `kernel/apps/registry.hpp` | komplett |
| `kernel/drivers/rtc.hpp` | komplett |
| `userspace/libttos/include/ttos.h` | komplett |
| `kernel/drivers/keyboard.hpp` | nur `KeySpecial`, `KeyEvent` und die öffentlichen Methoden von `Keyboard`. Private Member darf kernel_core ändern. |
| `kernel/arch/x86_64/idt.hpp` | nur `InterruptFrame`, `IrqHandlerFn` und die öffentlichen `Idt`-Methoden. sched_abi darf ergänzen. |
| `docs/**`, `PLAN.md`, diese Datei | komplett |

### 12.2 Schreibrechte pro Worker (exklusiv)

**kernel_core**
- `boot/**`, `Makefile`, `scripts/**`
- `kernel/main.cpp`, `kernel/linker.ld`, `kernel/include/limine.h`
- `kernel/rust_glue.cpp`, `kernel/cxxrt.cpp`
- `kernel/arch/x86_64/{boot.asm,gdt.hpp,gdt.cpp,io.hpp}`
- `kernel/mm/**` (außer `address_space.hpp`)
- `kernel/drivers/{serial,timer,keyboard,rtc,ata}.{hpp,cpp}` (FROZEN-Teile ausgenommen)
- `userspace/libttos/**` (außer `include/ttos.h`)

**sched_abi**
- `kernel/arch/x86_64/{idt.hpp,idt.cpp,interrupts.asm}`
- `kernel/proc/**` (außer `proc.hpp`)
- `kernel/syscall/**`
- `kernel/fs/initrd.cpp`

**rust_drivers**
- `rust_modules/**`
- `kernel/fs/vfs.cpp`

**wm**
- `kernel/gui/**` (außer `wm.hpp` und `ui.hpp`)
- `kernel/drivers/framebuffer.{hpp,cpp}`

**shell_ui**
- `kernel/apps/**` (außer `registry.hpp`)
- `userspace/apps/**`, `userspace/share/**`

In M5a schreibt niemand in `userspace/{runtimes,tt_ui,tt_ai}`, `docs/`, `.agents/prompts/` oder `agent_pipeline.py`. Neue interne Header sind erlaubt, wenn sie im eigenen Bereich liegen und **nur** dort eingebunden werden.

### 12.3 Abhängigkeiten zur Link-Zeit (wer braucht wessen Symbole; alles ist über FROZEN-Header definiert)

| Konsument | benötigt von |
|---|---|
| kernel_core (`main.cpp`) | sched_abi (`Initrd`, `proc::init/idle/boot_selftest`), rust_drivers (`Vfs::init`, `ttsb_init`), wm (`Compositor::init`, `Cursor`, `Framebuffer`) |
| sched_abi | kernel_core (`as_*`, `Gdt`, `Timer`, `Pmm`, `Heap`), rust_drivers (`ttsb_*`, `Vfs` Pfad-API), wm (`Wm::uwin_*`, `prompt_*`, `proc_exited`, `is_dark`), wm (`Framebuffer::width/height`) |
| rust_drivers | kernel_core (`ttos_k_log`, `ttos_k_uptime_ms`, `c_block_*`), sched_abi (`Initrd`) |
| wm | shell_ui (`apps::*`), sched_abi (`proc::spawn/kill`), rust_drivers (`ttsb_cap_describe/keyword`, `Vfs`), kernel_core (`Rtc`, `Keyboard`, `Timer`) |
| shell_ui | wm (`ui::*`, `Wm::*`), sched_abi (`proc::*`, Console), rust_drivers (`Vfs`, `ttsb_*`, `ttcrypto_sha256`), kernel_core (`Rtc`, `Keyboard`, `Pmm`, `Heap`, `Timer`) |

---

## 13. Arbeitspakete M5a

### 13.0 Definition of Done (für alle Pakete)

1. Alle Symbole der Checkliste sind implementiert, signaturgleich mit den FROZEN-Headern.
2. Selbstprüfung (§2.5) für **jede** geänderte oder neue Datei ist grün, ohne Warnungen aus `-Wall -Wextra` in neuem Code.
3. Keine Datei außerhalb der eigenen Ownership wurde verändert. Keine weak-Symbole, keine Platzhalter.
4. Die Marker aus §3.4 und §11.3, für die der Worker zuständig ist, werden exakt so geloggt.
5. Abschlussbericht wie in §0.4.7.

### 13.1 `kernel_core`: Boot, Speicher, Treiber, Build, libttos

1. `kernel/include/limine.h` wird durch den offiziellen v8-Header ersetzt (Kopie von `build/limine/limine.h`). `main.cpp` bekommt `limine_module_request` (§3.1).
2. `main.cpp`: Boot-Reihenfolge und Marker nach §3.4, Cmdline nach §3.3, kein Halt bei `Vfs::init == false`, Hauptschleife nach §3.5.
3. `kernel/rust_glue.cpp`:
   - `ttos_k_log` schreibt die Zeile `[TTOS][RUST] <msg>`, über 256 Byte wird gekürzt.
   - `ttos_k_uptime_ms`.
4. `kernel/cxxrt.cpp`: `__cxa_pure_virtual` (`TTOS_PANIC pure virtual`, danach Halt). `linker.ld` bekommt die `ASSERT`s für leere Konstruktor-Sektionen. Die Flags `-fno-threadsafe-statics -fcheck-new` kommen in `build_iso.py` (§2.2).
5. `kernel/mm/address_space.cpp`: alle `as_*` nach §5.1. Dazu SMEP aktivieren, falls verfügbar.
6. `kernel/drivers/rtc.cpp`: `Rtc::init`, `Rtc::now` (§5.7).
7. `kernel/drivers/keyboard.cpp`: E0-Tasten, F3–F12, AltGr (DE), Strg-Semantik, Release-Events (§5.6).
8. `scripts/build_iso.py`: Userspace-Build (§2.2, §2.4), `initrd.tar`, Initrd im ISO auf beiden Pfaden, `ttfs.img`, die Optionen `--run`, `--test`, `--stealth` und `--build-dir`, Test-ISO und Marker-Prüfung (§3.2, §11.2, §11.3). Das `Makefile` delegiert nur noch. `boot/limine.conf` nach §3.2.
9. `userspace/libttos/`: `user.ld` (§10.2), `src/crt0.S`, Syscall-Stubs und alle Funktionen aus `ttos.h` (§10.3).

**Symbole:**
- `ttos::mm::as_create`, `as_destroy`, `as_map_anon`, `as_map_phys`, `as_unmap`, `as_write`, `as_is_user_range`, `as_activate`, `as_current`, `as_cr3`, `as_owned_bytes`
- `Rtc::init`, `Rtc::now`
- `ttos_k_log`, `ttos_k_uptime_ms`, `__cxa_pure_virtual`
- alle 64 Funktionen aus `ttos.h`: `ttos_syscall0..5`, Prozess-, Datei- und Fenster-Wrapper, `ttos_strerror` sowie die Mini-libc inklusive `printf`-Familie und `malloc`-Familie

**Eigene Prüfung zusätzlich:** `python scripts/build_iso.py --build-dir <TEMP>/ttos_kc` darf erst nach der Welle laufen. Während der Welle reicht ein Testlauf der reinen Userspace- und Initrd-Funktionen mit `--build-dir`.

### 13.2 `sched_abi`: Interrupts, Prozesse, Scheduler, Syscalls, Initrd

1. `interrupts.asm`: Frame-Swap (`mov rsp, rax`) und `isr_stub_128`, strikt im NASM-Subset (§2.3, §4.2).
2. `idt.hpp`/`idt.cpp`:
   - `isr_dispatch` gibt `InterruptFrame*` zurück.
   - Gate 0x80 mit 0xEE.
   - Ring-3-Exceptions → Fault-Pfad, Ring-0-Exceptions → `TTOS_PANIC`.
   - Scheduler-Hook nach IRQs und Syscalls.
   - `register_irq_handler` und das Verhalten bei Spurious-IRQs bleiben erhalten.
3. `kernel/proc/`:
   - alles aus `proc.hpp`
   - Ausführungsmodell und Scheduler (§4.3 E1–E11)
   - Consoles (je 4 KiB pro Richtung, Refcount)
   - ELF-Loader (§9.5) und Prozess-Startzustand (§10.1)
   - Manifest-Laden (`<pfad>.elf` → `<pfad>.manifest`) und `ttsb_proc_register`
   - pids streng aufsteigend ab 1, nie wiederverwendet, `MAX_PROCS` 32 inklusive Zombies
   - `boot_selftest` mit Vorab-Freigabe (§9.4.4) und den Markern `TTOS_USER_OK`/`TTOS_USER_FAIL code=<c>`
   - alle `TTOS_PROC_*`-Marker
4. `kernel/syscall/`:
   - Dispatcher und alle 27 Syscalls (§4.4)
   - User-Copy (§4.5)
   - FD-Tabelle mit Datei-Puffern
   - Fenster-Syscalls mit Surface-Slots (§6.5)
   - Prompt-Ablauf (§9.4)
   - Neustart-Kontext (E7)
5. `kernel/fs/initrd.cpp` (§5.2), Marker `TTOS_INITRD_OK files=<n>` bzw. `TTOS_INITRD_MISSING`.

**Symbole:**
- `isr_dispatch`, `isr_stub_128`
- `ttos::proc::{console_create, console_retain, console_release, console_write_out, console_read_out, console_write_in, console_read_in, console_close_in, console_in_closed, init, spawn, kill, poll_exit, is_alive, current_pid, list, name_of, total_ticks, idle_ticks, boot_selftest, idle}`
- `ttos::fs::Initrd::{init, ready, count, at, find}`

### 13.3 `rust_drivers`: Rust-Subsysteme & VFS-Brücke

1. `rust_modules/abi.rs` (§8.3), `klog.rs`, Panic-Handler (R8).
2. `rust_modules/crypto/`: ChaCha20 und Poly1305 (verschoben), SHA-256 (prüfen gegen die Testvektoren `""`, `"abc"` und die 448-Bit-Nachricht), HMAC-SHA256 (RFC 4231 Fall 1), PBKDF2-HMAC-SHA256 und der Export `ttcrypto_sha256`.
3. `rust_modules/ttfs/`:
   - Format v2 (§5.5): Nonce mit Generation, PBKDF2, Superblock-Digest, Tag-Tabelle in 7–8, Daten ab 9
   - Mount-Semantik
   - alle A.1-Exporte mit der Semantik aus §8.2
   - alle A.2-Exporte (`stat`, `lookup_child`, `overwrite`, `unlink` mit sicherem Löschen, `rename` mit Prüfung auf den eigenen Teilbaum, `change_password` mit neuer `master_nonce`, `was_formatted`)
   - die Marker `TTOS_TTFS_FORMAT` und `TTOS_TTFS_CORRUPT` über `ttos_k_log`
4. `rust_modules/sandbox/`: alle `ttsb_*` (§9.1–§9.3). Die Texte von `ttsb_cap_describe` sind deutsches ASCII:

| Keyword | Text |
|---|---|
| `console` | `Konsole verwenden (Ein-/Ausgabe)` |
| `gui` | `Fenster auf dem Desktop oeffnen` |
| `fs_read` | `Dateien lesen` |
| `fs_write` | `Dateien in /home und /tmp aendern` |
| `fs_system` | `Systembereiche aendern (/system, /apps, /models)` |
| `proc` | `Programme starten und beenden` |
| `sysinfo` | `Systeminformationen und Prozessliste lesen` |
| `net` | `Netzwerkzugriff (ab Phase 6)` |
| `vault` | `Auf den Tresor /home/vault zugreifen` |

5. `lib.rs` bindet `abi`, `klog`, `crypto`, `ttfs` und `sandbox` ein. Das Crate erzeugt außer `c_block_read/write`, `ttos_k_log` und `ttos_k_uptime_ms` **keine** weiteren undefinierten externen Symbole.
6. `kernel/fs/vfs.cpp`: die vollständige Pfad-API (§5.4) und die unveränderte alte API. Einzige Stelle, die `ttfs_rust_*` aufruft.

**Symbole:**
- A.1: alle 9 Funktionen
- A.2: alle 7 Funktionen
- A.3: `ttsb_init`, `ttsb_proc_register`, `ttsb_proc_unregister`, `ttsb_check`, `ttsb_resolve`, `ttsb_granted`, `ttsb_declared`, `ttsb_cap_for_path`, `ttsb_cap_describe`, `ttsb_cap_keyword`
- `ttcrypto_sha256`
- alle statischen Methoden von `ttos::fs::Vfs`

### 13.4 `wm`: Window-Server, TT-UI-Toolkit, Popups

1. Den Compositor zum allgemeinen Window-Server umbauen (§6.1–§6.3). Die hart kodierten App-Inhalte und `AppId` entfernen. Top-Bar, Dock und Overlays nach §6.7, Dock und Registry über `apps::app_count/app_at`.
2. `kernel/gui/ui.cpp`:
   - alle Elemente von `ui.hpp`: virtuelle Destruktoren, Standard-Hooks von `App` (leer bzw. `on_close_request → true`), alle `draw_*`, `tabs_hit`, `scrollbar_first_for`, `LineEdit`, `draw_line_edit`, `line_edit_click`, `TextBuffer`, `draw_text_area`, `text_area_hit`, `text_area_visible_lines`
   - die `Canvas`- und `Window`-Implementierungen des Servers
3. `kernel/gui/wm.cpp`: alle `Wm`-Methoden, inklusive User-Fenster (§6.5), Popups (§6.6), Toasts, `open_path`-Regeln (aus `wm.hpp`), Unlock-Dialog, Spotlight-Overlay und Theme.
4. Eingabe-Routing und globale Shortcuts (§6.4). Maus: Doppelklick und Wheel (IntelliMouse) in `cursor.*`.
5. Marker `TTOS_WM_OK windows=16 apps=<n>` am Ende von `Compositor::init`, `TTOS_APP_OPEN id=<id>` bei `launch`, `TTOS_PROMPT …`.
6. Die öffentliche API für `main.cpp` bleibt stabil (§6.1).

**Symbole:**
- `ttos::gui::Wm::{launch, open_path, notify, is_dark, set_dark, show_unlock_dialog, open_spotlight, list_windows, close_window, prompt_open, prompt_state, uwin_create, uwin_present, uwin_poll, uwin_set_title, uwin_destroy, uwin_surface, proc_exited}`
- `ttos::ui::{rect_contains, Canvas::~Canvas, Window::~Window, App::~App, App::on_create, App::on_mouse, App::on_key, App::on_tick, App::on_resize, App::on_focus, App::on_open_path, App::on_close_request, draw_panel, draw_separator, draw_button, draw_label, draw_badge, draw_list_row, draw_progress, draw_toggle, draw_checkbox, draw_sparkline, draw_tabs, tabs_hit, draw_scrollbar, scrollbar_first_for, LineEdit::*, draw_line_edit, line_edit_click, TextBuffer::*, draw_text_area, text_area_hit, text_area_visible_lines}`

### 13.5 `shell_ui`: Dock-Apps, Launcher, Ring-3-Programme

1. `kernel/apps/registry.cpp`: 7 `AppInfo`-Einträge nach §7.1, `app_find`, `app_for_path` (Endung ohne Groß-/Kleinschreibung, erster Treffer).
2. `kernel/apps/launcher.cpp`: `launcher_query` und `launcher_activate`.
   - Rangfolge: Apps (Präfix vor Teilstring), `/bin`-Programme, Dateien unter `/home` (rekursiv, höchstens 200 Knoten geprüft), `> cmd` als COMMAND, am Ende immer ein ASSISTANT-Eintrag.
   - `activate` je Art:

| Art | Wirkung |
|---|---|
| APP | `Wm::launch(id)` |
| FILE | `Wm::open_path` |
| PROGRAM | `Wm::launch("term", path)` |
| COMMAND/ASSISTANT | interne Warteschlange von shell_ui an TT-Term bzw. TT-AI, danach `launch` |

3. Die 7 Apps nach §7.2, je in einem eigenen Unterordner (`kernel/apps/{term,code,files,sec,ai,monitor,settings}/`), ausschließlich über FROZEN-APIs. TT-Shell nach §7.3.
4. `userspace/apps/{selftest,hello,sysinfo,spin,crash,writer,paint}/` mit `main.c` und `app.manifest` (§7.4, §9.2). `selftest` prüft genau §11.4.
5. `userspace/share/README.txt` und `userspace/share/examples/hello.ttsh`.

**Symbole:**
- `ttos::apps::{app_count, app_at, app_find, app_for_path, launcher_query, launcher_activate}`
- 7 `App`-Unterklassen
- `main` in 7 Programmen

### 13.6 Integrationsreihenfolge

Alle Pakete laufen parallel. Die Schnittstellen sind vollständig über FROZEN-Header festgelegt, deshalb gibt es kein M0 mehr. Nach der Welle gilt §11.1. Bei Fehlern startet eine **Reparaturwelle**: Sie bekommt nur die betroffenen Owner und ein Build-Log als Aufgabe.

### 13.7 Folge-Meilensteine (Vorschau; diese Schnittstellen sind **noch nicht** eingefroren und dürfen in M5a nicht implementiert werden)

| Meilenstein | Inhalt | Geplante Schnittstellen |
|---|---|---|
| **M5b Runtimes** | FPU/SSE-Kontext pro Task (eager `FXSAVE`/`FXRSTOR`, 512 B, 16-aligned, `arch_enable_sse` beim Boot; der Kernel bleibt `-mno-sse`). Userspace dürfen dann `-msse2` nutzen. `userspace/tt_ui` (C-API über `win.h` mit eigenem Font). MicroPython als `/bin/python.elf` mit dem Modul `tt_ui`. „Run“ in TT-Code für `.py`. Danach QuickJS als `/bin/qjs.elf`. | Feld `fpu_state` im Task (intern). Neue Syscalls ab Nr. 27 nur über eine Spec-Revision (Kandidaten: `CLOCK_RTC`, `CLIPBOARD`). |
| **M6 Netz & Security** | E1000-Treiber (C++, `kernel/drivers/e1000.*`). Rust-Build auf einen Cargo-Workspace mit vendored `smoltcp` umstellen. `net_sec` mit Firewall (Default-Deny eingehend, Bindung an Prozesse) und Kill-Switch. TT-Sec-Tabs Verbindungen, Scanner, Sniffer. Top-Bar-Widget. TT-AI-Host-Bridge über COM2. | `ttnet_init/rx/poll/socket/connect/send/recv/close/proc_exit/fw_rule/set_killswitch/get_stats`, Section B `c_net_tx(frame,len)`, Socket-Syscalls ab Nr. 27+, `TTOS_CAP_NET` wird aktiv (ASK). |
| **M7 Release** | Dauerhafte Berechtigungen (`/system/sandbox.db`), Tresor-Passwort, SMAP (`stac`/`clac` in User-Copy), ACPI-Shutdown mit Zero-Trace in Stealth, UTF-8-Font (äöüß), Built-in-Apps schrittweise nach Ring 3, Feinschliff für 60 FPS, Release-ISO. | Section B `ttos_k_unix_time`, `power.hpp` |

---

## 14. Änderungen & Klarstellungen gegenüber Headern und Docs

| ID | Betrifft | Festlegung |
|---|---|---|
| A1 | `kernel_rust.h` (Kommentar zu `ttsb_cap_for_path`), `caps.h` (Policy) | Präzisierung nach §9.3: Schreibzugriffe außerhalb von `/home` und `/tmp` brauchen `FS_SYSTEM`. `FS_SYSTEM` und `NET` sind für Ring 3 in M5a immer DENY. Das entspricht SECURITY.md („Blockiert“). |
| A2 | `ttos.h` (Owner-Kommentar „sched_abi“) | libttos implementiert **kernel_core** (Toolchain und Build liegen dort). Die Signaturen bleiben unverändert. |
| A3 | `proc.hpp` `boot_selftest` | Wird nur bei `selftest=1` auf der Cmdline aufgerufen (§3.3). Der Selftest bekommt seine deklarierten Caps vorab (§9.4.4). |
| A4 | `PLAN.md` §4 (die 7 Apps unter `userspace/apps/`) | In M5a sind die Dock-Apps Kernel-Apps (`kernel/apps/`, Ring 0). `userspace/apps/` enthält Ring-3-Programme für `/bin`. Die Migration folgt ab M7. |
| A5 | `docs/ARCHITECTURE.md` §4 (SYSCALL, `rust_check_syscall_permission`) | Ersetzt durch `int 0x80` (§4.4) und `ttsb_check` (§9). SYSCALL/SYSRET ist frühestens ab M7 eine Option. |
| A6 | `docs/TTFS_SPEC.md` (Nonce aus Blocknummer und Generation, Argon2id/PBKDF2) | Konkretisiert als TTFS v2 (§5.5): Nonce = Block ‖ Volume-Generation, KDF = PBKDF2-HMAC-SHA256 mit 20 000 Iterationen. |
| A7 | `wm.hpp` (Prompt-Text „möchte“) | Gerendert wird ASCII: „moechte“ (§0.4.5). |
| A8 | bisheriges Verhalten bei F1 (Vollbild neu zeichnen) | Entfällt. F1 gehört den Apps (§6.4). |
| A9 | `tasks.json` vom 18.11. | Ungültig, durch §13 ersetzt. |
| A10 | `Makefile` (QEMU mit `-M q35`) | Kanonisch ist `-M pc` mit IDE-Image (§11.2). Nur so funktioniert der ATA-PIO-Treiber, und TTFS bleibt erhalten. |