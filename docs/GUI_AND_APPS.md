# TTOS 1.0 – Grafische Oberfläche (GUI), KI & Standard-Apps (`GUI_AND_APPS.md`)

Dieses Dokument beschreibt das **Klassisch-Cleane Desktop-Design** von **TTOS 1.0**, den Aufbau des Grafik-Compositors, das `TT-UI` Entwicklungs-Toolkit, das hybride KI-System `TT-AI` sowie alle 7 vorinstallierten Standard-Apps im Dock.

---

## 1. Desktop-Design: „Klassisch Clean“ (macOS-inspiriert)

TTOS 1.0 startet direkt in eine hochauflösende, flüssige Desktop-Umgebung mit klaren Formen, sanften Schatten, abgerundeten Fensterecken (`10px` Radius) und hochwertiger Anti-Aliased-Schrift.

### 1.1 Bildschirm-Aufteilung

```text
+--------------------------------------------------------------------------------------------------+
| [TT]  TT-Code   Datei  Bearbeiten  Ausführen          [STEALTH: OFF] [FW: OK ↓12KB/s] [AI] 14:32 | <-- Top-Bar (28px)
+--------------------------------------------------------------------------------------------------+
|                                                                                                  |
|      +--------------------------------------------------------------------+                      |
|      | (x) (-) (+)               TT-Code – scanner.py                     |                      |
|      +--------------------------------------------------------------------+                      |
|      | 1 | import tt_ui, tt_net                                           |                      |
|      | 2 |                                                                |                      |
|      | 3 | win = tt_ui.Window("Port Check", 400, 300)                     |                      |
|      | 4 | ...                                            [ ▶ Ausführen ] |                      |
|      +--------------------------------------------------------------------+                      |
|                                                                                                  |
|                  +--------------------------------------------------------+                      |
|                  |  [AI] TT-AI Spotlight: „Scanne Port 80 auf 10.0.2.2“   |                      |
|                  +--------------------------------------------------------+                      |
|                                                                                                  |
|                    +--------------------------------------------------+                          |
|                    | [Term] [Code] [Files] [Sec] [AI] [Mon] [Settings]|                          | <-- Dock (56px)
|                    +--------------------------------------------------+                          |
+--------------------------------------------------------------------------------------------------+
```

1. **Top-Bar (Oben, `28px` Höhe):**
   - **Links:** `[TT]` System-Menü (Über TTOS, Sperren, Stealth-Reboot, Neustart, Ausschalten), Name der aktuell fokussierten App und deren Schnellmenü.
   - **Rechts:**
     - **Stealth-Status-Badge:** Zeigt an, ob `TTFS Persistent` oder `STEALTH: RAM-ONLY` aktiv ist.
     - **Firewall & Netzwerk-Widget:** Echtzeit-Traffic + 1-Klick Network-Kill-Switch.
     - **KI-Button (`[AI]`):** Öffnet die `TT-AI` Spotlight-Suchleiste (auch per `Alt + Leertaste` oder `Super + Space`).
     - **Uhrzeit & Datum.**

2. **Arbeitsfläche & Fenster-Manager (Mitte):**
   - Frei verschiebbare, überlappende Fenster mit Z-Order (Anklicken holt ein Fenster in den Vordergrund).
   - **Titelleiste links mit 3 runden Ampel-Buttons (macOS-Stil):**
     - **Rot:** Fenster schließen.
     - **Gelb:** Fenster ins Dock minimieren.
     - **Grün:** Fenster auf Vollbild (zwischen Top-Bar und Dock) maximieren.

3. **Das Dock (Unten zentriert, schwebend):**
   - Abgerundetes, leicht transparentes Dock mit den 7 Haupt-Apps.
   - Ein kleiner Punkt unter einem Icon zeigt an, dass die App gerade geöffnet ist.

### 1.2 Farbpaletten (Light Mode & Dark Mode)
Über `TT-Settings` (oder per Schnellumschalter in der Top-Bar) kann jederzeit ohne Neustart zwischen **Clean Light** und **Clean Dark** gewechselt werden:

| Element | Clean Light Mode (Standard) | Clean Dark Mode |
| :--- | :--- | :--- |
| **Desktop-Hintergrund** | Sanfter Farbverlauf (`#E8EEF5` → `#C9D6EA`) | Edles Tiefgrau/Blau (`#161922` → `#0F1117`) |
| **Fenster-Hintergrund** | Reines Weiß (`#FFFFFF`) mit feinem Rahmen (`#D0D7DE`) | Dunkles Anthrazit (`#1E222D`) mit Rahmen (`#323846`) |
| **Top-Bar & Dock** | Milchglas-Weiß (`#F6F8FA`, 90% Deckkraft) | Milchglas-Dunkel (`#181B24`, 90% Deckkraft) |
| **Primärfarbe (Akzent)** | Klassisches System-Blau (`#007AFF`) | Leuchtendes System-Blau (`#0A84FF`) |
| **Textfarbe** | Tiefes Anthrazit (`#1D1D1F`) | Klares Weiß (`#F5F5F7`) |

---

## 2. Das `TT-UI` App-Framework (für Python & TypeScript/JS)

Damit man in TTOS 1.0 in Sekunden eigene grafische Programme und Security-Tools bauen kann, bringt das Betriebssystem das **`TT-UI` SDK** mit. Es bindet die eingebetteten Runtimes (**MicroPython** und **QuickJS**) direkt an den C++ Window-Compositor an.

### Beispiel: Eine eigene Fenster-App in 10 Zeilen Python (`app.py`):
```python
import tt_ui

app = tt_ui.Window(title="Hallo TTOS", width=360, height=220)
label = app.add_label("Willkommen auf TTOS 1.0!", x=20, y=30)
input_box = app.add_input(placeholder="Ziel-IP eingeben...", x=20, y=70, width=320)

def on_click():
    label.set_text(f"Prüfe Ziel: {input_box.get_text()} ...")

app.add_button("Scan starten", x=20, y=120, on_click=on_click)
app.run()
```
Dasselbe API steht identisch in **JavaScript / TypeScript** (`new tt_ui.Window(...)`) zur Verfügung!

---

## 3. Hybride KI-Architektur (`TT-AI`)

`TT-AI` ist sowohl als **Spotlight-Leiste** (`Alt + Space`) als auch als vollwertige Dock-App verfügbar und arbeitet im **Hybrid-Modus**:

```mermaid
flowchart LR
    User["Benutzer (Spotlight-Bar oder TT-AI App)"] --> Router["TT-AI Router (im Kernel/Userspace)"]
    Router -->|Offline / Stealth-Modus| LocalLLM["Lokales Mini-LLM im RAM (z. B. llama2.c / TinyLlama GGUF)"]
    Router -->|Online / Dev-Modus| Bridge["QEMU Serial / TCP Host-Bridge"]
    Bridge --> HostAI["Großes Modell (Ollama auf Host-PC oder Cloud-API)"]
```

1. **Modus A – 100% Lokal im RAM (Offline & Stealth-kompatibel):**
   - Eine direkt in C/C++ kompilierte Inferenz-Engine (basierend auf der ultraleichten `llama2.c` / `ggml` Architektur ohne externe Abhängigkeiten) lädt ein kompaktes, quantisiertes Sprachmodell aus `/models/` direkt in den RAM.
   - Funktioniert komplett ohne Internetverbindung und selbst im **Stealth RAM-Only Modus**.
   - Unterstützt zusätzlich sofortige **System-Kommandos** (z. B. *„Öffne TT-Sec und scanne 10.0.2.2“*, *„Wechsle in den Dark Mode“*, *„Erstelle ein neues Python-Skript in TT-Code“*).
2. **Modus B – Host- & Cloud-Bridge:**
   - Wenn maximale KI-Leistung für komplexes Coding oder Code-Reviews gewünscht ist, leitet `TT-AI` Anfragen verschlüsselt über das Netzwerk oder die QEMU-Serial-Bridge an ein großes Modell auf dem Host-System (z. B. lokales **Ollama**) oder eine API weiter.

---

## 4. Die 7 vorinstallierten Standard-Apps im Dock

| Nr. | App-Name | Funktion & Highlights |
| :--- | :--- | :--- |
| **1** | **`TT-Term`** (Terminal & TT-Shell) | Modernes Terminal mit Farb-Support, Tab-Vervollständigung, Befehlshistorie, eingebauten System-/Security-Befehlen (`ls`, `cat`, `ps`, `netstat`, `ttsec`, `ai`) und direkter interaktiver Python- & JS-REPL. |
| **2** | **`TT-Code`** (Entwickler-IDE) | Code- & Text-Editor mit Zeilennummern, Syntax-Highlighting für **Python, TypeScript/JS, C/C++ und Rust**, Datei-Baum an der Seite, integriertem Mini-Output-Terminal und einem blauen **`[ ▶ Run ]`-Button** oben rechts, der das aktuelle Skript sofort als Fenster- oder Konsolen-App startet. |
| **3** | **`TT-Files`** (Datei-Explorer) | Grafischer Dateimanager im macOS-Finder-Stil: Seitenleiste mit Schnellzugriff (`Home`, `Projects`, `Vault`, `Apps`, `System`), Icon- und Listenansicht, Anzeige des `TTFS`-Verschlüsselungsstatus und Doppelklick zum Öffnen von Dateien/Apps. |
| **4** | **`TT-Sec`** (Security- & Pentesting-Center) | Das Herzstück für Cyber-Security: **1. Live-Firewall & Prozess-Verbindungen**, **2. Port- & Netzwerk-Scanner**, **3. Live Packet-Sniffer (Hex/ASCII)**, **4. Hex-Editor & Crypto/Hash-Rechner (SHA-256, ChaCha20)**. |
| **5** | **`TT-AI`** (KI-Assistent & Smart-Launcher) | Vollwertiges Chat-Fenster + globales Spotlight-Overlay (`Alt + Space`): Erklärt und generiert Python/JS-Code (mit *„In TT-Code öffnen“*-Button), analysiert Netzwerk-Pakete aus `TT-Sec` und steuert das Betriebssystem per natürlicher Sprache. |
| **6** | **`TT-Monitor`** (System- & Task-Manager) | Echtzeit-Diagramme für **CPU-Auslastung**, **RAM-Verbrauch** (inkl. Kernel-Heap vs. Userspace), aktive **Sandbox-Capabilities** pro Prozess und ein Button zum sofortigen Beenden (`Kill`) einzelner Prozesse. |
| **7** | **`TT-Settings`** (System-Einstellungen) | Zentrale Steuerung für: **Erscheinungsbild** (Clean Light / Clean Dark Mode, Hintergrundbilder, Bildschirmauflösung), **Sicherheit & Sandbox** (App-Berechtigungen verwalten, Stealth-Mode-Konfiguration), **TTFS-Verschlüsselung** (Passwort ändern, Tresor sperren) und **Tastaturlayout** (DE QWERTZ / US QWERTY). |
