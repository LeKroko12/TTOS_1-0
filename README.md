# TTOS 1.0

**TTOS** ist ein 64-Bit-Betriebssystem für `x86_64`, von Grund auf neu geschrieben – mit eigenem Kernel, eigenem verschlüsseltem Dateisystem und einem Desktop im macOS-Stil.

Es verbindet zwei Welten: **Security & Privacy** (App-Sandboxing, Firewall, RAM-only Stealth-Modus) und eine **Entwickler- und KI-Workstation** (Code-Editor mit Python und JavaScript, lokales Mini-LLM).

**Status:** in aktiver Entwicklung. Meilensteine bis M7c sind fertig und getestet, als Nächstes kommt M7d.

---

## Features

- **Monolithischer Kernel** in C/C++ und x86_64-Assembly, sicherheitskritische Teile in **Rust** (`no_std`)
- **Preemptives Multitasking**, 4-Level-Paging, getrennte Adressräume, NX, SMEP/SMAP
- **Capability-basiertes App-Sandboxing**: jeder Syscall wird geprüft, Berechtigungen bestätigt man per Popup
- **TTFS**: eigenes Dateisystem mit Verschlüsselung auf Blockebene
- **Stealth / RAM-only-Modus**: TTOS läuft komplett im Arbeitsspeicher und hinterlässt nichts auf der Festplatte
- **Netzwerk**: TCP/IP-Stack (smoltcp), Kernel-Firewall, Treiber für E1000 und VirtIO-Net
- **Desktop**: Fenster-Compositor, Top-Bar, Dock, Light- und Dark-Mode
- **Eingebaute Runtimes**: MicroPython und QuickJS (JavaScript/TypeScript), dazu das UI-Framework **TT-UI**
- **TT-AI**: lokales Mini-LLM (llama2.c) oder eine Bridge zum Host, z. B. zu Ollama

### Apps im Dock

| App | Zweck |
| :--- | :--- |
| **TT-Term** | Terminal & Shell |
| **TT-Code** | Code-Editor mit Run-Button (Python / JS / TS) |
| **TT-Files** | Dateimanager |
| **TT-Sec** | Security-Suite (Firewall, Netzwerk-Monitor, Pentest-Tools) |
| **TT-AI** | KI-Assistent |
| **TT-Monitor** | Prozess- und Systemmonitor |
| **TT-Settings** | Einstellungen |

---

## Bauen & Starten

**Voraussetzungen:** Python 3, LLVM (`clang`, `clang++`, `ld.lld`), Rust nightly mit dem Target `x86_64-unknown-none`, QEMU (`qemu-system-x86_64`). NASM und xorriso sind optional.

Das läuft direkt unter Windows und auch unter Linux oder WSL2.

```bash
python scripts/build_iso.py                     # baut alles und erzeugt ttos-1.0.iso
python scripts/build_iso.py --run               # startet TTOS in QEMU
python scripts/build_iso.py --run --stealth     # startet im RAM-only Stealth-Modus
python scripts/build_iso.py --test              # automatische Tests in QEMU
python scripts/build_iso.py --release           # baut die Release-ISO nach build/release/
```

Mit `make` geht es auch: `make iso`, `make run`, `make run-stealth`, `make test`, `make release`.

---

## Projektstruktur

```text
boot/          Limine-Konfiguration
kernel/        Kernel (Arch, Speicher, Prozesse, Treiber, GUI, Syscalls, Apps)
rust_modules/  Rust-Module: TTFS, Crypto, Netzwerk/Firewall, Sandbox, AI-Bridge
userspace/     libttos, Runtimes, TT-UI, TT-AI, Apps
scripts/       Build-, Test- und Hilfsskripte
docs/          Architektur- und Design-Spezifikationen
```

## Dokumentation

- [PLAN.md](PLAN.md) – Vision & Gesamtübersicht
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) – Kernel- & Systemarchitektur
- [docs/TTFS_SPEC.md](docs/TTFS_SPEC.md) – Dateisystem & Stealth-Modus
- [docs/SECURITY.md](docs/SECURITY.md) – Sandboxing, Firewall, TT-Sec
- [docs/GUI_AND_APPS.md](docs/GUI_AND_APPS.md) – Desktop, TT-UI & Apps
- [docs/ROADMAP.md](docs/ROADMAP.md) – Entwicklungs-Roadmap
