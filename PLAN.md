# TTOS 1.0 – Masterplan & System-Spezifikation

Willkommen im offiziellen Planungs- und Architektur-Repository von **TTOS 1.0**.
Dieser Plan wurde interaktiv erarbeitet und definiert die komplette technische Architektur, das Design, das Sicherheitssystem, das eigene verschlüsselte Dateisystem (**TTFS**) sowie die Entwicklungs-Roadmap bis zur Version 1.0.

---

## 1. Vision & Kern-Identität

**TTOS** ist ein echtes **64-Bit Bare-Metal-Betriebssystem (`x86_64`)** von Grund auf, das zwei Welten in einem modernen, aufgeräumten Desktop-System vereint:

1. **Cyber-Security, Privacy & Pentesting:**
   - Kompromisslose Sicherheit durch **App-Sandboxing** und ein striktes Berechtigungssystem direkt im monolithischen Kernel.
   - **Stealth / RAM-Only Privacy-Modus:** Auf Wunsch startet und läuft TTOS vollständig im Arbeitsspeicher, ohne ein einziges Byte auf physischen Datenträgern zu hinterlassen.
   - **Eigenes verschlüsseltes Dateisystem (`TTFS`):** Native Block-Level-Verschlüsselung für persistente Daten.
   - **Integrierte Security-Suite (`TT-Sec`):** Live-Firewall und Netzwerk-Monitor in der oberen Systemleiste sowie vorinstallierte Pentesting- und Analyse-Tools (Port-Scanner, Packet-Sniffer, Hex-Inspector, Crypto-/Hash-Tools).

2. **Kreativ-, Entwickler- & KI-Workstation:**
   - **Sofort einsatzbereite Entwicklungsumgebung:** Eigener Code-Editor (`TT-Code`) mit Syntax-Highlighting und direktem *Run*-Button für **Python** und **JavaScript/TypeScript**.
   - **Eigenes App-Framework (`TT-UI`):** Ein deklaratives, leichtgewichtiges UI-Toolkit, mit dem in wenigen Zeilen Python oder TypeScript eigene native Fenster-Apps für TTOS geschrieben werden können.
   - **Hybride KI-Integration (`TT-AI`):** Systemweiter KI-Assistent und Smart-Launcher (per Shortcut wie Spotlight aufrufbar), der sowohl komplett **offline** über ein lokales Mini-LLM im RAM (für den Stealth-Modus) als auch über eine **Netzwerk-/Host-Bridge** (z. B. zu Ollama oder Cloud-APIs) für komplexe Code- und Security-Analysen arbeitet.

3. **Klassisch-Cleanes Desktop-Design (macOS-Stil):**
   - **Helles & Dunkles Design (Light & Dark Mode)** mit sanften Schatten, abgerundeten Fensterecken, klarer Typografie und flüssigem Double-Buffered Rendering.
   - **Top-Bar (oben):** Systemmenü, aktiver App-Name, Live-Firewall-/Netzwerk-Indikator, Stealth-Mode-Badge, KI-Schnellzugriff und Uhrzeit.
   - **Dock (unten):** Elegante Schnellstartleiste mit den 7 Kern-Applikationen von TTOS 1.0.

---

## 2. Dokumentations-Übersicht

Die Detailplanung ist modular im Ordner [`docs/`](./docs/) aufgeteilt:

| Dokument | Beschreibung |
| :--- | :--- |
| **[`docs/ARCHITECTURE.md`](./docs/ARCHITECTURE.md)** | Kernel-Architektur (Monolithischer C/C++ & Assembly Kernel + Rust-Subsysteme), Speicherverwaltung, Multitasking, Syscalls, Treiber & Build-Setup (WSL2 + QEMU). |
| **[`docs/TTFS_SPEC.md`](./docs/TTFS_SPEC.md)** | Technische Spezifikation des **TTFS (TTOS File System)** mit Block-Level-Verschlüsselung, Virtual File System (VFS) und **Stealth / RAM-Only Modus**. |
| **[`docs/SECURITY.md`](./docs/SECURITY.md)** | Sicherheitsarchitektur: Capability-basiertes App-Sandboxing, Berechtigungs-Popups, Kernel-Firewall, Live-Netzwerk-Monitor & `TT-Sec` Pentesting-Toolbox. |
| **[`docs/GUI_AND_APPS.md`](./docs/GUI_AND_APPS.md)** | Desktop-Umgebung (Klassisch Clean Light/Dark, Top-Bar, Dock), Window-Compositor, `TT-UI` SDK (Python/JS), `TT-AI` Architektur und Spezifikation aller 7 Standard-Apps. |
| **[`docs/ROADMAP.md`](./docs/ROADMAP.md)** | Schritt-für-Schritt Entwicklungsplan in 7 Phasen (vom Bootloader bis TTOS 1.0) inklusive WSL2-Toolchains und Test-Workflows. |

---

## 3. Technologie-Stack auf einen Blick

```mermaid
flowchart TD
    subgraph Userspace["Userspace (Sandboxed Apps & Runtimes)"]
        Apps["Standard-Apps: TT-Term, TT-Code, TT-Files, TT-Sec, TT-AI, TT-Monitor, TT-Settings"]
        UI["TT-UI Framework (Fenster, Buttons, Inputs, Charts)"]
        Runtimes["Eingebettete Runtimes: MicroPython & QuickJS (JS/TS)"]
        AI["TT-AI Engine: Lokales Mini-LLM (llama2.c/GGUF) + Host/API-Bridge"]
    end

    subgraph Kernel["TTOS Monolithischer Kernel (Ring 0)"]
        Syscalls["System-Call Interface & Capability/Sandbox-Guard (Rust & C++)"]
        Core["Kernel-Core (C / C++): PMM, VMM/Paging, Heap, Preemptive Scheduler, IPC"]
        GUI_Engine["Grafik-Compositor (C++): Linear Framebuffer, Double-Buffering, Clean Theme Engine"]
        RustMods["Rust System-Module: TTFS Crypto-Filesystem, Firewall & TCP/IP (smoltcp), Security-Engine"]
        ASM["Hardware-Layer (x86_64 Assembly): Boot-Stub, GDT, IDT, ISRs, Context-Switch"]
    end

    subgraph Boot["Boot & Hardware (x86_64)"]
        Limine["Limine Bootloader (UEFI / BIOS, 64-Bit Long Mode, GOP Framebuffer)"]
        HW["QEMU / Echte x86_64 Hardware (CPU, RAM, AHCI/VirtIO-Disk, E1000/VirtIO-Net, PS/2 & USB)"]
    end

    Apps --> UI
    UI --> Runtimes
    Runtimes --> Syscalls
    AI --> Syscalls
    Syscalls --> Core
    Syscalls --> RustMods
    Syscalls --> GUI_Engine
    Core --> ASM
    RustMods --> Core
    GUI_Engine --> Core
    ASM --> Limine
    Limine --> HW
```

### Warum diese Sprachen-Aufteilung?
- **Assembly (`NASM`):** Nur dort, wo direkter Prozessor-Zugriff zwingend nötig ist (Register-Setup, Interrupt-Einstiegspunkte, Task-Switch).
- **C / C++ (`clang++` / `g++` freestanding):** Für den schnellen, direkten Kernel-Core, Speichermanager, Scheduler und den Grafik-Compositor.
- **Rust (`rustc` `no_std`):** Für alle sicherheitskritischen Bereiche, in denen Speicherfehler oder Pufferüberläufe ausgeschlossen sein müssen: **TTFS-Verschlüsselung**, **Netzwerk-Stack & Firewall**, **Sandbox-Policy-Prüfung**.
- **Python & TypeScript/JavaScript:** Damit Apps, Security-Skripte und UI-Erweiterungen in Sekunden geschrieben und direkt in `TT-Code` ohne Neustart ausgeführt werden können.

---

## 4. Geplante Projekt-Verzeichnisstruktur

Sobald die Implementierung startet, wird das Repository wie folgt aufgebaut:

```text
TTOS_1-0/
├── PLAN.md                  # Dieser Masterplan
├── docs/                    # Detaillierte Architektur- & Design-Spezifikationen
│   ├── ARCHITECTURE.md
│   ├── TTFS_SPEC.md
│   ├── SECURITY.md
│   ├── GUI_AND_APPS.md
│   └── ROADMAP.md
├── boot/                    # Limine Bootloader-Konfiguration (limine.conf)
├── kernel/                  # Monolithischer Kernel (C/C++ & x86_64 Assembly)
│   ├── arch/x86_64/         # GDT, IDT, Interrupts, Paging, Context-Switch
│   ├── mm/                  # Physical/Virtual Memory Manager, Kernel-Heap
│   ├── proc/                # Scheduler, Prozesse, Threads, Syscalls
│   ├── drivers/             # Framebuffer, PS/2, Keyboard/Mouse, ATA/AHCI, VirtIO, E1000
│   └── gui/                 # Window-Compositor, Font-Renderer, Clean-Theme-Engine
├── rust_modules/            # Sicherheitskritische Kernel-Subsysteme in Rust (no_std)
│   ├── ttfs/                # Verschlüsseltes TTFS Dateisystem & Stealth-RAMDisk
│   ├── net_sec/             # Netzwerk-Stack (smoltcp), Kernel-Firewall, Packet-Inspector
│   └── sandbox/             # Capability-Check & App-Berechtigungs-Manager
├── userspace/               # Runtimes, SDK & Vorinstallierte Apps
│   ├── runtimes/            # Eingebettetes MicroPython & QuickJS
│   ├── tt_ui/               # Deklaratives UI-Framework für Python & JS/TS
│   ├── tt_ai/               # Lokale Mini-LLM Engine + Host-Bridge-Client
│   └── apps/                # Die 7 Standard-Apps im Dock
│       ├── tt_term/         # Terminal & TT-Shell
│       ├── tt_code/         # Code-Editor mit Syntax-Highlighting & Run-Button
│       ├── tt_files/        # Grafischer Datei-Explorer (TTFS & Stealth-RAM)
│       ├── tt_sec/          # Security-Center, Firewall-GUI, Scanner, Hex-Viewer
│       ├── tt_ai_app/       # KI-Chat & Systemweite Spotlight-Suchleiste
│       ├── tt_monitor/      # Task-Manager, CPU-, RAM- & Netzwerk-Auslastung
│       └── tt_settings/     # System-Einstellungen (Light/Dark Mode, Security, Disk)
├── scripts/                 # Build-, Image- (TTFS) und QEMU-Startskripte (für WSL2)
└── Makefile                 # Zentrales Build-System (baut C++, Rust, ISO & startet QEMU)
```
