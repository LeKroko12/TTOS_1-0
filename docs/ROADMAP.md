# TTOS 1.0 – Entwicklungs-Roadmap & Build-Guide (`ROADMAP.md`)

Dieses Dokument gliedert die Entwicklung von **TTOS 1.0** in **7 klar abgrenzbare Meilensteine (Phasen)**. Jede Phase liefert ein ausführbares und in **QEMU** testbares Ergebnis.

---

## 1. Entwicklungsumgebung (WSL2 + QEMU unter Windows)

Gebaut wird TTOS in **WSL2 (Ubuntu)**, während **QEMU** (entweder direkt unter Windows oder via WSLg) das Betriebssystem mit grafischem Fenster anzeigt.

### Benötigte Pakete in WSL2 (Ubuntu):
```bash
sudo apt update
sudo apt install -y build-essential clang lld nasm xorriso mtools git curl qemu-system-x86
# Rust Toolchain (mit x86_64-unknown-none Target für Bare-Metal Kernel-Module):
curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh
rustup target add x86_64-unknown-none
```

### Geplanter Ein-Befehl-Workflow:
- `make iso` – Kompiliert Assembly, C/C++ Kernel, Rust-Subsysteme (`libttos_rust.a`), packt die Apps & das `TTFS`-Image und erzeugt `ttos-1.0.iso`.
- `make run` – Startet `ttos-1.0.iso` direkt in QEMU mit Full-HD-Framebuffer, Sound/Netzwerk (`e1000`) und verbundener `TTFS`-Festplatte.
- `make run-stealth` – Startet TTOS direkt im **Stealth / RAM-Only Privacy-Modus** ohne Festplatte.

---

## 2. Die 7 Phasen bis TTOS 1.0

```mermaid
flowchart TD
    P1["Phase 1: Bootloader (Limine), 64-Bit Kernel-Core & Framebuffer-Grafik"] --> P2
    P2["Phase 2: Speicherverwaltung (PMM/VMM/Heap), Interrupts, Maus & Tastatur"] --> P3
    P3["Phase 3: Klassisch-Cleaner Dock-Desktop (Top-Bar, Dock, Fenster-Compositor)"] --> P4
    P4["Phase 4: Rust-Integration, Verschlüsseltes TTFS & Stealth RAM-Only Modus"] --> P5
    P5["Phase 5: Multitasking, App-Sandboxing & Eingebettete Runtimes (Python/JS + TT-UI)"] --> P6
    P6["Phase 6: Netzwerk-Stack (Rust), Firewall, TT-Sec Suite & Hybride TT-AI"] --> P7
    P7["Phase 7: Feinschliff aller 7 Dock-Apps, Light/Dark Themes & TTOS 1.0 Release"]
```

---

### Phase 1: Fundament, Bootloader & Erste Grafik
**Ziel:** TTOS bootet in QEMU über Limine in den 64-Bit-Modus und zeichnet den ersten Hintergrund sowie Text auf den Bildschirm.
- [ ] Projekt-Struktur (`kernel/`, `rust_modules/`, `boot/`, `Makefile`) anlegen.
- [ ] **Limine Bootloader** einbinden (`Normal Mode` & `Stealth RAM-Only Mode` im Bootmenü).
- [ ] Kernel-Einstiegspunkt (`kmain` in C++) und serielle Debug-Ausgabe (`COM1` für Logs im Terminal).
- [ ] Hochauflösenden **Linear Framebuffer** (z. B. `1280x800` / `1920x1080`) initialisieren.
- [ ] Anti-Aliased Font-Renderer & Grundformen (abgerundete Rechtecke, Farbverläufe, Schatten) implementieren.

---

### Phase 2: Hardware-Basis, Speicher & Eingabegeräte (Maus/Tastatur)
**Ziel:** Der Kernel verwaltet seinen Arbeitsspeicher sicher und man kann den Mauszeiger flüssig über den Bildschirm bewegen sowie tippen.
- [ ] **GDT** (Global Descriptor Table) und **IDT** (Interrupt Descriptor Table) in `x86_64` Assembly & C++ einrichten.
- [ ] **PMM** (Physical Memory Manager mit Secure Page Zeroing), **VMM** (4-Level Paging) und **Kernel-Heap** (`kmalloc` / `new`).
- [ ] **PIT / APIC Timer** für Systemzeit und flüssige 60-FPS Bildschirm-Updates.
- [ ] **PS/2 Tastatur-Treiber** (DE QWERTZ & US QWERTY) und **Maus-Treiber** (inkl. sanftem Mauszeiger-Rendering).

---

### Phase 3: Der „Klassisch Cleane“ Dock-Desktop (Window-Compositor)
**Ziel:** Das visuelle Herzstück von TTOS steht – mit Top-Bar, schwebendem Dock und verschiebbaren Fenstern im macOS-Stil.
- [ ] **Double-Buffered Compositor** mit Dirty-Rectangle-Optimierung (kein Flackern).
- [ ] **Top-Bar (oben):** `[TT]` Menü, aktiver App-Titel, Status-Badges (Stealth, Firewall, KI) und Live-Uhr.
- [ ] **Schwebendes Dock (unten):** Icons für die 7 Standard-Apps mit Hover-Effekt und Aktiv-Punkt.
- [ ] **Window-Manager:** Fenster mit abgerundeten Ecken, Schatten, Titelleiste und den 3 runden Fenster-Buttons (Schließen, Minimieren, Maximieren).
- [ ] **Theme-Engine:** Umschaltung zwischen **Clean Light Mode** und **Clean Dark Mode**.

---

### Phase 4: Rust-Integration, `TTFS` Dateisystem & Stealth-Modus
**Ziel:** Das in Rust geschriebene, auf Block-Ebene verschlüsselte Dateisystem `TTFS` und der spurlose RAM-Only-Modus laufen.
- [ ] Rust `no_std` Kernel-Crate (`rust_modules/`) aufsetzen und per FFI an den C++ Kernel linken.
- [ ] **Virtual File System (VFS)** mit der Verzeichnisstruktur (`/system`, `/apps`, `/home`, `/models`, `/tmp`).
- [ ] **TTFS (TTOS File System)** in Rust implementieren:
  - 4-KiB Block-Layout, Superblock, Inode-Tabelle.
  - **ChaCha20-Poly1305** Block-Verschlüsselung & Passwort-Entsperrdialog beim Booten.
- [ ] **ATA / AHCI Festplatten-Treiber** sowie **Stealth RAM-Disk** (100% RAM-Betrieb mit Hardware-Write-Block).
- [ ] App Nr. 3 (**`TT-Files`**) fertigstellen, um durch Ordner zu navigieren und Dateien zu öffnen.

---

### Phase 5: Multitasking, Sandbox & Entwickler-Plattform (`TT-Term`, `TT-Code`, `TT-UI`)
**Ziel:** Mehrere Programme laufen gleichzeitig in isolierten Sandboxes; Python- und JS-Skripte können direkt im Editor geschrieben und als Fenster-App gestartet werden.
- [ ] **Preemptive Scheduler** (Multitasking) und System-Call-Interface (`SYSCALL`).
- [ ] **Rust Sandbox-Guard:** Capability-Prüfung pro Prozess + interaktive **Berechtigungs-Popups** auf dem Desktop.
- [ ] App Nr. 1 (**`TT-Term`**) mit der `TT-Shell` und App Nr. 6 (**`TT-Monitor`** Task-Manager) implementieren.
- [ ] **MicroPython** & **QuickJS** Runtimes + das **`TT-UI` Toolkit** (Fenster, Buttons, Textfelder per Skript erstellen) einbetten.
- [ ] App Nr. 2 (**`TT-Code`**) mit Syntax-Highlighting und dem direkten **`[ ▶ Run ]`-Button** fertigstellen.

---

### Phase 6: Netzwerk, Firewall, `TT-Sec` & Hybride KI (`TT-AI`)
**Ziel:** TTOS wird zur vollwertigen Cyber-Security- und KI-Workstation.
- [ ] **E1000 / VirtIO-Net Netzwerktreiber** + Rust TCP/IP-Stack (`smoltcp`).
- [ ] **Kernel-Firewall & Live-Traffic-Monitor** in der Top-Bar (inkl. 1-Klick Network-Kill-Switch).
- [ ] App Nr. 4 (**`TT-Sec`**) fertigstellen:
  - Firewall-Verbindungsübersicht
  - Port- & Netzwerk-Scanner
  - Live Packet-Sniffer (Hex/ASCII)
  - Hex-Editor & Crypto/Hash-Rechner (SHA-256, BLAKE3, ChaCha20)
- [ ] **Hybrides `TT-AI` System** & App Nr. 5 (**`TT-AI`** + `Alt + Space` Spotlight-Bar):
  - Lokale Mini-LLM-Engine im RAM (für Offline/Stealth-Modus & Systemsteuerung).
  - Host-/API-Bridge über Serial/Netzwerk für große Sprachmodelle (z. B. lokales Ollama auf dem Host).

---

### Phase 7: Feinschliff, `TT-Settings` & TTOS 1.0 Release
**Ziel:** Alle 7 Apps arbeiten nahtlos zusammen, System-Einstellungen sind komplett und das fertige ISO-Image ist bereit.
- [ ] App Nr. 7 (**`TT-Settings`**) fertigstellen (Design-Umschalter Light/Dark, Sandbox-Berechtigungen, TTFS-Passwort & Tresor, Tastaturlayout).
- [ ] Vorinstallierte Beispiel-Projekte in `/home/projects/` (Beispiel-Portscanner in Python, Beispiel-GUI-App in JS/TS).
- [ ] Performance-Optimierung (Bootzeit unter 2 Sekunden in QEMU, flüssige 60 FPS im Desktop).
- [ ] Finaler Systemtest (Normal Mode & Stealth Mode) und Erstellung des **TTOS 1.0 Release-ISO**.
