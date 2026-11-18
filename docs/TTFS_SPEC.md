# TTOS 1.0 – Dateisystem-Spezifikation (`TTFS_SPEC.md`)

**TTFS (TTOS File System)** ist das eigens für TTOS entworfene 64-Bit-Dateisystem mit **nativer Verschlüsselung und Authentifizierung auf Block-Ebene**. Es wird vollständig in **Rust (`#![no_std]`)** implementiert, um Speicher- und Pufferfehler beim Parsen von Dateisystem-Strukturen auszuschließen.

---

## 1. Design-Ziele von TTFS

1. **Zero-Trust auf Block-Ebene:** Jeder Daten- und Metadaten-Block (außer dem unverschlüsselten Superblock-Header mit Salt/Nonce) ist kryptografisch verschlüsselt und mit einem Authentifizierungs-Tag (MAC) gegen Manipulation geschützt.
2. **Klare, robuste Struktur:** Einfach zu implementieren, resistent gegen Datenkorruption und optimiert für 4-KiB-Blöcke (`4096 Bytes`).
3. **Nahtlose Integration mit dem Stealth-Modus:** Über das **Virtual File System (VFS)** arbeitet TTFS exakt gleich, egal ob die Blöcke auf einer echten Festplatte (AHCI/VirtIO) oder im flüchtigen Arbeitsspeicher (Stealth RAM-Disk) liegen.

---

## 2. Platten-Layout von TTFS (4-KiB Blockgröße)

Eine `TTFS`-Partition ist in logische Blöcke zu je **4096 Bytes (4 KiB)** unterteilt:

```text
+--------------------+------------------------+------------------------+-------------------------+---------------------------+
| Block 0            | Block 1 .. M           | Block M+1 .. N         | Block N+1 .. K          | Block K+1 .. Ende         |
| TTFS Superblock    | Freispeicher-Bitmap    | Inode-Tabelle          | Journal / Transaktionen | Daten-Blöcke              |
| (Magic, Salt, KDF) | (Verschlüsselt)        | (Verschlüsselt)        | (Verschlüsselt)         | (Verschlüsselt pro Block) |
+--------------------+------------------------+------------------------+-------------------------+---------------------------+
```

### 2.1 Block 0: Der TTFS Superblock
Der Superblock enthält die Parameter, um das Dateisystem beim Booten zu erkennen und den Master-Key abzuleiten:

| Offset | Größe | Feld | Beschreibung |
| :--- | :--- | :--- | :--- |
| `0x00` | 8 Bytes | `magic` | Magic-String: `"TTFS_1.0"` (`0x545446535F312E30`) |
| `0x08` | 4 Bytes | `version` | Format-Version (`1`) |
| `0x0C` | 4 Bytes | `block_size` | `4096` Bytes |
| `0x10` | 8 Bytes | `total_blocks` | Gesamtanzahl der 4-KiB-Blöcke auf dem Medium |
| `0x18` | 8 Bytes | `inode_count` | Maximale Anzahl an Inodes (Dateien/Ordner) |
| `0x20` | 32 Bytes | `kdf_salt` | Zufälliges 256-Bit Salt für die Schlüsselableitung (Argon2id / PBKDF2) |
| `0x40` | 24 Bytes | `master_nonce` | Nonce für den verschlüsselten Volume-Master-Key |
| `0x58` | 48 Bytes | `encrypted_vmk`| Mit dem Benutzer-Passwort verschlüsselter 256-Bit Volume-Master-Key (inkl. 16-Byte Poly1305 Auth-Tag) |
| `0x88` | 3960 B | `reserved` | Reserviert / Padding bis 4096 Bytes |

---

## 3. Kryptografie-Design (Rust Crypto-Core)

- **Algorithmus:** **ChaCha20-Poly1305** (oder **XChaCha20-Poly1305** / **AES-256-GCM**) aus reinem, auditiertem Rust-Code (`no_std`).
  - *Vorteil von ChaCha20-Poly1305:* Extrem schnell in Software auf jeder `x86_64` CPU (auch in QEMU ohne spezielle AES-NI Flags) und bietet gleichzeitig **Authenticated Encryption (AEAD)** – erkennt also sofort, wenn ein Angreifer außerhalb von TTOS Bytes auf der Festplatte verändert hat!
- **Schlüssel-Hierarchie:**
  1. Beim Booten im *Normal Mode* zeigt TTOS einen cleanen Entsperr-Bildschirm an.
  2. Aus dem Passwort + `kdf_salt` wird der Schlüssel abgeleitet, der den **Volume-Master-Key (VMK)** entsperrt.
  3. Jeder 4-KiB-Block `B` wird mit dem `VMK` und einer aus der Block-Nummer + Generation abgeleiteten Nonce ver- und entschlüsselt.

---

## 4. Inode-Struktur (Dateien & Verzeichnisse)

Jede Datei und jedes Verzeichnis wird durch eine **256 Byte große Inode** repräsentiert (16 Inodes passen exakt in einen 4-KiB-Block):

- `inode_id` (`u64`): Eindeutige ID (Inode `1` ist immer das Wurzelverzeichnis `/`).
- `file_type` (`u8`): `1 = Datei`, `2 = Verzeichnis`, `3 = Symlink`, `4 = Geschütztes App-Bundle (.ttapp)`.
- `permissions` (`u32`): Klassische Rechte + **TTOS Sandbox-Flags** (z. B. `SYSTEM_ONLY`, `USER_READ`, `ENCRYPTED_VAULT`).
- `size_bytes` (`u64`): Exakte Dateigröße in Bytes.
- `created_at` / `modified_at` (`u64`): Unix-Timestamps (Sekunden seit 1970).
- `direct_blocks[12]` (`u64[12]`): Direkte Zeiger auf die ersten 12 Datenblöcke (bis 48 KiB pro Datei ohne Indirektion – ideal für Skripte, Configs und Icons).
- `indirect_block` (`u64`): Zeiger auf einen Block voller 64-Bit Blocknummern (für Dateien bis ~2 MiB).
- `double_indirect_block` (`u64`): Für große Dateien (bis mehrere Gigabyte, z. B. lokale KI-Modelle).

---

## 5. Verzeichnis-Hierarchie in TTOS 1.0 (VFS)

Über das **Virtual File System (VFS)** sieht der Nutzer in `TT-Files` und `TT-Term` eine aufgeräumte, moderne Struktur:

```text
/
├── system/                  # Kernel-Konfiguration, Schriftarten, Themes & System-Libraries (geschützt)
├── apps/                    # Installierte TTOS-Programme (.ttapp Pakete)
│   ├── TT-Term.ttapp
│   ├── TT-Code.ttapp
│   ├── TT-Files.ttapp
│   ├── TT-Sec.ttapp
│   ├── TT-AI.ttapp
│   ├── TT-Monitor.ttapp
│   └── TT-Settings.ttapp
├── home/                    # Benutzerverzeichnis (Standard-Arbeitsbereich)
│   ├── projects/            # Python- & TypeScript-Projekte für TT-Code
│   ├── documents/           # Notizen & Berichte
│   ├── security_reports/    # Gespeicherte Scans & Analysen aus TT-Sec
│   └── vault/               # Extra geschützter Tresor-Ordner
├── models/                  # Lokale Mini-LLM Gewichte für TT-AI (Offline-Modus)
└── tmp/                     # Flüchtiger RAM-Speicher (wird beim Neustart immer gelöscht)
```

---

## 6. Der Stealth / RAM-Only Privacy-Modus

Ein zentrales Alleinstellungsmerkmal von TTOS 1.0 ist der **Stealth-Modus**:

1. **Aktivierung:**
   - Entweder direkt beim Booten im Limine-Menü (*„Boot TTOS in Stealth RAM-Only Mode“*) oder per Klick auf das **Stealth-Shield-Icon** in der Top-Bar (Neustart in den RAM-Modus).
2. **Funktionsweise:**
   - Der Kernel erstellt im Arbeitsspeicher eine **ephemere TTFS-Instanz** (mit einem zufällig beim Booten per Hardware-RNG `RDRAND` generierten 256-Bit-Schlüssel, der nirgendwo gespeichert wird).
   - Alle physischen SATA/AHCI/NVMe/VirtIO-Festplattentreiber werden im Kernel-Sandbox-Guard auf **Hardware-Block** gesetzt.
   - In der oberen Systemleiste (Top-Bar) leuchtet das **Stealth-Indikator-Badge** (z. B. Violett/Grün: `STEALTH: RAM-ONLY`).
3. **Spurloses Ausschalten (Zero-Trace Shutdown):**
   - Beim Herunterfahren oder Ausschalten überschreibt der Kernel den genutzten RAM-Bereich mit Nullen und schaltet das System per ACPI ab. Auf der Festplatte wurde kein einziges Bit verändert.
