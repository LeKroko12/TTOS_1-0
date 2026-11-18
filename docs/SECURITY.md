# TTOS 1.0 – Cyber-Security, Privacy & Pentesting (`SECURITY.md`)

Da **TTOS 1.0** gezielt als sicheres **Cyber-Security-, Privacy- und Entwickler-Betriebssystem** konzipiert ist, ist Sicherheit kein nachträgliches Plugin, sondern tief im Kernel (in **Rust**) und in der Desktop-Oberfläche verankert.

---

## 1. App-Sandboxing & Capability-Berechtigungssystem

Obwohl TTOS für maximale Geschwindigkeit einen monolithischen Kernel nutzt, läuft jede Anwendung (sowohl native Binaries als auch Python-/JS-Apps) in einer **Kernel-Sandbox**.

### 1.1 Funktionsweise der Capabilities
Jeder Prozess besitzt in seiner Kernel-Prozessstruktur (`ProcessControlBlock`) eine von Rust verwaltete **Capability-Bitmaske & Pfad-Whitelist**:

| Capability-Flag | Bedeutung | Standard für neue/eigene Apps |
| :--- | :--- | :--- |
| `CAP_UI_WINDOW` | Darf ein eigenes Fenster auf dem Desktop öffnen | Erlaubt |
| `CAP_FS_HOME_PROJECT` | Lese-/Schreibzugriff auf den eigenen Projektordner | Erlaubt |
| `CAP_FS_FULL_HOME` | Zugriff auf alle Dateien in `/home/` | **Fragt Benutzer (Popup)** |
| `CAP_FS_VAULT` | Zugriff auf `/home/vault/` (Tresor) | **Fragt Benutzer + Passwort** |
| `CAP_FS_SYSTEM` | Schreibzugriff auf `/system/` oder `/apps/` | **Blockiert (Nur System-Root)** |
| `CAP_NET_OUTBOUND` | Ausgehende Netzwerkverbindungen (TCP/UDP/ICMP) | **Fragt Benutzer (Popup)** |
| `CAP_NET_RAW_SNIFF` | Raw-Sockets, Packet-Sniffing & Port-Scanning | **Nur für `TT-Sec` / nach Freigabe** |
| `CAP_AI_ACCESS` | Zugriff auf das `TT-AI` Subsystem | Erlaubt |

### 1.2 Interaktive Berechtigungs-Popups (macOS-Stil)
Versucht ein Skript oder eine App (z. B. ein in `TT-Code` geschriebenes Python-Skript), ohne Berechtigung auf das Netzwerk oder fremde Ordner zuzugreifen:
1. Der Syscall wird im Kernel pausiert.
2. Der Window-Compositor blendet ein **cleanes Berechtigungs-Dialogfenster** ein:
   > **„Das Skript `scanner.py` möchte auf das Netzwerk (Raw-Socket) zugreifen.“**
   > `[ Blockieren ]` `[ Einmal erlauben ]` `[ Immer erlauben ]`
3. Erst nach Klick des Nutzers gibt der Rust-Sandbox-Guard den Syscall frei oder liefert `EPERM` (Permission Denied) zurück.

---

## 2. Integrierte Kernel-Firewall & Live-Netzwerk-Monitor

Der gesamte Netzwerkverkehr läuft über das Rust-Modul `net_sec` (basierend auf `smoltcp`).

### 2.1 Live-Indikator in der Top-Bar
Oben rechts in der Systemleiste (Top-Bar) befindet sich permanent das **Firewall- & Traffic-Widget**:
- Zeigt in Echtzeit die aktuelle **Upload-/Download-Rate** (z. B. `↑ 12 KB/s ↓ 145 KB/s`) und die Anzahl aktiver Verbindungen.
- **Farbcodierter Status-Punkt:**
  - **Grün:** Normaler Betrieb, Firewall aktiv.
  - **Gelb/Orange:** Neue ausgehende Verbindung wartet auf Freigabe.
  - **Rot:** Blockierter Verbindungsversuch oder **Kill-Switch (Offline-Lock)** aktiv.
- **Ein-Klick Network Kill-Switch:** Ein Klick auf das Top-Bar-Icon klappt ein Kurzmenü auf, in dem mit einem Schalter sofort jeglicher Netzwerkverkehr auf Kernel-Ebene gekappt werden kann.

### 2.2 Regelwerk der Firewall
- **Default-Deny für eingehende Verbindungen:** Keine offenen Ports nach außen, solange der Nutzer sie nicht explizit in `TT-Sec` freigibt.
- **Prozess-gebundene Filterung:** Im Gegensatz zu einfachen Port-Firewalls weiß die TTOS-Firewall genau, **welcher Prozess (PID / App-Name)** ein Paket sendet.

---

## 3. Die `TT-Sec` Security- & Pentesting-Suite

**`TT-Sec`** ist eine der 7 Haupt-Applikationen im Dock von TTOS 1.0 und vereint vier mächtige Sicherheits-Werkzeuge unter einer aufgeräumten, cleanen Oberfläche (mit Tabs an der linken Seite):

### Modul 1: Firewall & Process-Connections
- Übersicht aller laufenden Prozesse mit aktivem Netzwerkzugriff, Ziel-IP, Port, Protokoll und übertragenen Bytes.
- Möglichkeit, einzelne Verbindungen oder Prozesse mit einem Klick zu trennen oder dauerhaft zu blockieren.

### Modul 2: Network Scanner & Port-Inspector (Pentesting)
- Eingebauter, schneller **TCP/UDP/ICMP Port- & Host-Scanner** für das lokale Netzwerk / Test-Umgebungen:
  - Scannt Ziel-IPs oder Subnetze nach offenen Ports.
  - Zeigt Service-Banner (z. B. HTTP, SSH, Custom Services) übersichtlich als Tabelle an.
  - Exportiert Scan-Ergebnisse auf Wunsch direkt nach `/home/security_reports/`.

### Modul 3: Live Packet-Sniffer (Mini-Wireshark)
- Liest über das Kernel-Raw-Interface live Ethernet-, IPv4-, TCP-, UDP- und ICMP-Pakete mit.
- Filterbar nach Protokoll, IP-Adresse oder Port.
- Klickt man ein Paket an, zeigt die untere Hälfte den **Hex- & ASCII-Payload** des Pakets sauber formatiert an.

### Modul 4: Hex-Editor & Crypto-/Hash-Swiss-Army-Knife
- **Hex-Inspector:** Öffnet beliebige Dateien oder Binaries im Hexadezimal- und ASCII-Format, hebt Header (z. B. ELF-Binaries, TTFS-Header) farblich hervor und erlaubt Byte-genaues Bearbeiten.
- **Crypto- & Hash-Rechner:**
  - Berechnet sofort **SHA-256, SHA-512, BLAKE3** und **MD5** von Texten oder Dateien.
  - Ver- und entschlüsselt Dateien oder Textblöcke mit **ChaCha20-Poly1305** oder **AES-256** und enthält einen Base64 / Hex Encoder & Decoder sowie einen sicheren Passwort-/Key-Generator (gespeist aus dem Hardware-RNG).
