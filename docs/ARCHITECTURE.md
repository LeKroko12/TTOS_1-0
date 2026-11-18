# TTOS 1.0 – Kernel- & Systemarchitektur (`ARCHITECTURE.md`)

Dieses Dokument beschreibt den technischen Aufbau des **TTOS 1.0** Kernels, das Zusammenspiel zwischen **C/C++**, **x86_64 Assembly** und **Rust**, die Speicherverwaltung, das Multitasking sowie die Hardware-Treiber.

---

## 1. Boot-Prozess & Limine-Protokoll

TTOS 1.0 nutzt den modernen **Limine Bootloader** (kompatibel mit **UEFI** und klassischem **BIOS**).

1. **Power-On & Firmware:** UEFI/BIOS lädt Limine von der Boot-ISO oder Festplatte.
2. **Boot-Menü (Limine):** Bietet beim Start direkt zwei Boot-Modi zur Auswahl:
   - **Normal Mode (Persistent TTFS):** Lädt Kernel, Initramfs und bindet die verschlüsselte `TTFS`-Festplatte ein.
   - **Stealth / RAM-Only Privacy Mode:** Lädt das gesamte Betriebssystem inklusive einer flüchtigen RAM-Disk vollständig in den Arbeitsspeicher; alle physischen Festplatten-Treiber werden auf Read-Only oder Disabled gesetzt.
3. **Übergabe an den Kernel (`kmain`):**
   - CPU befindet sich bereits im **64-Bit Long Mode** mit aktiviertem Paging (Higher-Half Kernel ab `0xFFFFFFFF80000000`).
   - Limine übergibt einen hochauflösenden **Linear Framebuffer** (z. B. `1920x1080` oder `1280x800`, 32-Bit ARGB) für die sofortige Darstellung der GUI.
   - Limine übergibt die **Memory Map** (nutzbare RAM-Bereiche) sowie geladene Boot-Module (Initial RAM Disk).

---

## 2. Monolithischer Kernel mit App-Sandboxing

TTOS verwendet einen **monolithischen Kernel**, um maximale Performance (insbesondere für Grafik-Compositing, Dateisystem-Verschlüsselung und Netzwerk-Durchsatz) zu erreichen. Gleichzeitig wird jede Anwendung durch einen **Capability-basierten Sandbox-Layer** bei jedem System-Call streng isoliert.

### 2.1 Aufteilung zwischen C/C++, Assembly und Rust

| Schicht | Sprache | Aufgaben im Kernel |
| :--- | :--- | :--- |
| **CPU & Low-Level** | `x86_64 Assembly` (NASM) | Laden von **GDT** (Global Descriptor Table mit Ring 0 & Ring 3 Segmenten) und **IDT** (Interrupt Descriptor Table), Interrupt-Stubs (`ISR` / `IRQ`), `SYSCALL`/`SYSRET` Einstiegspunkt, schneller Register-Context-Switch. |
| **Kernel-Core & GUI** | `C / C++20` (`freestanding`) | **PMM** (Physical Memory Manager), **VMM** (4-Level Paging), **Kernel-Heap** (`kmalloc`/`kfree`), **Preemptive Scheduler**, **IPC** (Pipes, Shared Memory, Message Queues), Basis-Treiber (Framebuffer, PS/2, Timer, AHCI/ATA) und **Window-Compositor**. |
| **Security, Crypto & Net** | `Rust` (`#![no_std]`) | Als statische Bibliothek (`libttos_rust.a`) über eine saubere `extern "C"` FFI-Schnittstelle direkt in den Kernel gelinkt: **TTFS-Verschlüsselung**, **Sandbox-Policy-Guard**, **TCP/IP-Stack (`smoltcp`) & Kernel-Firewall**. |

---

## 3. Speicherverwaltung (Memory Management)

1. **Physical Memory Manager (PMM):**
   - Verwaltet physische 4-KiB-Speicherblöcke (Page Frames) über eine schnelle **Bitmap** (ausgewertet aus der Limine Memory Map).
   - Unterstützt **Secure Page Zeroing**: Freigegebene Speicherseiten von beendeten Prozessen werden sofort mit Nullen überschrieben, damit keine Passwörter oder Schlüssel im RAM zurückbleiben.
2. **Virtual Memory Manager (VMM):**
   - Nutzt `x86_64` 4-Level-Paging (`PML4` -> `PDPT` -> `PD` -> `PT`).
   - Jeder Prozess erhält seinen eigenen isolierten Adressraum (eigenes `CR3` Register / `PML4`), während der Kernel im oberen Adressbereich (`Higher Half`) in jedem Prozess gemappt ist (geschützt durch das Supervisor-Bit).
   - Strikte Trennung von ausführbarem Code und Daten über das **NX-Bit (No-Execute)**, um Code-Injection-Angriffe zu verhindern.
3. **Kernel-Heap:**
   - Slab-/Bucket-Allocator für dynamische Kernel-Objekte (`new`/`delete` in C++ und `GlobalAlloc` für die `alloc`-Crate in Rust).

---

## 4. Prozesse, Multitasking & System-Calls

- **Preemptive Multitasking:**
  - Gesteuert durch den **PIT / APIC Timer** (z. B. 1000 Hz / 1 ms Tick).
  - **Round-Robin Scheduler mit Prioritätsstufen:**
    - *Realtime / High:* Grafik-Compositor, Maus-/Tastatur-Input, Firewall-Filter.
    - *Normal:* Aktive Desktop-Apps (`TT-Code`, `TT-Term`, `TT-Sec`).
    - *Background:* Lokale `TT-AI` Inferenz oder große Datei-Verschlüsselung, damit die Maus und Fenster niemals ruckeln.
- **System-Call Interface (`SYSCALL`):**
  - Alle System-Calls laufen zentral durch den **Rust Sandbox-Guard** (`rust_check_syscall_permission(pid, syscall_id, args)`), bevor der Kernel die eigentliche Aktion ausführt.

### Kern-Syscalls von TTOS 1.0:
| Syscall-Gruppe | Funktionen |
| :--- | :--- |
| **Prozesse** | `sys_spawn`, `sys_exit`, `sys_wait`, `sys_get_proc_list`, `sys_kill` |
| **Dateisystem (VFS/TTFS)** | `sys_open`, `sys_read`, `sys_write`, `sys_close`, `sys_listdir`, `sys_mkdir`, `sys_stat` |
| **Grafik & Fenster (TT-UI)** | `sys_win_create`, `sys_win_present_buffer`, `sys_win_poll_event`, `sys_win_destroy` |
| **Netzwerk & Security** | `sys_net_socket`, `sys_net_connect`, `sys_net_send`, `sys_net_recv`, `sys_sec_get_stats`, `sys_sec_set_firewall` |
| **KI-Subsystem (`TT-AI`)** | `sys_ai_query` (sendet Prompt an lokale Engine oder Host-Bridge und streamt Token zurück) |

---

## 5. Hardware-Treiber für TTOS 1.0

Damit TTOS 1.0 sowohl in **QEMU** als auch auf echter `x86_64`-Hardware zuverlässig läuft, werden folgende Treiber implementiert:

1. **Grafik:**
   - **GOP / VBE Linear Framebuffer** mit Double-Buffering im RAM und Dirty-Rectangle-Optimierung (zeichnet nur geänderte Bildschirmbereiche neu für butterweiche 60 FPS).
2. **Eingabegeräte:**
   - **PS/2 Keyboard & Mouse Treiber** (inkl. deutschem QWERTZ- und US-QWERTY-Tastaturlayout, umschaltbar in `TT-Settings`).
   - **QEMU Absolute Mouse / VirtIO-Tablet Support:** Damit der Mauszeiger in QEMU nahtlos ohne „Maus-Einfangen“ bewegt werden kann.
3. **Massenspeicher (Storage):**
   - **RAM-Disk Treiber:** Für das Initramfs und den **Stealth / RAM-Only Modus**.
   - **ATA/PIO & AHCI (SATA) / VirtIO-Block Treiber:** Für das Lesen und Schreiben von Sektoren des verschlüsselten **TTFS**-Dateisystems.
4. **Netzwerk & Host-Kommunikation:**
   - **Intel E1000 / VirtIO-Net Netzwerkkarten-Treiber:** Angeschlossen an den in Rust geschriebenen TCP/IP-Stack (`smoltcp`) inklusive integrierter Packet-Inspection und Firewall.
   - **COM1/COM2 Serial-Bridge (UART 16550):** Dient gleichzeitig als Kernel-Debug-Log und als ultraschneller Kanal zur Host-KI-Bridge (z. B. lokales Ollama auf dem Windows-Host während der Entwicklung in QEMU).
