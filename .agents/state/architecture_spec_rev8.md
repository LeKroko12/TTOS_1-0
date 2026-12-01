# TTOS 1.0 – Architektur-Spezifikation (Interface-Vertrag)

**Revision 8 · Stand 2026-11-29 · Owner: System-Architekt · Gültig für Meilenstein M6b „TT-AI lokal“ (nach M7a, vor M7b)**

> Verbindlich für Orchestrator und alle Worker. Rangfolge bei Widersprüchen:
> (1) diese Spec → (2) FROZEN-Header (§12.1) → (3) Archiv Rev 7 (`.agents/state/architecture_spec_rev7.md`) → (4) Archiv Rev 6 (`…_rev6.md`) → (5) Archiv Rev 5 (`…_rev5.md`) → (6) `docs/*.md` → (7) `PLAN.md`.
> Rev 8 ersetzt Rev 7. **Alle Verträge aus Rev 7 (M7a) gelten weiter**, soweit Rev 8 sie nicht ausdrücklich ändert (Liste: §14, A80 ff.). Der Stand im Arbeitsverzeichnis (M7a, abgenommen, **noch nicht committet**) ist der Ist-Stand und darf nicht regressieren.
> Steht bei einem Abschnitt nur „unverändert (Rev 7 §x)“, gilt er **wörtlich** wie im Archiv Rev 7. Verweist Rev 7 dort auf „Rev 6 §x“ bzw. „Rev 5 §x“, gilt das jeweilige Archiv.
> Die Abschnittsnummern §4.3, §4.4, §4.6, §5.4, §5.6, §6, §6.4, §7, §7.6, §8.4 und §10 werden von FROZEN-Headern zitiert und bleiben stabil. **Neue Abschnitte in Rev 8:** §2.10, §2.11, §4.8, §4.9, §5.13, §6.12, §7.18–§7.20, §8.12, §8.13, §10.10, §11.8.
> **Diese Welle setzt M6b um.** M7b bleibt Vorschau (§13.7) und wird **nicht** implementiert.
> Die `tasks.json` aus der M7a-Welle ist **veraltet**. Der Orchestrator ersetzt sie nach §0.3.

---

## 0. Lagebild & Auftrag

### 0.1 Ist-Stand (am 29.11.2026 im Arbeitsverzeichnis geprüft)

| Bereich | Stand |
|---|---|
| M7a komplett (Rev 7) | implementiert und **abgenommen**: `python scripts/build_iso.py --test` (Lauf A mit E1000, 24 Marker, Lauf B mit VirtIO/statischer IP/Persistenz, 21 Marker), `--test --stealth` (22 Marker, Disk-Image unberührt) und `--release` (Smoke-Boot, ACPI-Power-Button, 17 Marker). **Nicht committet** (letzter Commit `eecf10c` = M6). |
| Fixes nach der M7a-Welle (`cr_kernel_core.md`) | Release-Smoke schloss den QEMU-Monitor-Socket mit ungelesenen Daten (Windows-RST verwarf `system_powerdown`). Jetzt: Antwort bis zum `(qemu)`-Prompt lesen, dann `shutdown(SHUT_WR)`. Die konservativen Auslegungen aus `cr_kernel_core.md` (M7a, Nr. 1–16) und `cr_sched_abi.md` (M7a, Nr. 1–9) gelten ab Rev 8 als normativ (A101). |
| KI | Nur die Host-Bridge über COM2 (`ai_bridge`, Rev 6 §7.15). Genau **eine** Anfrage gleichzeitig. `AI_ASK` (Nr. 44) braucht `NET`. TT-AI-App pollt `ttai_read` in `on_tick` (alle 100 ms). Ohne Bridge: Offline-Regelmodus. Der Spotlight-Eintrag `ASSISTANT` übergibt nur an TT-AI (keine Antwort in der Leiste). |
| Syscalls | 0–44, `TTOS_SYS_COUNT` = 45 (`static_assert` in `syscall.cpp`). |
| Caps | Bit 0–9, `TTOS_CAP_ALL_DEFINED = 0x3FF`, Bit 10 im Kommentar für `NET_RAW` (M7b) reserviert. AUTO = `CONSOLE|GUI|SYSINFO`. |
| `/models` | Verzeichnis in TTFS (beim Formatieren angelegt). `ttsb_cap_for_path("/models…")` → `FS_SYSTEM` (hart verweigert). |
| Große Dateien | `TTOS_FILE_MAX` = 48 KiB. `OPEN` liefert für größere Dateien (auch aus der Initrd) `TOOBIG`. `READ` kennt keine Offsets. Es gibt nur ein Limine-Modul (`initrd.tar`). |
| Userspace | C11 mit `-O2`, SSE2 erlaubt (Ring 3 hat FXSAVE, E12 gilt nur für den Kernel). libm: `sqrtf`, `fabsf`, `floorf` … vorhanden, **kein** `expf`, `powf`, `cosf`, `sinf` (die `double`-Varianten gibt es). libc: `bsearch`, `qsort`, `calloc`, `clock_gettime(CLOCK_REALTIME)` vorhanden, **kein** `sscanf`, kein `mmap`, kein `<sys/mman.h>`, `<fcntl.h>`, `<unistd.h>`. |
| Adressraum | `as_map_phys` (FROZEN `address_space.hpp`) bildet fremde physische Frames ab und gibt sie bei `as_destroy` nicht frei. `Pmm::hhdm_offset()` existiert. |
| Test | Stealth-Lauf A nutzt die COM2-KI-Attrappe und `aitest=1` wie der Normallauf. |
| Umgebung | Windows nativ, LLVM unter `C:\Program Files\LLVM\bin`, QEMU unter `C:\Program Files\qemu` (TCG, **ohne KVM**), Rust nightly. **Kein WSL**. Trend-Micro-Ordnerschutz auf `Documents` (blockiert selbst gebaute Host-Programme beim Schreiben dorthin und teils beim Start aus `%TEMP%`). |

**Vom Architekten am 29.11.2026 geprüft (Fakten für §2.10, §11.8):**

| Artefakt | Quelle | Pin | Größe | SHA-256 |
|---|---|---|---|---|
| `run.c` | `https://raw.githubusercontent.com/karpathy/llama2.c/<commit>/run.c` | Commit `350e04fe35433e6d2941dce5a1f53308f87058eb` (2024-05-29, Spitze von `master`) | 38545 | `9c4f2d5c6ae01b71726d1cc37530d71e60bff0ec7cc012565f16a43c1ca658bd` |
| `LICENSE` (llama2.c, MIT, „Copyright (c) 2023 Andrej“) | wie oben | wie oben | 1063 | `e87b912002f04cdfa837eaf7f70548ab79b9cb62a285495edf575f3da875aec4` |
| `stories260K.bin` | `https://huggingface.co/karpathy/tinyllamas/resolve/<rev>/stories260K/stories260K.bin` | Revision `0bd21da7698eaf29a0d7de3992de8a46ef624add` | 1056540 | `b0a507e7ad0f626624f17112325e66691f9076d622e1d3274d103d00299f2696` |
| `tok512.bin` | `…/resolve/<rev>/stories260K/tok512.bin` | wie oben | 6227 | `037cb335abb25d1fa9e8ecae30ed2a3a8ace9302862ebcdc05d51a6bbb10c312` |
| `readme.md` (stories260K) | `…/resolve/<rev>/stories260K/readme.md` | wie oben | 2804 | `b743d79e10d9fdd57686aaef8fbb8ac337672dc0e098f9aebe672e4faea06ba4` |
| `stories15M.bin` (optional) | `…/resolve/<rev>/stories15M.bin` | wie oben | 60816028 | `cd590644d963867a2b6e5a1107f51fad663c41d79c149fbecbbb1f95fa81f49a` |
| `tokenizer.bin` (llama2.c, 32000 Tokens, optional für stories15M) | `https://raw.githubusercontent.com/karpathy/llama2.c/<commit>/tokenizer.bin` | Commit wie oben | 433869 | `50a52ef822ee9e83de5ce9d0be0a025a773d019437f58b5ff9dcafb063ece361` |

- **Lizenzen:** llama2.c: MIT. `karpathy/tinyllamas`: Modellkarte `license: mit` (keine eigene LICENSE-Datei im Repo). Trainingsdaten TinyStories (`roneneldan/TinyStories`): CDLA-Sharing-1.0 (arXiv:2305.07759). Alle Angaben gehen in die Release-Unterlagen (§2.9).
- **Modell stories260K:** Header (7 × int32) = `dim 64, hidden_dim 172, n_layers 5, n_heads 8, n_kv_heads 4, vocab_size 512 (positiv = geteilte Klassifikator-Gewichte), seq_len 512`. Tokenizer: `max_token_length` 7, 512 Einträge.
- **Referenzlauf:** Eine Python-Referenz (double) reproduziert die Greedy-Ausgabe aus `readme.md` exakt. Für den Testprompt sind die erwartete Ausgabe und der kleinste Logit-Abstand in §11.8 festgehalten (Abstand ≥ 0,071, Float32-Abweichungen liegen bei ~1e-5, die Greedy-Folge ist also robust).
- **Rechenaufwand:** ~0,26 M Multiply-Adds pro Token. Unter TCG werden einige zehn Tokens pro Sekunde erwartet (nicht automatisch geprüft, nur geloggt).

### 0.2 Ziel von M6b

Die Vorschau „M6b TT-AI lokal“ (Rev 6 §13.7, Rev 7 §13.7) wird umgesetzt. Nach M6b gilt:

- **Lokale Mini-LLM-Engine** `/bin/llm.elf`: Port von llama2.c (gepinnter Commit, unverändert vendored, Hash in `runtimes.lock`), läuft in **Ring 3** mit SSE2-Float. Drei Betriebsarten: CLI (TT-Term), `--selftest` (deterministischer Test) und `--serve` (vom Kernel bei Bedarf gestarteter Dienst) (§7.18).
- **Modell-Container:** zweites Limine-Modul `boot():/boot/models.tar`, nur lesend unter `/models` eingebunden (`ModelStore`, §5.13). Standardmodell **TinyStories stories260K** (MIT), größere Modelle per Build-Option (`--model stories15M`, §2.11). Die Release-ISO enthält das Modell.
- **Syscall `MAP_FILE` (Nr. 45):** bildet eine Datei eines Boot-Moduls (`/bin`, `/share`, `/models`) ohne Kopie nur lesend in den Adressraum ab. Damit lassen sich Dateien über 48 KiB lesen (§4.8).
- **Streaming-Anfragen:** Syscall `AI_STREAM` (Nr. 46: SUBMIT/READ/CANCEL/INFO) liefert Antworten Stück für Stück. `AI_ASK` (Nr. 44) bleibt die blockierende Variante desselben Anfragewegs. Der Kernel spricht mit der Engine über `AI_SERVE` (Nr. 47, nur der Engine-Prozess) (§4.9).
- **Routing lokal / Host** in `ai_bridge` (§8.12): Einstellung in TT-Settings > KI, dauerhaft in `/system/sandbox.db` (Byte 21, §8.10). Standard: **Stealth-Modus → lokal**, Normalmodus → Host, falls COM2 vorhanden, sonst lokal.
- **Neue Cap `ai`** (Bit 10, AUTO bei Deklaration): lokale KI-Anfragen und Lesen unter `/models` (§9.1, §9.3). Die Host-Route braucht weiterhin `net`.
- **Streaming-Anzeige** Token für Token in TT-AI (§7.19) und in der Alt+Space-Spotlight-Leiste (Antwortmodus, §6.12).
- **Automatischer Test:** deterministische Generierung (Temperatur 0, fester Prompt) gegen eine gepinnte Ausgabe und eine Python-Referenz, Streaming über `AI_STREAM` im lokalen Modus, Route-Persistenz in Lauf B, Stealth-Lauf ohne COM2 mit lokaler Route (§11).

Abnahme (§11): `python scripts/build_iso.py --test` (Lauf A + B), `--test --stealth` und `--release` bestehen.

**Entscheidungen:**

| Punkt | Entscheidung | Begründung |
|---|---|---|
| Ort der Inferenz | Ring 3 (`/bin/llm.elf`), nie im Kernel | Kernel bleibt ohne SSE (E12). Ein Fehler der Engine beendet nur ihren Prozess. Sandbox und FXSAVE-Isolation sind erprobt. |
| Kopplung Kernel ↔ Engine | Dienstprozess mit Pull-Modell (`AI_SERVE` TAKE/EMIT/DONE), Start bei Bedarf durch pid 0 | Kein IPC-Framework nötig. Streaming entsteht ohne Umweg, weil jedes `EMIT` sofort in den Antwortpuffer von `ai_bridge` geht, den TT-AI, Spotlight und `AI_STREAM` ohnehin lesen. Nur der vom Kernel gestartete pid darf bedienen. |
| Großdatei-Syscall | `MAP_FILE` statt `READ_AT` | Modelle (1 MB bis 60 MB) liegen schon im RAM (Limine-Modul). Zero-Copy spart den doppelten Speicher, `as_map_phys` existiert. TTFS-Dateien bleiben bei `OPEN`/`READ` (≤ 48 KiB). |
| Format des Modell-Containers | USTAR wie die Initrd, Parser in C++ (`initrd.cpp`, sched_abi) | Vertrauenswürdiges Boot-Modul von der ISO, gleiche Regeln wie `initrd.tar` (Rev 5 §5.2). Kein neuer Parser. |
| `/models` | Boot-Modul überdeckt das TTFS-Verzeichnis `/models`, nur lesend | Modelle sind öffentliche, unveränderliche Daten. Das alte TTFS-Verzeichnis bleibt unberührt im Volume (Kompatibilität), ist aber nicht mehr erreichbar. |
| Cap | neue Cap `ai` (Bit 10), **AUTO** bei Deklaration, nicht dauerhaft speicherbar; `/models` lesen → `ai` | Lokale Inferenz verlässt den Rechner nicht und braucht nur CPU. Ein Popup pro Skript wäre Lärm. Die Deklaration im Manifest bleibt Pflicht. `NET_RAW` (M7b) rückt auf Bit 11. |
| Host-Route | nur wenn die Einstellung „Host“ ist **und** `net` erteilt ist | Wer „lokal“ wählt (Privatsphäre), dem kann kein Programm die Host-Route aufzwingen. |
| Standard-Route | Stealth → lokal. Normal → Host bei vorhandenem COM2, sonst lokal | Auftrag „im Stealth-Modus ist lokal der Standard“. Ohne COM2 wäre die Host-Route nie nutzbar. |
| Persistenz der Route | Byte 21 im Kopf von `sandbox.db` (bisher reserviert = 0), Version bleibt 1 | M7a-Dateien bleiben ladbar (0 = „nicht gesetzt“). Kein neues Dateiformat. |
| Vendoring | Dateien einzeln gepinnt (llama2.c-Commit, HF-Revision), SHA-256 in `runtimes.lock`, stories260K im Repo, stories15M nur in `build/downloads/` | Danach offline baubar. 1 MB im Repo ist vertretbar, 60 MB nicht. |
| Port | `upstream/run.c` **unverändert**, Anpassung nur über `-include`-Compat-Header und eigene Loader/Schleife im Port | Gleiche Disziplin wie MicroPython/QuickJS (Upstream unangetastet, Hash prüfbar). |
| Mathe | `expf/powf/cosf/sinf` im Port als `(float)exp((double)x)` usw., `-ffp-contract=off`, kein `-ffast-math` | libm bleibt unverändert (Owner rust_drivers). Deterministisch, nah an der Python-Referenz. |
| Test-Erwartung | gepinnte Token-IDs und Text (§11.8) im Gast **und** Python-Referenz `scripts/llm_ref.py` auf dem Host | Prüfung ohne SHA-256 im Gast, Gegenprobe unabhängig von Gast-Code. |
| Stealth-Test | ohne COM2 (kein zweiter `-serial`), ohne `aitest=1` | Belegt „Stealth nutzt lokal ohne COM2“. |
| Neue Crates | **keine** | `Cargo.toml` bleibt unverändert. |

**Nicht Teil von M6b:** Python-/JS-Bindungen für `AI_STREAM` (nur `ttos.ai_ask` nutzt das Routing automatisch), GGUF, Quantisierung (int8), Chat-Modelle, Modellwahl pro Anfrage in der GUI, GPU, alles aus M7b (§13.7).

### 0.3 Regeln für den Orchestrator

1. Gib genau die 5 Schlüssel `kernel_core`, `sched_abi`, `rust_drivers`, `wm`, `shell_ui` aus. Jeder Schlüssel bekommt genau das Paket §13.1 bis §13.5.
2. Jeder Aufgabentext beginnt mit: *„Lies `.agents/state/architecture_spec.md` (Revision 8) vollständig, insbesondere §0.4, §12 und §13.0. Für Abschnitte mit dem Vermerk ‚unverändert (Rev 7 §x)‘ gilt `.agents/state/architecture_spec_rev7.md`, für dortige Verweise ‚Rev 6 §x‘ bzw. ‚Rev 5 §x‘ die Archive `…_rev6.md` bzw. `…_rev5.md`. Setze Paket §13.n vollständig um. Keine Rückfragen.“* Danach folgen die Kernpunkte des Pakets, die Ownership-Liste aus §12.2 und die Symbol-Checkliste.
3. Erfinde keine neuen Schnittstellen und verschiebe keine Dateien zwischen Workern.

### 0.4 Regeln für alle Worker (verbindlich)

1. bis 7.: unverändert (Rev 7 §0.4 Nr. 1–7).
8. **Kein Regress:** Alle Funktionen, Marker und Prüfungen bis M7a (`[selftest] 1–37`, `[py] 1–17`, `[js] 1–19`, `[ts] 1–10`, `[pynet]`, `[jsnet]`, `[nettest]`, `mathtest`, `fpustress`, Host-Prüfungen, Lauf B, Release-Smoke) funktionieren unverändert, außer den in §11.3 ausdrücklich geänderten Stealth-Erwartungen (A88). Selftest-Prüfung 9 (`deny_cap_net`) bleibt gültig.
9. unverändert (Rev 7 §0.4 Nr. 9).
10. **Netzwerkzugriff:** Kein Worker braucht Internet, **außer sched_abi einmalig** für `python scripts/fetch_runtimes.py --only llama2c` und `--only models` (Quellen und Hashes §0.1, §2.10). Weicht ein Hash ab: Abbruch (Exit 1), nichts übernehmen, im CR notieren. Neue Crates und Änderungen an `rust_modules/vendor/`, `Cargo.toml`, `Cargo.lock` sind verboten.
11. **Lehren aus M6 und M7a (normativ):**
    - Cargo-Target-Verzeichnis nur über `rust_target_dir()` (Windows: `%LOCALAPPDATA%\TTOS_1-0\rust-target`), auch in der Selbstprüfung (`--target-dir` im Temp-Verzeichnis).
    - Große Rust-Structs (u. a. `NetCore`, Capture-Ring, `sandbox.db`-Tabellen, Tresor-Puffer, **die lokalen KI-Puffer aus §8.12**) werden **nie** zur Laufzeit per Wert konstruiert oder zugewiesen. Erlaubt: `const { … }`, Rücksetzen Feld für Feld, Schleifen. Prüfung mit `llvm-objdump -d`: kein Frame > 4 KiB.
    - `JS_NewTypedArray` immer mit 3 argv.
    - MicroPython `time`: nur `time`, `ticks_ms`, `ticks_diff`, `sleep`, `sleep_ms`, `localtime`.
    - **Sockets und Pipes in Host-Skripten** (Harness, Monitor, Bridge) nie mit ungelesenen Daten schließen, von deren Verarbeitung durch die Gegenstelle man abhängt: erst bis zum erwarteten Ende lesen, dann `shutdown(SHUT_WR)`, dann schließen.
    - **Selbst gebaute Host-Programme** (Host-Tests, `rustc --test`) nur unter `%LOCALAPPDATA%\TTOS_1-0\hosttest\<worker>` ausführen, nie unter `Documents` oder `%TEMP%`. Blockiert der Virenschutz trotzdem: im Bericht vermerken (kein Fehler der Welle), Python-Skripte sind davon nicht betroffen.

### 0.5 Hinweise zur Pipeline (für den Nutzer, nicht für Worker)

| ID | Befund | Empfehlung |
|---|---|---|
| P1 | `agent_pipeline.py` überschreibt diese Datei mit der End-Ausgabe des Architekten. Rev 7 liegt als `.agents/state/architecture_spec_rev7.md` im Archiv (vom Architekten vor dieser Ausgabe angelegt), Rev 6 und Rev 5 ebenso. | Alle drei Archive nicht löschen, alle committen. |
| P4 | Die veraltete `tasks.json` wird nur ersetzt, wenn der Orchestrator durchläuft. | Bricht er ab, die Datei vor `--resume` löschen. |
| P5/P11 | Der Build-Schritt der Pipeline ruft `wsl make` auf und scheitert immer. | Ergebnis ignorieren, §11.1 manuell ausführen. |
| P6 | `build/`, `*.iso`, `__pycache__` sind teilweise eingecheckt. | `.gitignore` (Entscheidung des Nutzers). |
| P12 | Der Test öffnet Ports auf `127.0.0.1`. | Windows-Firewall-Abfragen dürfen abgelehnt werden. |
| P13 | `--test` dauert länger (zwei QEMU-Läufe, zusätzlich zwei LLM-Generierungen, erwartet 6–9 min unter TCG). | – |
| P14 | Trend Micro blockiert frisch gebaute Host-Programme in `Documents`/`%TEMP%`. | Regel §0.4.11. |
| **P15** | M7a ist **nicht committet**. Die Welle ändert viele derselben Dateien. | Vor dem Start der Welle M7a committen (Entscheidung des Nutzers), sonst ist ein Rückweg schwer. |
| **P16** | sched_abi lädt einmalig von `raw.githubusercontent.com` und `huggingface.co` (§2.10). `userspace/models/stories260K/stories260K.bin` (1 MB, binär) wird Teil des Repos. | Internet für diesen Worker zulassen. `stories15M` (60 MB) landet nur in `build/downloads/` und wird nie committet. |

---

## 1. Systemüberblick & Schnittstellen-Matrix

```text
Ring 3   /bin/llm.elf (--serve: KI-Dienst | CLI | --selftest)   /bin/python.elf  /bin/qjs.elf  selftest ...
            │ MAP_FILE (/models/*)  AI_SERVE (TAKE/EMIT/DONE)         │ AI_ASK / AI_STREAM     │
         userspace/libttos (ttos_map_file, ttos_ai_*, ttos_ai_serve_*, §10.10) ─────────────────┘
            │  int 0x80  (§4.4, §4.8, §4.9)                                Userspace-ABI (§10)
════════════╪═════════════════════════════════════════════════════════════════════════════════════
Ring 0      ▼
         kernel/syscall   sys_ai (45 MAP_FILE, 46 AI_STREAM, 47 AI_SERVE), AI_ASK-Routing (sched_abi)
         kernel/proc      llm_service_poll (Start/Reaping der Engine), Exit-Hook ttai_proc_exited
         kernel/gui       Spotlight-Antwortmodus, [AI]-Knopf                                   (wm)
         kernel/apps      TT-AI (Streaming, Route), TT-Settings > KI, TT-Term `ai`, launcher_answer_* (shell_ui)
         kernel/fs        Vfs: /models → ModelStore (rust_drivers) · Initrd + ModelStore (sched_abi)
            │  extern "C"  (§8, abi/kernel_rust.h)
         rust_modules     ai_bridge: Host-Slot (COM2) + lokaler Slot + Routing + Serve-Zustandsmaschine
                          sandbox: Cap ai, /models→ai, sandbox.db Byte 21 (Route)          (rust_drivers)
         kernel/mm, drivers   unverändert (as_map_phys, Pmm::hhdm_offset)                   (kernel_core)
════════════════════════════════════════════════════════════════════════════════════════════════════
Boot     Limine v8: Modul 1 initrd.tar, Modul 2 models.tar → kmain (§3)                     (kernel_core)
Host     build_iso.py: models.tar, llm.elf, Tests (Referenz llm_ref.py), Release + Lizenzen (kernel_core)
```

| Grenze | Mechanismus | Vertrag | Dateien |
|---|---|---|---|
| Limine → Kernel | zwei Module (`initrd.tar`, `models.tar`) | §3, §5.13 | `main.cpp`, `boot/limine.conf`, `initrd.hpp` |
| Kernel ↔ Ring 3 | `int 0x80`, C11-ABI-Header | §4.4–§4.9, §10 | `abi/{types,syscall,fs,proc,win,caps,net,ai}.h`, `ttos.h` |
| Kernel ↔ KI-Engine (Ring 3) | `AI_SERVE` (Pull), nur Engine-pid | §4.9, §7.18, §8.12 | `abi/ai.h`, `sys_ai.cpp`, `rust_modules/ai_bridge` |
| C++ ↔ Rust | `extern "C"`, (ptr, len), `TTOS_ERR_*` | §8 | `abi/kernel_rust.h`, `rust_modules/abi.rs` |
| C++ ↔ C++ (zwischen Workern) | FROZEN-C++-Header | §5, §7, §10.10 | wie Rev 7, dazu `initrd.hpp` (ModelStore), `proc.hpp` (`llm_service_poll`), `vfs.hpp` (`module_file`), `registry.hpp` (`launcher_answer_*`) |
| Engine-Port ↔ llama2.c | `-include`-Compat-Header, Upstream unverändert | §7.18 | `userspace/runtimes/llama2c/**` |
| Gast ↔ Test-Harness | Serial-Marker, Referenzwerte | §11 | `scripts/build_iso.py`, `scripts/llm_ref.py` |
| Gast ↔ Host-KI | Zeilenprotokoll über COM2 | Rev 6 §7.15 | unverändert |

**Welche Sprache wofür:** wie Rev 7 §1. Neu: Die Inferenz ist C11 in Ring 3 (Port von llama2.c). Der Modell-Container wird wie die Initrd in C++ geparst. Routing und Anfrage-Zustände liegen in Rust (`ai_bridge`).

---

## 2. Build- & Toolchain-Vertrag

### 2.1 Kanonischer Build

`python scripts/build_iso.py` bleibt der einzige kanonische Build. Wie Rev 7 §2.1, ergänzt:

| Aufruf | Wirkung |
|---|---|
| `… [--model <name>[,<name>…]]` | **neu**, kombinierbar mit allen Modi: Modelle für `models.tar` (§2.11). Standard `stories260K`. `stories260K` ist immer enthalten. Der erste genannte Name wird Standardmodell (`/models/default`). |

Zusätzliche Ausgaben: `build/models.tar`, `build/user/llm.elf`, `build/release/models.tar`, `build/release/THIRD_PARTY.txt`.

### 2.2 Flags

- Kernel C++, Rust, Userspace C, MicroPython, QuickJS: unverändert (Rev 7 §2.2).
- **llama2.c-Port** (`scripts/build_llm.py`, §2.10): Userspace-C-Flags (Rev 5 §2.2) plus `-ffp-contract=off`. Verboten: `-ffast-math`, `-Ofast`, `-mfma`, `-march=…`. Für `upstream/run.c` zusätzlich `-include <port>/llm_compat.h`, `-I<port>/compat`, `-Dmain=llama2c_upstream_main` und genau diese Warnungs-Ausnahmen (nur für diese eine Datei): `-Wno-unused-parameter -Wno-unused-function -Wno-sign-compare -Wno-unused-variable -Wno-unused-but-set-variable`. Port-Dateien bauen ohne Ausnahmen warnungsfrei mit `-Wall -Wextra`.

### 2.3 NASM-Subset

unverändert (Rev 7 §2.3).

### 2.4 Userspace-Konvention

Wie Rev 7 §2.4. Neu bzw. geändert:

| Quelle | Ziel in `initrd.tar` |
|---|---|
| `scripts/build_llm.py` → `llm.elf` | `bin/llm.elf` |
| `userspace/runtimes/llama2c/app.manifest` | `bin/llm.manifest` (`name=llm`, `caps=console,ai`, `description=TT-AI lokale Engine (llama2.c)`) |
| `userspace/apps/selftest/app.manifest` | `bin/selftest.manifest` (Caps um `ai` erweitert) |
| `userspace/runtimes/{micropython,quickjs}/app.manifest` | Caps um `ai` erweitert |
| von `build_iso.py` erzeugt | `share/THIRD_PARTY.txt` (§2.9, gleicher Inhalt wie in der Release) |

Erwartet nach M6b: etwa 64 Initrd-Einträge (Grenze 256). `models.tar` ist **kein** Teil der Initrd (eigenes Modul, §2.11).

### 2.5 Selbstprüfung pro Worker (schreibt nichts nach `build/`)

Wie Rev 7 §2.5. Ergänzungen:

```text
llm-Port : python -c "import sys; sys.path.insert(0,'scripts'); import build_llm; ..." -> build_objects(...)
           nach <TEMP>/llm, dann Testlink llm.elf in <TEMP> mit libttos/libm (wie build_iso)
Referenz : python scripts/llm_ref.py --check   (prueft die gepinnten Werte aus §11.8, reines Python)
Host-Exe : nur unter %LOCALAPPDATA%\TTOS_1-0\hosttest\<worker> (§0.4.11)
```

### 2.6–2.8

unverändert (Rev 7 §2.6–§2.8).

### 2.9 Release-Build (Owner kernel_core)

Wie Rev 7 §2.9, geändert bzw. ergänzt:

1. Schritt 3: Die Release-Initrd **enthält** `bin/llm.elf` und `bin/llm.manifest` (Produktprogramm, kein Testprogramm) und `share/THIRD_PARTY.txt`. Die Ausschlussliste bleibt unverändert.
2. Schritt 5: Die Release-ISO enthält `boot/models.tar` (gleicher Inhalt wie `B/models.tar`, Kopie nach `B/release/models.tar`). Kontrolle: Enthält `models.tar` kein `stories260K/model.bin` → `RuntimeError`.
3. Schritt 6: `SHA256SUMS` zusätzlich mit `models.tar` und `THIRD_PARTY.txt`. `RELEASE.txt`: `spec=8` statt `spec=7`, zusätzlich je eine Zeile `model <name> params=<p> sha256=<hex von model.bin> license=MIT` pro Modell und `engine llama2.c 350e04fe35433e6d2941dce5a1f53308f87058eb license=MIT`.
4. **Neu: `B/release/THIRD_PARTY.txt`** (ASCII, von `build_iso.py` erzeugt, identisch zu `share/THIRD_PARTY.txt`). Abschnitte in dieser Reihenfolge, jeweils Name, Version/Pin, Lizenz, Quelle:
   - `Limine` (BSD-2-Clause), Version aus `build/limine/` bzw. dem bekannten Download
   - `MicroPython 1.24.1` (MIT), `QuickJS 2025-04-26` (MIT)
   - `llama2.c` Commit `350e04fe35433e6d2941dce5a1f53308f87058eb` (MIT, „Copyright (c) 2023 Andrej“), danach der vollständige Text aus `userspace/runtimes/llama2c/upstream/LICENSE`
   - je Modell: `TinyStories <name>` aus `huggingface.co/karpathy/tinyllamas`, Revision `0bd21da7698eaf29a0d7de3992de8a46ef624add`, `License: MIT (model card)`, `Training data: TinyStories (roneneldan/TinyStories), CDLA-Sharing-1.0, arXiv:2305.07759`, SHA-256 von `model.bin` und `tokenizer.bin`
   - Rust-Crates: je vendorter Crate eine Zeile `<name> <version> <license>` (Feld `license` aus `rust_modules/vendor/<crate>/Cargo.toml`, fehlt es: `see crate`)

### 2.10 Vendoring von llama2.c und Modellen (neu, normativ, Owner sched_abi)

**Ablage (danach offline baubar):**

| Pfad | Inhalt |
|---|---|
| `userspace/runtimes/llama2c/upstream/run.c` | unverändert, 38545 Byte, SHA-256 siehe §0.1 |
| `userspace/runtimes/llama2c/upstream/LICENSE` | unverändert |
| `userspace/runtimes/llama2c/upstream/VERSION` | eine Zeile `llama2.c 350e04fe35433e6d2941dce5a1f53308f87058eb 2024-05-29` |
| `userspace/runtimes/llama2c/port/**` | TTOS-Port (§7.18) |
| `userspace/runtimes/llama2c/app.manifest` | §2.4 |
| `userspace/models/stories260K/stories260K.bin`, `tok512.bin`, `readme.md` | unverändert, Hashes §0.1 |
| `userspace/models/NOTICE.txt` | ASCII: Herkunft (URL, Revision), Lizenz (MIT laut Modellkarte), Trainingsdaten (TinyStories, CDLA-Sharing-1.0), Hinweis „stories15M wird nur bei Bedarf nach build/downloads/models/ geladen“ |

**`userspace/runtimes/runtimes.lock`** bekommt genau diese Zeilen (Format bleibt 3 Felder `<name> <version> sha256=<hex>`, `crate:`-Zeilen unberührt):

```text
file:llama2c/run.c 350e04fe35433e6d2941dce5a1f53308f87058eb sha256=9c4f2d5c6ae01b71726d1cc37530d71e60bff0ec7cc012565f16a43c1ca658bd
file:llama2c/LICENSE 350e04fe35433e6d2941dce5a1f53308f87058eb sha256=e87b912002f04cdfa837eaf7f70548ab79b9cb62a285495edf575f3da875aec4
model:stories260K/stories260K.bin 0bd21da7698eaf29a0d7de3992de8a46ef624add sha256=b0a507e7ad0f626624f17112325e66691f9076d622e1d3274d103d00299f2696
model:stories260K/tok512.bin 0bd21da7698eaf29a0d7de3992de8a46ef624add sha256=037cb335abb25d1fa9e8ecae30ed2a3a8ace9302862ebcdc05d51a6bbb10c312
model:stories260K/readme.md 0bd21da7698eaf29a0d7de3992de8a46ef624add sha256=b743d79e10d9fdd57686aaef8fbb8ac337672dc0e098f9aebe672e4faea06ba4
model-opt:stories15M/stories15M.bin 0bd21da7698eaf29a0d7de3992de8a46ef624add sha256=cd590644d963867a2b6e5a1107f51fad663c41d79c149fbecbbb1f95fa81f49a
model-opt:stories15M/tokenizer.bin 350e04fe35433e6d2941dce5a1f53308f87058eb sha256=50a52ef822ee9e83de5ce9d0be0a025a773d019437f58b5ff9dcafb063ece361
```

**`scripts/fetch_runtimes.py`** (einziger Netzwerkschritt, nie von `build_iso.py` aufgerufen):
- Neue Ziele: `--only llama2c` (`file:llama2c/*`), `--only models` (alle `model:`-Zeilen), `--only model:stories15M` (die `model-opt:`-Zeilen dieses Modells). Ohne `--only`: `micropython`, `quickjs`, `llama2c`, `models` (nie `model-opt`).
- Download nach `build/downloads/llama2c/<file>` bzw. `build/downloads/models/<name>/<file>` (übersprungen, wenn vorhanden), SHA-256 prüfen. Für `file:`, `model:`, `model-opt:` gibt es **kein TOFU**: fehlende Zeile oder Abweichung → Exit 1.
- Danach kopieren: `file:llama2c/*` → `userspace/runtimes/llama2c/upstream/`, `model:<m>/*` → `userspace/models/<m>/`. `model-opt:` bleibt in `build/downloads/models/<name>/`. `VERSION` und `NOTICE.txt` schreiben.
- Parser: `crate:`-Zeilen weiter ignorieren. `vendor_crates.verify_offline` liest weiterhin nur `crate:`-Zeilen (keine Änderung).
- URLs: §0.1 (Platzhalter `<commit>`/`<rev>` aus der Versionsspalte der Zeile). User-Agent generisch (`ttos-build/1.0`), keine persönlichen Daten.

**`scripts/build_llm.py`** (neu, sched_abi, Signatur FROZEN):

```python
def build_objects(cc: str, cflags: list[str], build_dir: Path) -> list[Path]:
    """Compile userspace/runtimes/llama2c (upstream/run.c with the compat include,
    port/*.c) into build_dir/user_obj/llama2c/ and return the object files.
    Verifies upstream/run.c and upstream/LICENSE against runtimes.lock first
    (offline); a mismatch or a missing file raises RuntimeError."""
```

`cflags` sind die Userspace-Flags aus `build_iso.py`. `build_objects` ergänzt selbst die Flags aus §2.2.

### 2.11 Modell-Container `models.tar` (neu, normativ, Owner kernel_core)

`build_iso.py` erzeugt `B/models.tar` bei **jedem** Build (dev, test, release), denn Limine bricht ab, wenn ein `module_path` fehlt.

1. **Prüfung:** SHA-256 jeder Quelldatei gegen `runtimes.lock` (`model:` bzw. `model-opt:`). Abweichung → `RuntimeError`. Fehlt ein optionales Modell in `build/downloads/models/<name>/` → `RuntimeError` mit Hinweis `python scripts/fetch_runtimes.py --only model:<name>`.
2. **Quellen:** `stories260K` aus `userspace/models/stories260K/` (`stories260K.bin` → `model.bin`, `tok512.bin` → `tokenizer.bin`). `stories15M` aus `build/downloads/models/stories15M/` (`stories15M.bin` → `model.bin`, `tokenizer.bin` → `tokenizer.bin`). Andere Namen → Fehler.
3. **Header-Prüfung** (28 Byte, 7 × int32 LE): Grenzen wie §7.18 Nr. 3, sonst `RuntimeError`.
4. **Inhalt** (USTAR, deterministisch: Einträge sortiert, `mtime` 0, `uid/gid` 0, `uname/gname` leer, Modus `0444` für Dateien, `0555` für Verzeichnisse):

| Pfad im Archiv | Inhalt |
|---|---|
| `README.txt` | ASCII: Liste der Modelle mit Parametern und Lizenz, Verweis auf `/share/THIRD_PARTY.txt` |
| `default` | eine Zeile: Name des Standardmodells + `\n` |
| `<name>/` | Verzeichnis |
| `<name>/model.bin` | Checkpoint (llama2.c-Format v0) |
| `<name>/tokenizer.bin` | Tokenizer (llama2.c-Format) |
| `<name>/info.txt` | ASCII-Zeilen `name=`, `format=llama2c-v0`, `params=260K` bzw. `15M`, `dim= hidden= layers= heads= kv_heads= vocab= seq=` (aus dem Header), `shared_classifier=<0\|1>`, `license=MIT`, `source=https://huggingface.co/karpathy/tinyllamas`, `revision=0bd21da7698eaf29a0d7de3992de8a46ef624add`, `dataset=TinyStories (CDLA-Sharing-1.0)`, `sha256_model=`, `sha256_tokenizer=` |
| `<name>/LICENSE.txt` | ASCII-Lizenzhinweis (MIT laut Modellkarte, Herkunft, Datensatz) |

5. Die ISO legt die Datei als `boot/models.tar` ab (Dev-ISO, Test-ISOs A und B, Release-ISO).
6. Log `[TTOS] models.tar: <n> Modelle (<namen>), <MiB> MiB, default=<name>`.

---

## 3. Boot-Vertrag

### 3.1 Limine-Requests

Wie Rev 7 §3.1. Der Modul-Request liefert jetzt zwei Module. `kmain` sucht jedes Modul über das Pfadende: `initrd.tar` (unverändert) und **`models.tar`** (erstes Modul, dessen Pfad auf `models.tar` endet).

### 3.2 `boot/limine.conf`

```text
timeout: 3

/TTOS 1.0 - Normal Mode (Persistent TTFS)
    protocol: limine
    path: boot():/boot/ttos.elf
    module_path: boot():/boot/initrd.tar
    module_path: boot():/boot/models.tar
    cmdline: mode=normal
    resolution: 1280x800x32

/TTOS 1.0 - Stealth / RAM-Only Privacy Mode
    protocol: limine
    path: boot():/boot/ttos.elf
    module_path: boot():/boot/initrd.tar
    module_path: boot():/boot/models.tar
    cmdline: mode=stealth
    resolution: 1280x800x32

/TTOS 1.0 - Stealth + Offline (Kill-Switch ab Boot)
    protocol: limine
    path: boot():/boot/ttos.elf
    module_path: boot():/boot/initrd.tar
    module_path: boot():/boot/models.tar
    cmdline: mode=stealth net=off
    resolution: 1280x800x32
```

(Eine führende Kommentarzeile bleibt erlaubt, CR kernel_core M7a Nr. 16.)

**Test-Configs** (`make_test_limine_conf`): wie Rev 7 §3.2, beide `module_path`-Zeilen bleiben erhalten. **Geändert:**
- Lauf A normal: ` selftest=1 nettest=<echo_port> aitest=1 testunlock=1 persist=1 poweroff=1` (unverändert)
- **Lauf A stealth: ` selftest=1 nettest=<echo_port> testunlock=1 persist=1 poweroff=1`** (ohne `aitest=1`)
- Lauf B: unverändert

**Release-Config:** wie Rev 7 §2.9 Schritt 4, beide `module_path`-Zeilen bleiben erhalten.

### 3.3 Kernel-Cmdline

unverändert (Rev 7 §3.3). Es gibt **kein** neues Token.

### 3.4 Boot-Reihenfolge in `kmain` (normativ)

Wie Rev 7 §3.4, geändert bzw. neu:

| # | Schritt | Marker (Serial, Teilstring) |
|---|---|---|
| 1 | wie Rev 7, aber **`TTOS_BUILD kind=<dev\|release> version=1.0.0 spec=8`** | `TTOS_BUILD kind=` |
| 5 | `Initrd::init(module)` (unverändert) | `TTOS_INITRD_OK files=<n>` |
| **5b** | **`ModelStore::init(module)`** mit dem Modul `models.tar` (§5.13). Fehlt es: Warnung `TTOS_MODELS_NONE`. | **`TTOS_MODELS_OK files=<n> models=<m> bytes=<b>`** |
| 8c | `Serial::init_com2()`, `ttai_init(present)`, **danach `ttai_local_init(available, stealth)`** mit `available = ModelStore::model_count() > 0 && Initrd::find("bin/llm.elf") != nullptr` (§8.12) | `TTOS_COM2_OK` / `TTOS_COM2_NONE`, **`TTOS_AI_ROUTE route=<local\|host> source=default local=<none\|idle>`** |

Alle übrigen Schritte unverändert.

### 3.5 Hauptschleife von pid 0

Wie Rev 7 §3.5, nach Schritt 4 (`ttai_poll()`) neu:

4b. **`proc::llm_service_poll(Timer::uptime_ms())`** (§7.18, E16)

### 3.6 Ablauf am Ende des Selftests

unverändert (Rev 7 §3.6). `Sbdb::boot_selftest(1)` speichert zusätzlich die Route (§8.12 „Test-Seed“).

---

## 4. CPU, Interrupts, Ausführungsmodell, Syscall-ABI

### 4.1 GDT/TSS, 4.2 IDT & ISR-Stub-Vertrag

unverändert (Rev 7 §4.1, §4.2).

### 4.3 Ausführungsmodell (normativ, zitiert von `proc.hpp` und `kernel_rust.h`)

E1–E15 wie Rev 7 §4.3. Neu:

- **E16 KI-Dienst:**
  1. Den Engine-Prozess `/bin/llm.elf --serve` startet **ausschließlich** `proc::llm_service_poll` in pid 0 (Hauptschleife §3.5 Schritt 4b), nie ein Syscall, IRQ oder App-Callback.
  2. `ttai_serve_*` ruft nur `kernel/syscall/sys_ai.cpp` mit dem pid des Aufrufers auf. Rust prüft `pid == engine_pid`, sonst `TTOS_ERR_PERM`.
  3. Die Engine hat keine Sonderrechte außer ihrem Manifest (`console`, `ai`). Sie bekommt keine Vorab-Freigabe.
  4. Wartende `AI_STREAM`-, `AI_SERVE`- und `AI_ASK`-Aufrufe blockieren nach E7 (restartable, Deadline). Sie warten nie im Kernel-Stack auf die Engine.
  5. Inferenz findet nie im Kernel statt (E12 bleibt: kein SSE in Ring 0).

### 4.4 Syscall-ABI (Grenze Kernel ↔ Ring 3, `abi/syscall.h` FROZEN, **erweitert in M6b**)

Konvention, Legende, Nr. 0–43 und FD-Regeln: unverändert (Rev 7 §4.4). **Geändert bzw. neu belegt:**

| Nr | Syscall | Cap | Blockiert | Ergebnis / Fehler (Kurzform) |
|---|---|---|---|---|
| 44 | `AI_ASK(prompt, plen, out, cap, to)` | **Route LOCAL → AI, HOST → NET** | ja | wie Rev 6, dazu `NOENT` (keine lokale Engine), `LIMIT` (eigener offener Stream auf derselben Route) (§4.6) |
| 45 | `MAP_FILE(path, plen, out_size*)` | Lese-Cap des Pfades (§9.3) | Prompt | User-VA der Daten (> 0). `NOENT`, `ISDIR`, `INVAL` (TTFS-Datei, Größe 0), `PERM`, `LIMIT`, `NOMEM`, `FAULT`, `NAMETOOLONG` (§4.8) |
| 46 | `AI_STREAM(op, id, buf, len, to)` | SUBMIT: Route LOCAL → AI, HOST → NET. INFO: SYSINFO. READ/CANCEL: Besitzer | ja | SUBMIT → id ≥ 1, READ → Bytes, 0 = fertig, CANCEL/INFO → 0 (§4.9) |
| 47 | `AI_SERVE(op, id, buf, len, to)` | nur Engine-pid (sonst `PERM`) | TAKE | READY/EMIT/DONE → 0, TAKE → id (§4.9) |

`TTOS_SYS_COUNT` = **48**. Nr. ≥ 48 → `NOSYS` (Belegung ab M7b, §13.7).

### 4.5 Grenze Kernel ↔ User: Speicherzugriffe

Wie Rev 7 §4.5. Zusätzlich: `MAP_FILE` kopiert keine Dateidaten (Abbildung über `as_map_phys`). Prompt- und Antwortdaten von `AI_STREAM`/`AI_SERVE`/`AI_ASK` laufen über `kmalloc`-Puffer (Stack-Budget 2 KiB), die nach Gebrauch genullt werden.

### 4.6 Netz-Syscalls: Semantik

Wie Rev 7 §4.6 (→ Rev 6 §4.6). **`AI_ASK` geändert:**

1. Prüfungen von `plen`, `cap`, `to`, Zeigern wie bisher.
2. **Route** = `ttai_route()` (Einstellung, §8.12).
3. Cap über den Prompt-Fluss §9.4: Route `LOCAL` → `TTOS_CAP_AI`, Route `HOST` → `TTOS_CAP_NET` (wie bisher).
4. Hat der Prozess einen offenen `AI_STREAM` auf derselben Route → `LIMIT`.
5. `ttai_submit_ex(pid, &params, prompt, plen)` mit `params` = alle Felder Standard, `route` = die Route aus Nr. 2. `AGAIN` → warten wie bisher. Danach wie Rev 6: Status pollen, bei `DONE` kopieren (gekürzt auf `cap`).
6. Fehler: Route `HOST` wie Rev 6 (`NETDOWN`, `IO`, `TIMEOUT`). Route `LOCAL`: `NOENT` (lokale Engine nicht verfügbar oder Start gescheitert), `IO` (Fehler der Engine), `TIMEOUT` (dann `ttai_cancel`). Der Kill-Switch wirkt **nur** auf die Host-Route.

### 4.7 `CLIPBOARD`: Semantik

unverändert (Rev 7 §4.7).

### 4.8 `MAP_FILE`: Semantik (neu, normativ, Owner sched_abi)

`int64 MAP_FILE(const char* path, size_t plen, uint64_t* out_size)`:

1. `plen` = 0 → `INVAL`, `plen` ≥ 256 → `NAMETOOLONG`. Pfad kopieren (§4.5), mit dem `cwd` des Prozesses normalisieren (`Vfs::normalize`).
2. `out_size` ≠ NULL muss 8 Byte beschreibbar sein, sonst `FAULT`.
3. Cap über den Prompt-Fluss §9.4: `ttsb_cap_for_path(norm, false)` (für `/models` → `AI`, für `/bin`, `/share` → `FS_READ`, §9.3).
4. `Vfs::stat` → Fehler durchreichen (`NOENT`, `LOCKED` …). Verzeichnis → `ISDIR`.
5. `Vfs::module_file(norm, &data, &size)` liefert `false` (TTFS-Datei) → `INVAL`. `size` = 0 → `INVAL`.
6. Höchstens **16** `MAP_FILE`-Abbildungen pro Prozess, sonst `LIMIT`.
7. `phys = (uint64_t)data − Pmm::hhdm_offset()`, `first = phys & ~0xFFF`, `pages = ((phys & 0xFFF) + size + 4095) / 4096`. Die Seiten belegen den MMAP-Bereich des Prozesses (gleicher Zähler wie `MMAP_ANON`, Grenze `USER_MMAP_LIMIT`, Überlauf → `NOMEM`). `as_map_phys(as, va, first, pages, 0)` = nur lesend, NX, User. Fehlschlag → `NOMEM`.
8. `*out_size = size`. Rückgabe `va + (phys & 0xFFF)`.
9. Die Abbildung bleibt bis zum Prozessende. Es gibt kein Unmap. `as_destroy` gibt die Frames nicht frei (nicht im Besitz). Schreibzugriffe lösen in Ring 3 einen #PF aus (Prozess endet wie bei jedem Speicherfehler).
10. Dieselbe Datei zweimal → zwei Abbildungen. Kein Log.
11. Die Seiten einer Abbildung können Nachbarbytes desselben Moduls enthalten (andere Dateien und Tar-Köpfe). Das ist zulässig, weil alle Dateien eines Moduls unter derselben Cap lesbar sind (`/bin` + `/share` → `FS_READ`, `/models` → `AI`). Den Rest der letzten Modulseite nullt `init` (§5.13).

### 4.9 `AI_STREAM` und `AI_SERVE`: Semantik (neu, normativ, Owner sched_abi; Rust-Seite rust_drivers)

Typen und Konstanten: `abi/ai.h` (§10.10). Timeouts `to` wie Rev 6 §4.6 (`0` = nie warten → `AGAIN`, `1 … 600000`, `-1` nur wo angegeben, sonst `INVAL`).

**`AI_STREAM(op, id, buf, len, to)`** (Ring 3):

| op | Ablauf |
|---|---|
| `SUBMIT` | `id` wird ignoriert. `len < sizeof(ttos_ai_params_t) + 1` → `INVAL`. `plen = len − 48`, `plen > TTOS_AI_PROMPT_MAX` → `TOOBIG`. Puffer kopieren. Parameter prüfen (`route` ≤ 2, `max_tokens` ≤ 1024, `temperature_milli` ≤ 2000 oder `TTOS_AI_TEMP_DEFAULT`, `top_p_milli` ≤ 1000, `model` NUL-terminiert innerhalb 24 Byte und nur `[A-Za-z0-9._-]`) → sonst `INVAL`. Prozess hat schon einen offenen Stream → `LIMIT`. Route auflösen (`DEFAULT` → `ttai_route()`). Cap: `LOCAL` → `AI`, `HOST` → `NET` (Prompt-Fluss). `ttai_submit_ex(pid, …)`: `AGAIN` → warten (E7, `to` 0 oder 1…600000; `-1` → `INVAL`), dann `TIMEOUT`. Andere Fehler durchreichen (`PERM`, `NETDOWN`, `NOENT`, `INVAL`, `TOOBIG`). Erfolg: Stream öffnen (`Task.ai_stream_id = id`, `Task.ai_stream_off = 0`), Rückgabe `id`. |
| `READ` | `id ≠ Task.ai_stream_id` → `NOENT`. `len` 1…16384, sonst `INVAL`. `to`: 0, 1…600000 oder `-1`. Über `ttai_read(id, off, …)` neue Bytes holen, höchstens `len`. **Solange die Anfrage läuft, nur bis zum Ende der letzten vollständigen UTF-8-Folge.** n > 0 → `off += n`, Rückgabe n. Keine neuen Bytes und Anfrage `DONE` → Stream schließen, Rückgabe **0**. Anfrage `ERROR` → Stream schließen, Rückgabe `ttai_request_error(id)` (`IO`, `NETDOWN`, `NOENT`). Anfrage läuft → warten (E7) bis neue Bytes, Zustandswechsel oder Deadline → `TIMEOUT` (**die Anfrage läuft weiter**, der Stream bleibt offen). |
| `CANCEL` | `id ≠ Task.ai_stream_id` → `NOENT`. Sonst `ttai_cancel(id)`, Stream schließen, 0. |
| `INFO` | `len < sizeof(ttos_ai_info_t)` → `INVAL`. Cap `SYSINFO`. `ttai_get_info` kopieren, 0. |

Prozessende: `ttai_proc_exited(pid)` bricht seine Anfragen ab (§8.12).

**`AI_SERVE(op, id, buf, len, to)`** (nur der Engine-Prozess, Rust prüft den pid, sonst `PERM`):

| op | Ablauf |
|---|---|
| `READY` | `buf` = Modellname, `len` 1…23, Zeichen `[A-Za-z0-9._-]` → sonst `INVAL`. `ttai_serve_ready`. Zweites `READY` → `INVAL`. Rückgabe 0. |
| `TAKE` | `len < sizeof(ttos_ai_job_t) + TTOS_AI_PROMPT_MAX` → `INVAL`. `to`: 0, 1…600000 oder `-1`. `ttai_serve_take` in einen `kmalloc`-Puffer: `AGAIN` → warten (E7) bzw. `TIMEOUT`. Erfolg: `[ttos_ai_job_t][prompt]` kopieren, Rückgabe `id`. |
| `EMIT` | `len` 1…`TTOS_AI_EMIT_MAX`, sonst `INVAL`. `ttai_serve_emit` → 0, `NOENT` (Anfrage abgebrochen oder unbekannt: Engine hört auf), `TOOBIG` (Antwortpuffer voll: Engine hört auf). `to` wird ignoriert. |
| `DONE` | `len` 0…60 (0 = Erfolg, sonst ASCII-Fehlertext, Bytes 0x20–0x7E, sonst `INVAL`). `ttai_serve_done` → 0 oder `NOENT`. |

---

## 5. Speicher, Initrd, VFS, TTFS, Treiber

### 5.1 Speicher & Adressräume

unverändert (Rev 7 §5.1). Ausnahme mit Vertrag: sched_abi nutzt `Pmm::hhdm_offset()` (kernel_core, `kernel/mm/pmm.hpp`) in `MAP_FILE`.

### 5.2 Initrd, 5.3 Pfade, 5.6 Tastatur, 5.7 RTC/Timer/ATA

unverändert (Rev 7 §5.2 ff.). Zusätzlich: `Initrd::init` nullt den Rest der letzten Seite des Moduls hinter `size` (für `MAP_FILE`, §4.8 Nr. 11). Pfade: `/models` ist ein Boot-Modul-Pfad (§5.13).

### 5.4 VFS-Pfad-API (`vfs.hpp` FROZEN, Owner rust_drivers)

Wie Rev 7 §5.4. Neu:
- **21. Routing `/models`:** Der Pfad `/models` und alles darunter wird aus dem `ModelStore` bedient (§5.13), nie aus TTFS. Auch ohne Modul existiert `/models` als leeres, schreibgeschütztes Verzeichnis.
- **22. `stat`** für Boot-Modul-Einträge (Initrd **und** `models.tar`): `inode_id = 0`, `read_only = true`, `in_initrd = true` (Bedeutung jetzt „aus einem Boot-Modul“), `permissions = VFS_PERM_USER_READ`.
- **23. `list("/")`** zeigt `bin`, `share` und `models` je genau einmal (das TTFS-Verzeichnis `/models` wird nicht zusätzlich gelistet). `list("/models…")`: Verzeichnisse zuerst, dann ohne Groß-/Kleinschreibung nach Namen.
- **24. Schreibende Operationen** unter `/models` (`write_all`, `append`, `mkdir`, `rename`, `copy` als Ziel, `remove` eines Eintrags darin) → `ROFS`. `remove("/models")` bleibt `PERM`. `read_all` liefert wie bei der Initrd höchstens `cap` Bytes (für große Dateien `MAP_FILE`).
- **25. `module_file(path, &data, &size)`:** wie `initrd_file`, aber für alle Boot-Modul-Dateien (Initrd und `models.tar`). `false` für TTFS-Pfade, Verzeichnisse und fehlende Dateien.

### 5.5 TTFS v2

unverändert (Rev 7 §5.5). Das beim Formatieren angelegte Verzeichnis `/models` bleibt bestehen, ist aber durch §5.4 Nr. 21 verdeckt. Neue Volumes legen es weiterhin an (keine Formatänderung).

### 5.8–5.12

unverändert (Rev 7 §5.8–§5.12). §5.12 Shutdown-Schritt 5 lautet normativ: `Sbdb::flush_if_dirty(~0ULL)` (nur wenn TTFS entsperrt), dann `Vfs::lock()` (A91).

### 5.13 Modell-Container `/models` (neu, normativ; Parser sched_abi, VFS rust_drivers)

- **Modul:** erstes Limine-Modul mit Pfadende `models.tar` (§3.1). Physisch zusammenhängend, Start seitenausgerichtet, Zugriff über HHDM.
- **`ModelStore::init(base, size)`** (sched_abi, `kernel/fs/initrd.cpp`, gleicher USTAR-Parser wie die Initrd, Rev 5 §5.2): höchstens 64 Einträge, Pfade relativ, ohne `..`, ohne führendes `/`, reguläre Dateien und Verzeichnisse (andere Typen werden übersprungen), fehlende Elternverzeichnisse werden erzeugt, Daten müssen vollständig im Modul liegen. Modulgröße 1 KiB … 1 GiB. Fehler → Warnung `TTOS_MODELS_BAD reason=<text>`, Store leer, Rückgabe `false`. Erfolg: Rest der letzten Seite hinter `size` nullen, Log `TTOS_MODELS_OK files=<Dateien> models=<m> bytes=<size>` (`m` = Anzahl Verzeichnisse `<name>` mit einer Datei `<name>/model.bin`).
- Kein Modul → `TTOS_MODELS_NONE` (Warnung), Store leer, lokale KI `NONE`.
- **Speicher:** Die Modul-Frames sind nicht `USABLE`, werden nie frei und nie genullt (öffentliche, nur lesbare Daten, §9.10).
- **Ring 3:** Lesen unter `/models` braucht `ai` (AUTO bei Deklaration), Schreiben `FS_SYSTEM` (hart verweigert, vor `ROFS`) (§9.3).
- **Built-in-Apps** (Ring 0, z. B. TT-Files) sehen `/models` über `Vfs` wie andere schreibgeschützte Bereiche.

---

## 6. Window-Server & TT-UI (Owner wm)

### 6.1–6.3, 6.5, 6.6, 6.8–6.11

unverändert (Rev 7 §6.1–§6.11).

### 6.4 Globale Shortcuts & Eingabe-Routing (normativ)

Wie Rev 7 §6.4. Neu im **Spotlight-Antwortmodus** (§6.12, gleiche Priorität wie die Spotlight-Leiste):
- `Enter`: neue Antwort für den aktuellen Text (laufende wird abgebrochen)
- `Ctrl+Enter`: an TT-AI übergeben (`launcher_answer_to_ai()`), Leiste schließen
- `Esc`: laufende Antwort abbrechen (`launcher_answer_cancel()`), Leiste schließen
- Tippen, Backspace, Entf im Eingabefeld: laufende Antwort abbrechen, zurück zur Trefferliste

### 6.7 Top-Bar, Dock, Overlays

Wie Rev 7 §6.7. **`[AI]`-Knopf:** Farbe aus `ttai_get_info` (höchstens 1/s abgefragt, R-FPS5): `OK`, wenn (`route == LOCAL` und `local_state ≠ NONE`) oder (`route == HOST` und `host_state == CONNECTED`). `DANGER`, wenn `route == HOST` und `host_state == BLOCKED`. Sonst `MUTED`.

### 6.12 Spotlight-Antwortmodus (neu, normativ, Owner wm; Logik shell_ui über `registry.hpp`)

- **Auslöser:** `Enter` (oder Klick) auf einen Treffer der Art `ASSISTANT` bzw. `Enter`, wenn die Anfrage mit `?` beginnt. wm ruft `launcher_answer_start(target)`. Liefert sie `true` → Antwortmodus, die Leiste bleibt offen. `false` → Leiste schließen und `launcher_activate(result)` (bisheriges Verhalten, z. B. für TT-AI-Systembefehle).
- **Layout:** Eingabezeile unverändert. Darunter (statt der Trefferliste): Statuszeile aus `launcher_answer_status` (`MUTED`) mit Zusatz ` - antwortet...` (RUNNING), ` - fertig` (DONE) bzw. ` - Fehler` (ERROR, `DANGER`). Darunter der Antworttext: Breite = Leistenbreite − 24 px, Umbruch an Leerzeichen (sonst hart), höchstens 8 sichtbare Zeilen, bei längerem Text die letzten 8 (automatisch mitlaufend). Während RUNNING steht `_` am Textende. Fußzeile `Esc: schliessen   Ctrl+Enter: in TT-AI oeffnen` (`MUTED`).
- **Streaming:** In jedem `tick_and_render`, solange RUNNING: `launcher_answer_poll(buf, 4096)` mit einem statischen 4-KiB-Puffer in `.bss`. Hat sich die Länge oder der Zustand geändert, wird nur das Antwortrechteck beschädigt (R-FPS2). So erscheint jedes Token im nächsten Frame (≤ 16 ms nach dem Eintreffen).
- Klick außerhalb der Leiste = `Esc`. Schließen der Leiste auf anderem Weg (Alt+Space, `[AI]`) bricht ab.
- Der Text ist UTF-8 und wird mit dem Font aus Rev 7 §6.10 gezeichnet.

---

## 7. Apps, Programme & Runtimes

### 7.1 Registry & Dock-Reihenfolge

unverändert (Rev 7 §7.1).

### 7.2 Built-in-Apps (Ring 0)

Umfang aus Rev 7 bleibt. **Änderungen in M6b (shell_ui):**

| App | Änderung |
|---|---|
| **TT-AI** | lokale Route, Streaming, Statuszeile, Routen-Badge, Spotlight-Übergabe (§7.19) |
| **TT-Settings** | neuer Bereich `KI` (§7.16) |
| **TT-Term** | Befehl `ai` (§7.3). `llm …` läuft als normales Programm aus `/bin`. |
| **TT-Monitor** | Zeile `KI: <lokal\|Host> · Engine <zustand> <modell> · <x.y> tok/s` aus `ttai_get_info` (höchstens 1/s) |
| **Spotlight-Launcher** | `launcher_answer_*` (§7.19). Untertitel der Zeile `ASSISTANT`: `Lokal: <modell>` (Route LOCAL, Engine verfügbar), `Host-KI: <modell>` (Route HOST, verbunden), sonst `Offline-Assistent`. |

### 7.3 TT-Shell (in TT-Term)

Wie Rev 7 §7.3. Neue eingebaute Befehle:

| Befehl | Verhalten |
|---|---|
| `ai` | Status: `KI-Route: lokal\|Host (Standard\|Benutzer\|gespeichert)`, `Lokale Engine: <zustand> <modell>`, `Host-Bridge: <zustand> <modell>` |
| `ai <text…>` | Anfrage über `ttai_submit_ex(0, Standardparameter, Route DEFAULT)`. Die Antwort erscheint fortlaufend (in `on_tick` per `ttai_read`). Ctrl+C bricht ab (`ttai_cancel`). Fehler: `ai: KI belegt`, `ai: lokale Engine nicht verfuegbar`, `ai: Host-Bridge nicht verbunden`, `ai: <text der Engine>`. |
| `ai route` | wie `ai`, nur die Route |
| `ai route local\|host [--save]` | `ttai_set_route(…, --save)`. Ausgabe `KI-Route: lokal` bzw. `KI-Route: Host` (+ ` (gespeichert)`). |
| `ai stop` | bricht die laufende Terminal-Anfrage ab |

`help` nennt die neuen Befehle.

### 7.4 Ring-3-Programme in `/bin`

| Programm | Owner | Manifest-Caps | Verhalten |
|---|---|---|---|
| **`llm`** | sched_abi | **console ai** | §7.18 |
| `selftest` | shell_ui | console gui fs_read fs_write proc sysinfo clipboard **ai** (weiter ohne `net`) | §11.4, **Prüfungen 1–40** |
| `nettest` | shell_ui | unverändert | unverändert |
| `python` | sched_abi | console gui fs_read fs_write sysinfo net clipboard **ai** | `ttos.ai_ask` folgt der Route (§4.6) |
| `qjs` | sched_abi | console gui fs_read fs_write sysinfo net clipboard **ai** | wie Python |
| übrige | wie Rev 7 | wie Rev 7 | unverändert |

**`userspace/share/` (shell_ui):** `README.txt` bekommt die Abschnitte `TT-AI lokal (Mini-LLM, offline)`, `KI-Route (TT-Settings > KI, TT-Term: ai route)`, `llm im Terminal (Beispiel: llm Once upon a time)`, `Modelle unter /models` und `Lizenzen (siehe /share/THIRD_PARTY.txt)`. Hinweis im Text: Das Standardmodell setzt englische Kindergeschichten fort und ist kein Chat-Modell.

### 7.5 Run-Integration, 7.6 TT-UI

unverändert (Rev 7 §7.5, §7.6).

### 7.7 MicroPython-Runtime `/bin/python.elf` (Owner sched_abi)

Wie Rev 7 §7.7. `app.manifest`: `caps=console,gui,fs_read,fs_write,sysinfo,net,clipboard,ai`. `ttos.ai_ask` bleibt unverändert und nutzt die Route (§4.6). Neue Python-Funktionen gibt es nicht.

### 7.8 Bekannte Einschränkungen nach M6b (bewusst)

- Wie Rev 7 §7.8.
- Das lokale Standardmodell (260 K Parameter) setzt englische Geschichten fort. Es versteht keine Fragen und keine deutschen Texte.
- Es gibt genau eine lokale Anfrage gleichzeitig (eine Engine). Weitere Aufrufer warten (`AGAIN`).
- Kein `AI_STREAM` in Python/JS (nur blockierend über `ai_ask`).
- `MAP_FILE` gilt nur für Dateien aus Boot-Modulen. TTFS-Dateien bleiben auf 48 KiB begrenzt.
- Modelle lassen sich zur Laufzeit nicht nachladen (nur über die ISO).

### 7.9 QuickJS-Runtime `/bin/qjs.elf` (Owner sched_abi)

Wie Rev 7 §7.9. `app.manifest`: `caps=console,gui,fs_read,fs_write,sysinfo,net,clipboard,ai`. `qjs_port.h` bleibt unverändert.

### 7.10–7.14

unverändert (Rev 7 §7.10–§7.14).

### 7.15 TT-AI/Bridge

Bridge-Protokoll, Host-Skripte und Ring-3-Zugriff: unverändert (Rev 6 §7.15.1–§7.15.3), außer: Es gibt je **eine** Anfrage pro Route gleichzeitig (Host-Slot und lokaler Slot sind unabhängig, §8.12). TT-AI-App und Spotlight: §7.19 ersetzt Rev 6 §7.15.4 und §7.15.5.

### 7.16 TT-Settings (Owner shell_ui)

Wie Rev 7 §7.16. Seitenleiste: `Darstellung`, `Tastatur`, `TTFS & Tresor`, `Sicherheit`, `Netzwerk`, **`KI`**, `System`, `Ueber`.

| Bereich | Inhalt |
|---|---|
| **KI** (neu) | Zeile `Standard-Route: Lokal\|Host-Bridge (Quelle: Standard\|Benutzer\|gespeichert)`. Auswahl (zwei Optionen) `Lokal (offline, im RAM)` / `Host-Bridge (COM2)`, Checkbox `dauerhaft speichern`, `[ Uebernehmen ]` → `ttai_set_route(route, persist)`, Toast `KI-Route: lokal` bzw. `KI-Route: Host`. Zeilen `Lokale Engine: nicht verfuegbar\|bereit (startet bei Bedarf)\|startet...\|bereit\|rechnet...`, `Modell: <local_model> - <local_requests> Anfragen, <x.y> tok/s`, `Host-Bridge: <zustand> <host_model>`. Im Stealth-Modus Hinweis `Stealth-Modus: lokal ist Standard. Aenderungen gelten nur fuer diese Sitzung.` Ist TTFS gesperrt und `dauerhaft speichern` gewählt: Hinweis `Wird nach dem Entsperren gespeichert.` Lizenzzeile `Engine: llama2.c (MIT) - Modell: TinyStories (MIT, Daten CDLA-Sharing-1.0)`. |
| **System** | wie Rev 7, aber `Build: TTOS 1.0 (dev\|release), Spec Rev 8` |
| **Ueber** | wie Rev 7 plus `KI lokal: llama2.c 350e04f, Modelle: <namen aus /models>` |

### 7.17 Tresor in TT-Files

unverändert (Rev 7 §7.17).

### 7.18 Lokale Engine `/bin/llm.elf` (neu, normativ, Owner sched_abi)

**Dateien:** `userspace/runtimes/llama2c/upstream/` (unverändert, §2.10), `userspace/runtimes/llama2c/port/`:

| Datei | Inhalt |
|---|---|
| `port/llm_compat.h` | per `-include` vor `run.c`: `#include <math.h>`, dann `#define expf(x) ((float)exp((double)(x)))`, ebenso `powf` (über `pow`), `cosf`, `sinf`. `#define sscanf llm_sscanf` mit Prototyp `int llm_sscanf(const char* s, const char* fmt, ...)`. |
| `port/compat/sys/mman.h`, `port/compat/fcntl.h`, `port/compat/unistd.h` | Deklarationen, die `run.c` braucht (`mmap`, `munmap`, `PROT_READ`, `MAP_PRIVATE`, `MAP_FAILED`, `open`, `O_RDONLY`, `close`) |
| `port/compat.c` | Implementierungen: `llm_sscanf` unterstützt genau das Format `"<0x%02hhX>"` (Rückgabe 1 bei `<0x` + 2 Hexziffern + `>`, sonst 0, andere Formate → 0). `open` merkt sich den Pfad (≤ 8 Einträge, fd ≥ 3), `mmap(NULL, n, PROT_READ, MAP_PRIVATE, fd, 0)` → `ttos_map_file`, `munmap` → 0, `close` gibt den Eintrag frei. |
| `port/llm_engine.c`, `port/llm_engine.h` | Loader, Generierung, Ausgabefilter (unten) |
| `port/llm_main.c` | `main`: CLI, `--selftest`, `--serve`, `--info` |

Aus `run.c` werden nur die Typen und diese Funktionen genutzt: `memory_map_weights`, `malloc_run_state`, `free_run_state`, `forward`, `encode`, `decode`, `build_sampler`, `free_sampler`, `sample`. `read_checkpoint`, `build_transformer`, `build_tokenizer`, `generate`, `chat` und `main` bleiben ungenutzt (die Upstream-Lader lesen über `fopen` und scheitern an der 48-KiB-Grenze).

**Regeln der Engine (normativ):**

1. **Modell laden:** `ttos_map_file("/models/<m>/model.bin")`. Standardmodell `<m>`: erste Zeile von `/models/default` (über `OPEN`/`READ`, Leerzeichen und `\n` abschneiden), sonst das erste Verzeichnis mit `model.bin` in `/models` (alphabetisch).
2. Header = 7 × int32 LE: `dim`, `hidden_dim`, `n_layers`, `n_heads`, `n_kv_heads`, `vocab_size`, `seq_len`. `shared = vocab_size > 0`, `vocab = |vocab_size|`.
3. Grenzen: `dim` 1…4096, `hidden_dim` 1…16384, `n_layers` 1…64, `n_heads` 1…64, `dim % n_heads == 0`, `(dim / n_heads)` gerade, `n_kv_heads` 1…`n_heads` mit `n_heads % n_kv_heads == 0`, `vocab` 1…65536, `seq_len` 1…4096. Erwartete Dateigröße = `28 + 4 × (vocab·dim + 2·L·dim + L·dim·dim + 2·L·dim·kv_dim + L·dim·dim + 3·L·dim·hidden + dim + seq_len·head_size + (shared ? 0 : vocab·dim))` mit `kv_dim = dim·n_kv_heads/n_heads`, `head_size = dim/n_heads`. Größe ≠ erwartet → Fehler `Modelldatei ungueltig`. Danach `memory_map_weights(…, ptr + 28 Byte, shared)` und `malloc_run_state`.
4. **Tokenizer:** `ttos_map_file("/models/<m>/tokenizer.bin")`, eigener Loader mit Grenzprüfungen: `max_token_length` 1…256, danach `vocab` Einträge (`float score`, `int32 len` mit 1 ≤ len ≤ `max_token_length`, `len` Bytes), alles innerhalb der Datei, sonst `Tokenizer ungueltig`. Die Struktur `Tokenizer` aus `run.c` wird befüllt (Strings per `malloc` mit NUL, `byte_pieces` wie Upstream, `sorted_vocab = NULL`).
5. **Generierung** (gleiche Semantik wie Upstream `generate`, aber nur die Antwort):
   - `tokens = encode(prompt, bos = 1, eos = 0)`.
   - `n > seq_len / 2` → behalte `tokens[0]` (BOS) und die letzten `seq_len/2 − 1` Tokens.
   - Für `pos = 0 …`: `logits = forward(token, pos)`. Solange `pos < n − 1`: nächstes Token = `tokens[pos + 1]` (erzwungen, keine Ausgabe). Sonst `next = sample(sampler, logits)` mit `build_sampler(vocab, temperature_milli/1000, top_p_milli/1000, seed)`. Temperatur 0 = Argmax (erstes Maximum). `top_p` = 1,0 → Upstream nutzt `sample_mult`.
   - Stopp: `next ∈ {1, 2}`, `max_tokens` erzeugt oder `pos == seq_len`.
   - Stück = `decode(prev, next)`. **Filter:** ein Stück aus genau einem Byte < 0x20 außer `\n` und `\t`, oder 0x7F, entfällt. Bytes ≥ 0x80 bleiben (UTF-8). Die Antwort ist die Verkettung der Stücke.
   - Nach jeder Anfrage nullt die Engine Prompt-Puffer, Token-Array und KV-Cache (`key_cache`, `value_cache`).
6. **CLI:** `llm [-m <modell>] [-n <max_tokens>] [-t <temperatur>] [-p <top_p>] [-s <seed>] [--] <prompt…>` (Prompt = restliche Argumente mit Leerzeichen verbunden). Standard `-n 256 -t 0.8 -p 0.9`, Seed aus `ttos_uptime_ms()` (≠ 0). Gibt jedes Stück sofort aus (`fwrite` + `fflush(stdout)`), am Ende `\n`. Auf `stderr` eine Zeile `llm: <modell>, <n> Tokens, <x.y> tok/s`. Ohne Prompt: Nutzung auf `stderr`, Exit 2. Ladefehler: Meldung, Exit 3.
7. **`llm --info`:** listet die Modelle unter `/models` mit den Header-Werten und `info.txt`-Lizenz. Exit 0.
8. **`llm --selftest`:** Ablauf §11.4 „llm --selftest“. Exit 0 bei Erfolg, sonst 1.
9. **`llm --serve`** (nur als Kernel-Dienst sinnvoll):
   1. Standardmodell laden. Fehler → Meldung `llm: <grund>` auf `stdout` (landet im Serial-Log), Exit 3 (ohne `READY`).
   2. `ttos_ai_serve_ready(<modellname>)`. `PERM` → `llm: --serve nur fuer den Kernel-Dienst`, Exit 2.
   3. Schleife: `id = ttos_ai_serve_take(&job, prompt, cap, -1)`. Ist `job.params.model` nicht leer und ungleich dem geladenen Modell: dieses laden (Fehler → `ttos_ai_serve_done(id, "Modell nicht gefunden")`, altes Modell bleibt). Generieren nach Nr. 5 mit `job.params`. Jedes Stück → `ttos_ai_serve_emit(id, …)`. Liefert `EMIT` `NOENT` oder `TOOBIG`: aufhören. Am Ende `ttos_ai_serve_done(id, NULL)` bzw. mit Fehlertext.
   4. Im Dienstbetrieb gibt die Engine **keine** Prompt- oder Antworttexte aus.
10. Speicher: Laufzeitpuffer per `malloc` (stories260K ≈ 0,7 MB), Gewichte über `MAP_FILE` (keine Kopie).

**Dienst-Glue `proc::llm_service_poll(now_ms)`** (sched_abi, `kernel/proc/llm_service.cpp`, E16):
1. Ist ein Engine-pid gesetzt und `proc::poll_exit(pid, &code)` liefert `true`: Log `TTOS_LLM_SERVICE exit pid=<n> code=<c>`. War der Zustand noch `STARTING` (siehe `ttai_get_info`), startet eine Sperrfrist von 10 000 ms. Engine-pid = 0. (`ttai_proc_exited` hat der Exit-Pfad schon aufgerufen.)
2. Engine-pid gesetzt, Zustand `STARTING` seit > 30 000 ms: `proc::kill(pid)`, Log `TTOS_LLM_SERVICE timeout pid=<n>`, `ttai_local_start_failed(TTOS_ERR_TIMEOUT)`, Sperrfrist 10 000 ms.
3. `ttai_local_wanted()` und kein Engine-pid und keine Sperrfrist: `pid = proc::spawn("/bin/llm.elf", "--serve", nullptr, 0)`. Erfolg → `ttai_local_attach(pid)`, Log `TTOS_LLM_SERVICE start pid=<n>`. Fehler → `ttai_local_start_failed(err)`, Log `TTOS_LLM_SERVICE fail err=<e>`, Sperrfrist 10 000 ms.
4. Während der Sperrfrist wartende lokale Anfragen: `ttai_local_start_failed(TTOS_ERR_NOENT)`.
5. Nach `proc::shutdown_all()` startet nichts mehr (`spawn` liefert `PERM`, wird wie Nr. 3 „Fehler“ behandelt, aber ohne Log).

Der Exit-Pfad jedes Prozesses (sched_abi) ruft `ttai_proc_exited(pid)` direkt nach `ttnet_proc_exited(pid)` auf.

### 7.19 TT-AI lokal & Spotlight-Antworten (neu, normativ, Owner shell_ui)

**TT-AI-App** (ersetzt Rev 6 §7.15.4, Systemregeln und Code-Übergabe bleiben):
- **Statuszeile** nach Route: `LOCAL`: `Lokal: <modell> - bereit` / `- startet...` / `- rechnet...` / `- startet bei Bedarf` (`OK`), bei `local_state == NONE` `Lokal: nicht verfuegbar (kein Modell)` (`DANGER`). `HOST`: wie Rev 6 §7.15.4.
- **Routen-Badge** im Kopf: `[Lokal]` bzw. `[Host]`. Klick → TT-Settings, Bereich `KI` (shell_ui-interne Warteschlange).
- Bei Route `LOCAL` darunter (`MUTED`): `Mini-Modell <modell>: setzt englische Texte fort, kein Chat.`
- **Absenden:** 1. lokale Systemregeln (unverändert). 2. `ttai_submit_ex(0, Standardparameter, Route DEFAULT)`. Ergebnisse: id → Streaming. `AGAIN` → `KI belegt, bitte gleich nochmal`. `NOENT` → Offline-Regelantwort + `Lokale Engine nicht verfuegbar.` `NETDOWN` → Offline-Regelantwort + `Host-Bridge nicht verbunden.` `PERM` → `Host-Route gesperrt (Einstellung: lokal).`
- **Streaming:** In jedem `on_tick` (100 ms) alle neuen Bytes über `ttai_read` anhängen (nur ganze UTF-8-Folgen, Rest beim nächsten Mal). Während der Antwort steht `_` am Ende. Nach `DONE` bei Route `LOCAL` die Fußzeile `<n> Stuecke, <x.y> tok/s` aus `ttai_get_info`. `[ Abbrechen ]`/`Esc` → `ttai_cancel`.
- **Übergabe aus Spotlight** (`launcher_answer_to_ai`): Frage und bisherige Antwort erscheinen als neuer Eintrag. Läuft die Anfrage noch, liest TT-AI dieselbe id ab dem übergebenen Offset weiter.

**Spotlight (`kernel/apps/launcher.cpp`, Schnittstelle `registry.hpp` §10.10):**
- `launcher_answer_start(text)`: Ist `text` (ohne führendes `?` und Leerzeichen) leer oder eine TT-AI-Systemregel → `false`. Sonst laufende Inline-Antwort abbrechen, `ttai_submit_ex(0, Standardparameter, Route DEFAULT)`. Erfolg → RUNNING. Fehler → ERROR mit dem Text aus der Liste oben (bei `AGAIN` `KI belegt, bitte gleich nochmal`). Rückgabe `true`.
- `launcher_answer_poll(out, cap)`: liest neue Bytes per `ttai_read` in einen internen 4-KiB-Puffer (statisch), kopiert ganze Codepoints (höchstens `cap − 1` Bytes, NUL), liefert den Zustand. Bei ERROR die Fehlermeldung. Längere Antworten als 4 KiB werden abgeschnitten (Anzeige), die Anfrage läuft weiter.
- `launcher_answer_status(out, cap)`: `Lokal: <modell>` bzw. `Host-KI: <modell>` bzw. `Offline-Assistent`.
- `launcher_answer_cancel()`: `ttai_cancel` der laufenden id, Zustand IDLE.
- `launcher_answer_to_ai()`: Übergabe wie oben, dann `Wm::launch("ai")`. Zustand IDLE (ohne Abbruch).

### 7.20 Standardparameter lokaler Anfragen (neu, normativ)

| Feld | Standard (vom Kernel aufgelöst, §8.12) |
|---|---|
| `max_tokens` | 256 (höchstens 1024) |
| `temperature_milli` | 800 |
| `top_p_milli` | 900 |
| `seed` | 8 Byte aus `ttcrypto_random`, nie 0 |
| `model` | `""` → Standardmodell der Engine (`/models/default`) |

Kernel-Apps (TT-AI, Spotlight, TT-Term) und `AI_ASK` nutzen immer diese Standardwerte.

---

## 8. Grenze C++ ↔ Rust (`abi/kernel_rust.h` FROZEN, **erweitert in M6b**)

### 8.1 Regeln

Wie Rev 7 §8.1. Neu:
- **R18:** `ttai_serve_*` ruft nur `kernel/syscall/sys_ai.cpp`. `ttai_local_wanted/attach/start_failed` ruft nur `kernel/proc/llm_service.cpp`. `ttai_proc_exited` ruft nur der Exit-Pfad in `kernel/proc`. `ttai_local_init` ruft nur `kmain`.
- **R19:** Prompt- und Antwortinhalte werden in Rust nie geloggt (nur Längen, Zähler, ids).
- R7 gilt weiter. `ttai_submit_ex`, `ttai_read`, `ttai_cancel`, `ttai_set_route`, `ttai_get_info` rufen: shell_ui (TT-AI, Launcher, TT-Term, TT-Settings, TT-Monitor), sched_abi (Syscalls), wm (nur `ttai_get_info`), rust_drivers (`fs_selftest.cpp`, nur `ttai_set_route`).

### 8.2 Funktionstabelle

Wie Rev 7 §8.2, zusätzlich:

| Funktion(en) | Implementiert in | Aufgerufen von | Kontext |
|---|---|---|---|
| `ttai_local_init` | `rust_modules/ai_bridge` | `kmain` (8c) | pid 0 |
| `ttai_set_route`, `ttai_route`, `ttai_get_info` | `ai_bridge` | shell_ui, sched_abi, wm (`get_info`), `fs_selftest.cpp` | pid 0 oder Syscall |
| `ttai_submit_ex`, `ttai_request_owner`, `ttai_request_error` | `ai_bridge` | sched_abi (Syscalls), shell_ui | pid 0 oder Syscall |
| `ttai_proc_exited` | `ai_bridge` | `kernel/proc` (Exit-Pfad) | pid 0 oder Syscall |
| `ttai_local_wanted/attach/start_failed` | `ai_bridge` | `kernel/proc/llm_service.cpp` | pid 0 |
| `ttai_serve_ready/take/emit/done` | `ai_bridge` | `kernel/syscall/sys_ai.cpp` | Syscall |

### 8.3, 8.4, 8.5, 8.7, 8.9, 8.11 (ergänzt)

unverändert (Rev 7). Ergänzungen:
- §8.3: `abi.rs` spiegelt alle Typen und Konstanten aus `abi/ai.h` mit Größenprüfungen (`ttos_ai_params_t` 48, `ttos_ai_job_t` 56, `ttos_ai_info_t` 88), dazu `TTOS_CAP_AI`, `TTOS_CAP_ALL_DEFINED = 0x7FF`, `TTOS_CAP_AUTO_GRANT` mit `AI`. Empfohlene neue Dateien (nicht verbindlich): `ai_bridge/local.rs`, `ai_bridge/route.rs`.
- §8.9 Test-Seed (`Sbdb::boot_selftest(1)`): zwischen Schritt 4 (Firewall-Regel) und Schritt 5 (`Sbdb::flush()`) neu **4b: `ttai_set_route(TTOS_AI_ROUTE_LOCAL, true)`** (Log `TTOS_AI_ROUTE route=local source=user persist=1`). Schritt 5 erwartet unverändert `TTOS_SBDB_SAVE ok grants=2 rules=1`.
- §8.11 `ttos_rust_wipe` nullt zusätzlich den lokalen Slot (Prompt, Antwort, Job, Fehlertext), den Modellnamen und die Routenwerte.

### 8.6 `ai_bridge`

Wie Rev 6 §8.6 für den Host-Slot. Lokaler Slot und Routing: §8.12.

### 8.8 Erweiterung von `abi/kernel_rust.h` in Rev 7

unverändert (bleibt gültig). Die Rev-8-Änderungen stehen in §8.13.

### 8.10 Dateiformat `/system/sandbox.db`

Wie Rev 7 §8.10, **geändert:**

| Offset | Größe | Inhalt |
|---|---|---|
| 20 | 1 | `has_netcfg` (0/1) |
| **21** | **1** | **`ai_route`: 0 = nicht gespeichert, 1 = lokal, 2 = Host** |
| 22 | 10 | Nullen |

- **Laden:** `ai_route > 2` oder ein Byte 22–31 ≠ 0 → `TTOS_ERR_IO` (nichts übernommen). Erfolg mit `ai_route` 1/2 → Route mit Quelle `DB` übernehmen (§8.12), sonst keine Wirkung. M7a-Dateien (Byte 21 = 0) bleiben gültig.
- **Speichern:** Byte 21 = die gespeicherte Route (nicht zwingend die aktuelle). Version bleibt 1, Größenformel unverändert.
- `ttsb_db_clear` lässt die gespeicherte Route unverändert. `ttsb_db_counts` und die Logzeilen `TTOS_SBDB_LOAD`/`TTOS_SBDB_SAVE` bleiben **wörtlich** wie in Rev 7.

### 8.12 `ai_bridge`: lokaler Slot und Routing (neu, normativ, Owner rust_drivers)

**Zustand (statisch, R13):** `route` (LOCAL/HOST), `route_source` (DEFAULT/USER/DB), `saved_route` (0/1/2), `stealth`, `com2_present` (aus `ttai_init`), `local_available`, `local_state` (`TTOS_AI_LOCAL_*`), `engine_pid`, `local_model[24]`, Zähler `local_requests`, `local_tok_s_x10`; Host-Slot wie Rev 6; **lokaler Slot**: `id`, `owner`, Phase (`FREE`, `QUEUED`, `TAKEN`, `DONE`, `ERROR`), aufgelöste Parameter, `prompt[4096]`, `prompt_len`, `answer[16384]`, `answer_len`, `err` (TTOS-Code), `err_text[64]`, `start_ms`, `pieces`. Request-ids: ein gemeinsamer Zähler ab 1 für beide Slots.

| Funktion | Verhalten |
|---|---|
| `ttai_local_init(available, stealth)` | `local_available = available`, `local_state = available ? IDLE : NONE`. Route = `LOCAL`, wenn `stealth` oder kein COM2, sonst `HOST`. Quelle `DEFAULT`. Log `TTOS_AI_ROUTE route=<local\|host> source=default local=<none\|idle>`. |
| `ttai_set_route(route, persist)` | `route ∉ {LOCAL, HOST}` → `INVAL`. Route setzen, Quelle `USER`. `persist` → `saved_route = route`, `sandbox.db` dirty. Log `TTOS_AI_ROUTE route=<r> source=user persist=<0\|1>`. Laufende Anfragen bleiben. Rückgabe 0. |
| DB-Anwendung (crate-intern, aus `ttsb_db_load`) | `saved_route = v`. Ist die Quelle nicht `USER`: Route = v, Quelle `DB`, Log `TTOS_AI_ROUTE route=<r> source=db`. |
| `ttai_route()` | aktuelle Route (LOCAL oder HOST) |
| `ttai_get_info(out)` | füllt `ttos_ai_info_t` (`host_state` = `ttai_state()`, `host_model` aus `ttai_model`, `route_saved = saved_route ≠ 0`). |
| `ttai_submit_ex(owner, params, prompt, len)` | Parameter prüfen wie §4.9 (`INVAL`), `len` 0 → `INVAL`, > 4096 → `TOOBIG`. Route auflösen. **HOST:** Ist die Einstellung `LOCAL` → `PERM`. Sonst Verhalten von `ttai_submit` (Rev 6 §8.6: nur `CONNECTED`, sonst `NETDOWN`; belegt → `AGAIN`), Besitzer merken. **LOCAL:** `local_state == NONE` → `NOENT`. Slot `QUEUED`/`TAKEN` → `AGAIN`. Sonst neue id, Standardwerte nach §7.20 auflösen, Prompt kopieren, Phase `QUEUED`, `start_ms`, alte Antwort verwerfen. Rückgabe id. |
| `ttai_submit(prompt, len)` | unverändert (Host-Route, Besitzer 0) |
| `ttai_read(id, …)` | gilt für beide Slots. Lokal: `RUNNING` bei `QUEUED`/`TAKEN`, `DONE`, `ERROR` (Puffer = Fehlertext). Unbekannte id → `NOENT`. Das Ergebnis bleibt bis zum nächsten Submit desselben Slots lesbar. |
| `ttai_cancel(id)` | Host wie Rev 6. Lokal `QUEUED`/`TAKEN` → `ERROR` mit Text `abgebrochen`, `err = NOENT`, Log `TTOS_AI_LOCAL cancel id=<n>`. Bei `TAKEN` liefert das nächste `EMIT` der Engine `NOENT`. |
| `ttai_request_owner(id)` | Besitzer-pid oder `NOENT` |
| `ttai_request_error(id)` | 0, wenn nicht `ERROR`. Sonst `IO` (Fehler der Engine oder des Hosts), `NETDOWN` (Bridge verloren, Kill-Switch), `NOENT` (lokal nicht verfügbar, abgebrochen) |
| `ttai_proc_exited(pid)` | Anfragen mit Besitzer `pid` → wie `ttai_cancel`. Ist `pid == engine_pid`: `engine_pid = 0`. Phase `TAKEN` → `ERROR` `Lokale Engine beendet` (`IO`, Log `TTOS_AI_LOCAL fail id=<n> err=-12`). War der Zustand `STARTING` und Phase `QUEUED` → `ERROR` `Lokale Engine konnte nicht starten` (`NOENT`). `local_state = IDLE` (bzw. `NONE`, wenn nicht verfügbar). |
| `ttai_local_wanted()` | `local_state == IDLE` ∧ Phase `QUEUED` ∧ `engine_pid == 0` |
| `ttai_local_attach(pid)` | `engine_pid = pid`, `local_state = STARTING` |
| `ttai_local_start_failed(err)` | Phase `QUEUED` → `ERROR` `Lokale Engine nicht verfuegbar` (`NOENT`, Log `TTOS_AI_LOCAL fail id=<n> err=<err>`). `engine_pid = 0`, `local_state = IDLE`. |
| `ttai_serve_ready(pid, name, len)` | `pid ≠ engine_pid` → `PERM`. Zustand ≠ `STARTING` → `INVAL`. Name prüfen (`INVAL`), `local_model` setzen, `local_state = READY`, Log `TTOS_LLM_READY model=<name>`. |
| `ttai_serve_take(pid, out, prompt, cap)` | `PERM` wie oben. Zustand `BUSY` (Engine hat `DONE` vergessen) → laufende Anfrage `ERROR` `Engine-Fehler` (`IO`), Zustand `READY`. `READY` ∧ Phase `QUEUED`: `cap < prompt_len` → `INVAL`. Sonst Phase `TAKEN`, `BUSY`, Job füllen (`params.route = LOCAL`, alle Werte aufgelöst), Rückgabe id. Sonst `AGAIN`. |
| `ttai_serve_emit(pid, id, data, len)` | `PERM` wie oben. `id` ≠ aktueller `TAKEN`-id → `NOENT`. `len` 0 oder > 1024 → `INVAL`. Passt nicht mehr in 16384 → bis zur Grenze anhängen, `TOOBIG`. Sonst anhängen, `pieces++`, 0. |
| `ttai_serve_done(pid, id, err, len)` | `PERM` wie oben. Gehört `id` zur zuletzt genommenen Anfrage: Zustand `READY`. War die Phase `TAKEN`: `len == 0` → `DONE`, `local_requests++`, `local_tok_s_x10 = pieces·10000 / max(1, ms)`, Log `TTOS_AI_LOCAL done id=<n> pieces=<p> bytes=<b> ms=<ms>`. Sonst `ERROR` mit dem (bereinigten) Text, `err = IO`, Log `TTOS_AI_LOCAL fail id=<n> err=-12`. Andere `id` → `NOENT`. |

- Der Kill-Switch wirkt nur auf den Host-Slot (unverändert Rev 6 §8.6).
- Logs enthalten nie Prompt- oder Antwortinhalte (R19).

### 8.13 Erweiterung von `abi/kernel_rust.h` in Rev 8 (FROZEN, ändert rust_drivers wörtlich)

1. Nach `#include "ttos/abi/caps.h"` die Zeile `#include "ttos/abi/ai.h"` einfügen.
2. Im Kopfkommentar nach dem Block `R7` einfügen:
   ```c
    *   R8  Rev 8 adds A.6b (local AI engine service, AI routing; spec rev 8 §8.12,
    *       §8.13). ttai_serve_* are called only by kernel/syscall/sys_ai.cpp.
   ```
3. In Section A direkt nach dem Block A.6 einfügen:

```c
/* --- A.6b Local AI engine & routing (rust_modules/ai_bridge, spec rev 8 §4.9, §8.12) --- */
void     ttai_local_init(bool available, bool stealth);
         /* boot step 8c after ttai_init: default route (stealth or no COM2 -> LOCAL,
          * else HOST); logs "TTOS_AI_ROUTE route=<r> source=default local=<none|idle>" */
int32_t  ttai_set_route(uint32_t route, bool persist);   /* TTOS_AI_ROUTE_LOCAL/HOST, INVAL */
uint32_t ttai_route(void);                                /* current route: LOCAL or HOST    */
void     ttai_get_info(ttos_ai_info_t* out);
int32_t  ttai_submit_ex(uint32_t owner_pid, const ttos_ai_params_t* params,
                        const uint8_t* prompt, size_t len);
         /* id >= 1; AGAIN (route slot busy), INVAL, TOOBIG, PERM (HOST while the
          * setting is LOCAL), NETDOWN (host bridge unavailable), NOENT (no local engine) */
int64_t  ttai_request_owner(int32_t id);                  /* owner pid (0 = kernel) or NOENT */
int32_t  ttai_request_error(int32_t id);                  /* 0 or TTOS_ERR_IO/NETDOWN/NOENT  */
void     ttai_proc_exited(uint32_t pid);                  /* cancels its requests, detaches the engine */
bool     ttai_local_wanted(void);                         /* local job queued, no engine attached */
void     ttai_local_attach(uint32_t pid);                 /* engine spawned -> STARTING      */
void     ttai_local_start_failed(int32_t err);            /* queued job -> error, engine detached */
int32_t  ttai_serve_ready(uint32_t pid, const uint8_t* model, size_t len);
int32_t  ttai_serve_take(uint32_t pid, ttos_ai_job_t* out, uint8_t* prompt, size_t cap);
         /* id >= 1, AGAIN, PERM, INVAL */
int32_t  ttai_serve_emit(uint32_t pid, int32_t id, const uint8_t* data, size_t len);
         /* 0, NOENT (cancelled/unknown: stop), TOOBIG (answer full: stop), PERM, INVAL */
int32_t  ttai_serve_done(uint32_t pid, int32_t id, const uint8_t* err, size_t err_len);
         /* err_len 0 = success; 0, NOENT, PERM, INVAL */
```

---

## 9. Sandbox & Security

### 9.1 Policy von `ttsb_check(pid, cap)`

Wie Rev 7 §9.1. **Geändert:** `TTOS_CAP_AUTO_GRANT` = `CONSOLE|GUI|SYSINFO|AI`. `ttsb_cap_describe(AI)` = `KI-Assistent und lokale Modelle verwenden`, Keyword `ai`. `AI` ist nicht in `TTSB_PERSISTABLE` (AUTO-Caps werden nie gespeichert).

### 9.2 Manifest-Grammatik

Wie Rev 7 §9.2. Neues Keyword `ai`. Liste: `console gui fs_read fs_write fs_system proc sysinfo net vault clipboard ai`.

### 9.3 Pfad → Capability

Wie Rev 5 §9.3, geändert: **`/models` und darunter: lesen → `AI`, schreiben → `FS_SYSTEM`.** `ttsb_cap_describe(FS_SYSTEM)` = `Systembereiche aendern (/system, /apps, /models)` (unverändert).

### 9.4 Ablauf bei Syscalls mit Prompt

unverändert (Rev 7 §9.4). `MAP_FILE` und `AI_STREAM SUBMIT` nutzen denselben Fluss.

### 9.5 Invarianten (alle Worker)

Wie Rev 7 §9.5. Neu:
- **Lokale Route:** Anfragen mit Route `LOCAL` berühren weder COM2 noch die NIC. Der Kill-Switch hat darauf keinen Einfluss.
- **Host-Route** nur, wenn die Einstellung `HOST` ist **und** der Aufrufer `net` hat (Kernel-Apps ausgenommen, sie folgen der Einstellung).
- **Engine:** Nur der vom Kernel gestartete pid darf `AI_SERVE` nutzen. Die Engine hat nur `console` und `ai`. Sie nullt Prompt- und KV-Puffer nach jedem Job.
- **Inhalte:** Prompts und Antworten erscheinen in keinem Log (Kernel, Rust, Engine im Dienstbetrieb). Ausnahme: der feste Testprompt von `llm --selftest`.
- **`/models`** ist nur lesbar. `MAP_FILE`-Seiten sind nur lesend und NX.

### 9.6 Bekannte Einschränkungen (bewusst)

Wie Rev 7 §9.6. Neu: Anfragen verschiedener Programme laufen nacheinander durch denselben Engine-Prozess. Die Integrität der Modelle stützt sich auf die ISO (Hash in `SHA256SUMS`, kein Laufzeit-Hash). `MAP_FILE`-Seiten können Nachbardaten desselben Moduls zeigen (§4.8 Nr. 11).

### 9.7–9.9

unverändert (Rev 7 §9.7–§9.9).

### 9.10 Zero-Trace

Wie Rev 7 §9.10. Ergänzt: Der Speicher der Engine (Laufzeitpuffer, KV-Cache) gehört nach `proc::shutdown_all()` zu den freien Frames und wird genullt. Die lokalen Rust-Puffer nullt `ttos_rust_wipe` (§8.11). Nicht genullt (dokumentiert): die Frames des Moduls `models.tar` (öffentliche, nur lesbare Daten).

---

## 10. Userspace-ABI (libttos, `ttos.h` FROZEN; Implementierung kernel_core, libm rust_drivers)

### 10.1–10.9

unverändert (Rev 7 §10.1–§10.9).

### 10.10 Header-Änderungen in Rev 8 (wörtlich)

**`kernel/include/ttos/abi/ai.h`** (neu, FROZEN, sched_abi legt die Datei wörtlich an):

```c
#pragma once

/*
 * TTOS 1.0 - Shared ABI: AI requests (local engine /bin/llm.elf, host bridge)
 *
 * FROZEN INTERFACE (owner: architect, spec rev 8 §4.6, §4.9). Kernel side:
 * sched_abi (kernel/syscall/sys_ai.cpp), rust_drivers (rust_modules/ai_bridge).
 * User side: libttos (ttos_ai_*), /bin/llm.elf (engine service).
 *
 * TTOS_SYS_AI_STREAM buffers:
 *   SUBMIT: [ttos_ai_params_t][prompt], len = sizeof(params) + 1..TTOS_AI_PROMPT_MAX
 *   READ  : answer bytes (UTF-8; whole code points while the request runs)
 *   INFO  : ttos_ai_info_t
 * TTOS_SYS_AI_SERVE (engine process only):
 *   READY : model name   TAKE: [ttos_ai_job_t][prompt]   EMIT: answer piece
 *   DONE  : empty (success) or ASCII error text
 */

#include "ttos/abi/types.h"
#include "ttos/abi/net.h"     /* TTOS_AI_PROMPT_MAX, TTOS_AI_ANSWER_MAX */

#define TTOS_AI_ROUTE_DEFAULT   0u   /* system setting (TT-Settings > KI)             */
#define TTOS_AI_ROUTE_LOCAL     1u   /* local engine, nothing leaves the machine      */
#define TTOS_AI_ROUTE_HOST      2u   /* host bridge over COM2 (needs TTOS_CAP_NET)    */

#define TTOS_AI_OP_SUBMIT       1u
#define TTOS_AI_OP_READ         2u
#define TTOS_AI_OP_CANCEL       3u
#define TTOS_AI_OP_INFO         4u

#define TTOS_AI_SERVE_READY     1u
#define TTOS_AI_SERVE_TAKE      2u
#define TTOS_AI_SERVE_EMIT      3u
#define TTOS_AI_SERVE_DONE      4u

#define TTOS_AI_LOCAL_NONE      0u   /* no model or no /bin/llm.elf                   */
#define TTOS_AI_LOCAL_IDLE      1u   /* available, engine is started on demand        */
#define TTOS_AI_LOCAL_STARTING  2u   /* engine spawned, loading the model             */
#define TTOS_AI_LOCAL_READY     3u   /* engine waits for a job                        */
#define TTOS_AI_LOCAL_BUSY      4u   /* engine generates                              */

#define TTOS_AI_SRC_DEFAULT     0u   /* boot default (stealth or no COM2 -> local)    */
#define TTOS_AI_SRC_USER        1u   /* changed at runtime                            */
#define TTOS_AI_SRC_DB          2u   /* loaded from /system/sandbox.db                */

#define TTOS_AI_TEMP_DEFAULT        0xFFFFFFFFu  /* -> 800 (0.8)                       */
#define TTOS_AI_MAX_TOKENS_DEFAULT  256u
#define TTOS_AI_MAX_TOKENS_MAX      1024u
#define TTOS_AI_EMIT_MAX            1024u        /* bytes per TTOS_AI_SERVE_EMIT       */
#define TTOS_AI_ERRTEXT_MAX         60u          /* bytes of a TTOS_AI_SERVE_DONE text */
#define TTOS_AI_MODEL_NAME_MAX      24u          /* incl. NUL; [A-Za-z0-9._-]          */

typedef struct ttos_ai_params {
    uint32_t route;              /* TTOS_AI_ROUTE_*                                       */
    uint32_t max_tokens;         /* local: 0 = default, 1..TTOS_AI_MAX_TOKENS_MAX          */
    uint32_t temperature_milli;  /* local: 0..2000 (0 = greedy) or TTOS_AI_TEMP_DEFAULT    */
    uint32_t top_p_milli;        /* local: 0 = default (900), 1..1000 (1000 = off)         */
    uint64_t seed;               /* local: 0 = random                                     */
    char     model[TTOS_AI_MODEL_NAME_MAX]; /* local: "" = /models/default, else dir name */
} ttos_ai_params_t;
TTOS_STATIC_ASSERT(sizeof(ttos_ai_params_t) == 48, "ttos_ai_params_t must be 48 bytes");

typedef struct ttos_ai_job {
    int32_t          id;          /* request id >= 1                                      */
    uint32_t         prompt_len;  /* 1..TTOS_AI_PROMPT_MAX bytes following this header     */
    ttos_ai_params_t params;      /* route LOCAL, every default resolved, seed != 0        */
} ttos_ai_job_t;
TTOS_STATIC_ASSERT(sizeof(ttos_ai_job_t) == 56, "ttos_ai_job_t must be 56 bytes");

typedef struct ttos_ai_info {
    uint8_t  route;              /* current route: TTOS_AI_ROUTE_LOCAL or _HOST           */
    uint8_t  route_source;       /* TTOS_AI_SRC_*                                          */
    uint8_t  local_state;        /* TTOS_AI_LOCAL_*                                        */
    uint8_t  host_state;         /* 0 none, 1 waiting, 2 connected, 3 blocked              */
    uint8_t  stealth;            /* 1 = stealth mode                                       */
    uint8_t  route_saved;        /* 1 = a route is stored in /system/sandbox.db            */
    uint8_t  _pad[2];
    uint32_t local_requests;     /* finished local requests since boot                    */
    uint32_t local_tok_s_x10;    /* pieces per second of the last local request, x10       */
    char     local_model[TTOS_AI_MODEL_NAME_MAX]; /* loaded model, "" = none yet           */
    char     host_model[48];     /* host model, "" if not connected                        */
} ttos_ai_info_t;
TTOS_STATIC_ASSERT(sizeof(ttos_ai_info_t) == 88, "ttos_ai_info_t must be 88 bytes");
```

**`kernel/include/ttos/abi/syscall.h`** (sched_abi):
1. Kopfkommentar `spec rev 7 §4.4, §4.6, §4.7` → `spec rev 8 §4.4, §4.6-§4.9`. In der Liste der Aufrufe, die blockieren können, `AI_STREAM` und `AI_SERVE` ergänzen.
2. Die Zeile `#define TTOS_SYS_COUNT        45` ersetzen durch:

```c
#define TTOS_SYS_MAP_FILE     45  /* (const char* path, size_t len, uint64_t* out_size)       user VA (> 0)    */
#define TTOS_SYS_AI_STREAM    46  /* (uint32 op, int64 id, void* buf, size_t len, int64 timeout_ms) abi/ai.h   */
#define TTOS_SYS_AI_SERVE     47  /* (uint32 op, int64 id, void* buf, size_t len, int64 timeout_ms) engine only */
#define TTOS_SYS_COUNT        48
```

**`kernel/include/ttos/abi/caps.h`** (sched_abi):
1. Keyword-Zeile → `Capability keywords: console gui fs_read fs_write fs_system proc sysinfo net vault clipboard ai`.
2. Nach der Zeile `  - TTOS_CAP_NET -> ASK like other non-auto caps (spec rev 6 §9.1)` einfügen: `  - TTOS_CAP_AI is auto-granted when declared (spec rev 8 §9.1)`.
3. Kommentar von `TTOS_CAP_FS_SYSTEM` → `/* any access below /system, writes below /models */`.
4. Die Zeile `/*      bit 10 reserved: TTOS_CAP_NET_RAW (M7b) … */` ersetzen durch:

```c
#define TTOS_CAP_AI         (1ull << 10) /* local AI engine, reading /models (AUTO, spec rev 8 §9.1) */
/*      bit 11 reserved: TTOS_CAP_NET_RAW (M7b)                                          */
```

5. `#define TTOS_CAP_ALL_DEFINED (0x3FFull)` → `#define TTOS_CAP_ALL_DEFINED (0x7FFull)`.
6. `#define TTOS_CAP_AUTO_GRANT  (TTOS_CAP_CONSOLE | TTOS_CAP_GUI | TTOS_CAP_SYSINFO)` → `#define TTOS_CAP_AUTO_GRANT  (TTOS_CAP_CONSOLE | TTOS_CAP_GUI | TTOS_CAP_SYSINFO | TTOS_CAP_AI)`.

**`kernel/fs/initrd.hpp`** (sched_abi): nach der Klasse `Initrd` einfügen:

```cpp
// Second Limine module boot():/boot/models.tar (spec rev 8 §5.13), served
// read-only below /models by Vfs. Same USTAR rules as the initrd; data pointers
// are HHDM addresses into the physically contiguous module.
class ModelStore {
public:
    static constexpr size_t MAX_ENTRIES = 64;

    // Parses the archive, zero-fills the rest of the module's last page and logs
    // "TTOS_MODELS_OK files=<n> models=<m> bytes=<size>", or logs
    // "TTOS_MODELS_BAD reason=<text>" and returns false (store stays empty).
    static bool init(const void* base, uint64_t size);
    static bool ready();
    static size_t count();
    static const InitrdEntry* at(size_t index);
    static const InitrdEntry* find(const char* rel_path);   // relative to /models, exact
    // Number of directories <name> that contain <name>/model.bin.
    static size_t model_count();
};
```

Und im Kopfkommentar nach `VFS mapping: …` die Zeile ` * models.tar (second module) is served below /models, see ModelStore (spec rev 8 §5.13).` einfügen. Kommentar zu `Initrd::init`: `// Parses the USTAR image (zero-fills the rest of the last page, spec rev 8 §5.2). Missing parent directories are synthesised.`

**`kernel/proc/proc.hpp`** (sched_abi): nach `shutdown_all` einfügen:

```cpp
// Local AI engine service (spec rev 8 §7.18, E16): starts /bin/llm.elf --serve
// on demand (ttai_local_wanted), reaps it, enforces the 30 s start timeout and
// the 10 s back-off. pid-0 main loop only, right after ttai_poll().
void llm_service_poll(uint64_t now_ms);
```

**`kernel/fs/vfs.hpp`** (rust_drivers):
1. Im Klassenkommentar die Zeile `"/bin/..." and "/share/..." (top-level initrd dirs) are served read-only from the initrd, everything else from TTFS` ersetzen durch `"/bin/...", "/share/..." (initrd) and "/models/..." (models.tar, spec rev 8 §5.13) are served read-only from boot modules, everything else from TTFS`.
2. Kommentar von `VfsStat::in_initrd` → `// entry of a read-only boot module (initrd or models.tar)`.
3. Kommentar von `list`: `"/" additionally lists the top-level initrd directories (bin, share).` → `"/" additionally lists bin, share and models (once each).`
4. Nach `initrd_file` einfügen:

```cpp
    // Zero-copy access to a file of a read-only boot module: initrd (/bin,
    // /share) or models.tar (/models), spec rev 8 §4.8, §5.4. false for TTFS
    // paths, directories and missing files. *data is an HHDM address.
    static bool module_file(const char* path, const uint8_t** data, uint64_t* size);
```

**`kernel/apps/registry.hpp`** (shell_ui): am Ende des Namespaces (nach `launcher_activate`) einfügen:

```cpp
// ---- Spotlight inline answers (spec rev 8 §6.12, §7.19) --------------------
enum class AnswerState : uint8_t { IDLE = 0, RUNNING = 1, DONE = 2, ERROR = 3 };

// Starts an inline answer for an ASSISTANT target (cancels a previous one).
// Returns false if the text is empty or a TT-AI system command; the caller
// then uses launcher_activate() instead.
bool        launcher_answer_start(const char* text);
// Copies the answer so far (UTF-8, whole code points, at most cap-1 bytes,
// NUL-terminated; on ERROR the error message) and returns the state.
AnswerState launcher_answer_poll(char* out, size_t cap);
// One status line, e.g. "Lokal: stories260K" or "Host-KI: llama3.2". Returns length.
size_t      launcher_answer_status(char* out, size_t cap);
void        launcher_answer_cancel();
// Hands question, answer so far and a running request over to TT-AI and opens it.
void        launcher_answer_to_ai();
```

**`userspace/libttos/include/ttos.h`** (kernel_core):
1. Kopfkommentar `spec rev 7 §10` → `spec rev 8 §10`.
2. Bei den ABI-Includes `#include "ttos/abi/ai.h"` ergänzen.
3. Nach dem Clipboard-Block einfügen:

```c
/* ---- boot-module files & AI requests (spec rev 8 §4.8, §4.9, §10.10) -------- */
/* Maps a read-only boot-module file (/bin, /share, /models) without copying.  */
int64_t ttos_map_file(const char* path, const void** out_data, uint64_t* out_size); /* 0 / TTOS_ERR_* */
void    ttos_ai_params_init(ttos_ai_params_t* p);       /* route DEFAULT, every field default */
int64_t ttos_ai_submit(const ttos_ai_params_t* p_or_null, const char* prompt, size_t len,
                       int64_t timeout_ms);                              /* request id >= 1 */
int64_t ttos_ai_read(int64_t id, char* buf, size_t cap, int64_t timeout_ms); /* bytes, 0 = done */
int64_t ttos_ai_cancel(int64_t id);
int64_t ttos_ai_info(ttos_ai_info_t* out);
/* local engine service only (/bin/llm.elf --serve, spec rev 8 §7.18) */
int64_t ttos_ai_serve_ready(const char* model);
int64_t ttos_ai_serve_take(ttos_ai_job_t* job, char* prompt, size_t cap, int64_t timeout_ms); /* id */
int64_t ttos_ai_serve_emit(int64_t id, const char* data, size_t len);
int64_t ttos_ai_serve_done(int64_t id, const char* error_or_null);
```

**Semantik der Wrapper** (kernel_core): `ttos_map_file` übergibt `strlen(path)`, setzt `*out_data` nur bei Erfolg. `ttos_ai_submit` baut `[params][prompt]` in einem `malloc`-Puffer (`NULL` → `ttos_ai_params_init`) und ruft `AI_STREAM SUBMIT`. `ttos_ai_read`/`cancel`/`info` rufen die jeweilige Operation. `ttos_ai_serve_take` nutzt einen internen statischen Puffer (56 + 4096 Byte), kopiert den Job und höchstens `cap` Prompt-Bytes (NUL, wenn `cap > prompt_len`; `cap ≤ prompt_len` → `TOOBIG`, der Job gilt trotzdem als genommen). `ttos_ai_serve_done(id, NULL)` = Erfolg. Alle Wrapper liefern den rohen Rückgabewert (`TTOS_ERR_*`).

---

## 11. Integration, Test & Abnahme

### 11.1 Ablauf nach der Welle

1. `python scripts/build_iso.py --test` (Referenzprüfung, Lauf A + Lauf B)
2. `python scripts/build_iso.py --test --stealth`
3. `python scripts/build_iso.py --release`

Fehlerzuordnung wie Rev 7 §11.1. Zusätzlich: `[llm]`-Zeilen fehlen oder weichen ab → sched_abi (Engine/Port, `MAP_FILE`). `[llm-stream]`/`[ai-route]` falsch → sched_abi (`AI_STREAM`) und rust_drivers (`ai_bridge`). `TTOS_MODELS_*` → kernel_core (Modul/ISO) bzw. sched_abi (Parser). Referenzprüfung → kernel_core.

### 11.2 QEMU & Host-Harness (Owner kernel_core in `build_iso.py`)

Wie Rev 7 §11.2, geändert:

- **Gesamt-Timeouts** bis `TTOS_USER_OK`/`_FAIL`: Lauf A (normal und stealth) **420 s**, Lauf B **200 s**. Danach wie bisher 45 s für das Ausschalten.
- **Referenzprüfung (neu, vor dem ersten QEMU-Lauf, `--test` mit und ohne `--stealth`):** `scripts/llm_ref.py` erzeugt mit `stories260K/model.bin` und `tokenizer.bin` (aus `B/models.tar`) für Prompt `Once upon a time`, Temperatur 0, 60 Tokens die Token-IDs, den Text und den kleinsten Logit-Abstand. Vergleich mit den gepinnten Werten aus §11.8: gleich → `[TTOS][PASS] llm reference: tokens=60 bytes=164 sha256=e4e11d5c…`, sonst `[TTOS][FAIL] llm reference: <grund>` (Exit 1).
- **Lauf A stealth (geändert):** Test-Config ohne `aitest=1` (§3.2). QEMU **ohne** zweiten `-serial` (kein COM2), **keine** KI-Attrappe:

```text
qemu-system-x86_64 -M pc -m 512M -cpu qemu64,+smep,+smap -cdrom build/ttos-test.iso \
  -drive file=build/ttfs-test.img,format=raw,if=ide,index=0 \
  -serial file:build/serial-test.log \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:<in_port>-:7777 \
  -device e1000,netdev=net0,mac=52:54:00:12:34:56 \
  -rtc base=localtime -vga std -display none -no-reboot
```

  Host-Prüfung stealth: `tcp ≥ 3`, `udp ≥ 3`, `probe = 1`, Ausgabe `[TTOS][PASS] host checks: tcp=<n> udp=<n> ai=0 probe=1`.
- Lauf A normal und Lauf B: QEMU-Aufrufe unverändert (Rev 7 §11.2).
- **Gast-LLM-Prüfung (neu, Lauf A normal und stealth):** aus dem Serial-Log `[llm] ids=…` parsen und mit den Referenz-IDs vergleichen (ganze Folge, weil der Referenz-Abstand ≥ 1e-3 ist; allgemein: Vergleich bis zum ersten Schritt mit Abstand < 1e-3). `[llm] text="…"` entschlüsseln (§11.4) und mit dem Referenztext vergleichen. `[llm-stream] chunks=<n> bytes=164 match=1` mit `n ≥ 2`. Ausgabe `[TTOS][PASS] llm guest: cli+stream match reference (chunks=<n>)` bzw. `[TTOS][FAIL] llm guest: <grund>`.
- **`scripts/llm_ref.py`** (neu, kernel_core, nur Standardbibliothek): Funktion `generate(model_path, tokenizer_path, prompt: str, max_tokens: int) -> RefResult` mit `prompt_ids`, `ids`, `text` (bytes), `min_margin`. Rechnet in `double`, gleiche Schritte wie §7.18 Nr. 5 (Encode exakt wie `run.c`: Dummy-Präfix `" "` bei nicht leerem Text, UTF-8-Codepoints mit Byte-Fallback `+3`, Paar-Merges nach höchstem Score; RMSNorm mit `1e-5`; RoPE `1/10000^(head_dim/head_size)` auf `q` und für `i < kv_dim` auf `k`; Grouped-Query-Attention; SwiGLU; Argmax = erstes Maximum; Decode mit Leerzeichen-Kürzung nach BOS und `<0xXX>`-Bytes; Filter wie §7.18). CLI: `python scripts/llm_ref.py --check` prüft die Werte aus §11.8 mit `userspace/models/stories260K/` (Exit 0/1); `--model M --tokenizer T --prompt P -n N` gibt IDs und Text aus. Laufzeit für den Testfall ≤ 10 s.

### 11.3 Erwartete Marker & Pflichtzeilen (Owner der Prüfung: kernel_core)

**Lauf A – Marker (Reihenfolge verbindlich):**

| # | Marker | Normal | Stealth |
|---|---|---|---|
| 1 | `TTOS_BUILD kind=dev` | ✓ | ✓ |
| 2 | `TTOS_CPU nx=1 smep=1 smap=1` | ✓ | ✓ |
| 3 | `TTOS_INITRD_OK files=` | ✓ | ✓ |
| **3b** | **`TTOS_MODELS_OK files=`** | ✓ | ✓ |
| 4 | `TTOS_TTFS_FORMAT reason=empty` | ✓ | – |
| 5 | `TTOS_TTFS_OK mode=` | `mode=normal disk=1 unlocked=0` | `mode=stealth disk=0 unlocked=1` |
| 6 | `TTOS_SANDBOX_OK` | ✓ | ✓ |
| 7 | `TTOS_CRYPTO_OK sha256=ok blake3=ok chacha20=ok` | ✓ | ✓ |
| 8 | `TTOS_ACPI_OK` | ✓ | ✓ |
| 9 | `TTOS_NET_OK nic=e1000 mac=52:54:00:12:34:56` | ✓ | ✓ |
| 10 | COM2 | `TTOS_COM2_OK` | **`TTOS_COM2_NONE`** |
| **10b** | **`TTOS_AI_ROUTE`** | `TTOS_AI_ROUTE route=host source=default` | `TTOS_AI_ROUTE route=local source=default` |
| 11–24 | wie Rev 7 §11.3 (Nr. 11 `TTOS_TTFS_UNLOCK ok source=test` nur normal) | ✓ | ✓ |

**Lauf A – Pflichtzeilen** (beliebige Reihenfolge, vor `TTOS_USER_OK`):
- **normal:** alle Pflichtzeilen aus Rev 7 §11.3 (unverändert, inkl. `TTOS_AI_BRIDGE state=connected model=ttos-test` und `[selftest] 33 ai_bridge ok`)
- **stealth:** alle Pflichtzeilen aus Rev 7 §11.3 **außer** `TTOS_AI_BRIDGE state=connected model=ttos-test` und `[selftest] 33 ai_bridge ok`; stattdessen `[selftest] 33 ai_bridge skip`
- **neu, beide:** `[selftest] 38 llm_cli ok`, `[selftest] 39 ai_local_stream ok`, `[selftest] 40 ai_route ok`, `[llm] model=stories260K dim=64 layers=5 heads=8 kv_heads=4 vocab=512 seq=512`, `[llm] tokens=60 bytes=164`, `[llm] selftest ok`, `[llm-stream] chunks=` (geprüft nach §11.2), `TTOS_LLM_SERVICE start pid=`, `TTOS_LLM_READY model=stories260K`, `TTOS_AI_LOCAL done id=`
- **neu, normal:** `[ai-route] route=host source=default stealth=0`
- **neu, stealth:** `[ai-route] route=local source=default stealth=1`, `[ai-route] default=ok`, `[ai-route] ask=ok`
- nach `TTOS_USER_OK` wie Rev 7: `TTOS_WM_PERF frames=`

**Lauf B – Marker (Reihenfolge verbindlich):** wie Rev 7 §11.3, mit `TTOS_MODELS_OK files=` direkt nach `TTOS_INITRD_OK files=` und **`TTOS_AI_ROUTE route=local source=default`** direkt nach `TTOS_NET_STATIC ip=10.0.2.16/24 gw=10.0.2.2 dns=10.0.2.3`.

**Lauf B – Pflichtzeilen** (vor `TTOS_USER_OK`): wie Rev 7, dazu `TTOS_AI_ROUTE route=local source=db`, `[selftest] 38 llm_cli skip`, `[selftest] 39 ai_local_stream skip`, `[selftest] 40 ai_route ok`, `[ai-route] route=local source=db stealth=0`, `[ai-route] default=ok`, `[ai-route] ask=ok`, `TTOS_LLM_READY model=stories260K`.

**Lauf A – Seed (nach `TTOS_USER_OK`, Pflichtzeile):** `TTOS_AI_ROUTE route=local source=user persist=1` (vor `TTOS_SBDB_SAVE ok grants=2 rules=1`).

**Verboten in allen Läufen** (zusätzlich zu Rev 7 §11.3): `TTOS_MODELS_NONE`, `TTOS_MODELS_BAD`, `[llm] selftest FAIL`, `TTOS_LLM_SERVICE fail`, `TTOS_LLM_SERVICE timeout`, `TTOS_AI_LOCAL fail`.

**Zusätzlich verboten im Stealth-Lauf:** `TTOS_COM2_OK`, `TTOS_AI_BRIDGE state=connected`. (`TTOS_COM2_NONE` ist dort Marker, im Normallauf A bleibt es verboten.)

**Erlaubt:** `TTOS_AI_LOCAL cancel id=` (Abbruchtest), `TTOS_LLM_SERVICE exit pid=` (beim Herunterfahren mit `code=-9`).

### 11.4 Prüfumfang von `selftest` (Owner shell_ui)

Format und Prüfungen 1–37 **unverändert** (Rev 7 §11.4).

- **Normalmodus** (ohne `persist=2`): 1–35 laufen (33 nur mit `aitest=1`, sonst `skip`), 36 und 37 melden `skip`, **38, 39, 40 laufen**.
- **`persist=2`**: 1–35 melden `skip`, es laufen 36, 37, **40** (in dieser Reihenfolge), **38 und 39 melden `skip`**. Weiterhin keine Vorab-Freigabe (`ai` ist AUTO, es entsteht kein Popup).

Die gepinnten Werte (Prompt, IDs, Text) stehen in §11.8 und werden wörtlich in `userspace/apps/selftest/main.c` (shell_ui) und `userspace/runtimes/llama2c/port/llm_main.c` (sched_abi) übernommen. Der Text steht im Quelltext als ASCII-Literal mit `\n`.

| Nr | Name | Prüfung |
|---|---|---|
| 38 | `llm_cli` | `/bin/llm.elf --selftest` (90 s), Status 0 |
| 39 | `ai_local_stream` | a) `ttos_ai_info(&i) == 0`, `i.local_state ≠ NONE`. b) Parameter: `route LOCAL`, `max_tokens 60`, `temperature_milli 0`, `top_p_milli 0`, `seed 1`, `model "stories260K"`. `id = ttos_ai_submit(&p, "Once upon a time", 16, 120000)` ≥ 1. c) Schleife `n = ttos_ai_read(id, buf + off, 4096 − off, 60000)`: n > 0 → `chunks++`, `off += n`. n = 0 → fertig. n < 0 → FAIL. d) `off == 164`, Bytes gleich dem Referenztext, `chunks ≥ 2`. Ausgabe `[llm-stream] chunks=<n> bytes=<off> match=<0\|1>`. e) **Abbruch:** `max_tokens 1024`, sonst gleich → `id2 ≥ 1`, ein `ttos_ai_read(id2, …, 60000) > 0`, `ttos_ai_cancel(id2) == 0`, `ttos_ai_read(id2, …, 0) == NOENT`. f) `max_tokens 4` → `id3 ≥ 1` (Timeout 30000), lesen bis 0, insgesamt > 0 Byte. |
| 40 | `ai_route` | a) `ttos_ai_info(&i) == 0`. Ausgabe `[ai-route] route=<local\|host> source=<default\|user\|db> stealth=<0\|1> local=<state>`. b) Erwartung: `stealth == 1` → `route LOCAL`, `source DEFAULT`. Sonst `source DB` → `route LOCAL`. Sonst `source DEFAULT` → `route == (host_state == 0 ? LOCAL : HOST)`. Abweichung → FAIL. c) Bei `route LOCAL`: `ttos_ai_params_init(&p)`, `p.max_tokens = 60`, `p.temperature_milli = 0`, `p.model = "stories260K"` (Route bleibt `DEFAULT`) → Antwort wie 39 c/d → Ausgabe `[ai-route] default=ok`. Dann `ttos_ai_ask("Once upon a time", 16, out, 16384, 120000) > 0` → `[ai-route] ask=ok bytes=<n>`. Dann `p.route = HOST` → `ttos_ai_submit == PERM`. d) Bei `route HOST`: Ausgabe `[ai-route] host=ok` (die Host-Route deckt Prüfung 33 ab). |

**`llm --selftest`** (sched_abi, `port/llm_main.c`), Ausgaben auf `stdout` (ohne Konsole im Serial-Log):
1. `ttos_map_file("/models/stories260K/model.bin")` → 0, Größe 1056540, Header `64,172,5,8,4,512,512`. `…/tokenizer.bin` → 0, Größe 6227, `max_token_length` 7. Ausgabe `[llm] model=stories260K dim=64 layers=5 heads=8 kv_heads=4 vocab=512 seq=512`.
2. Negativfälle: `ttos_map_file("/models/stories260K")` → `ISDIR`. `"/models/fehlt.bin"` → `NOENT`. `"/models/../system/sandbox.db"` → `PERM` (normalisiert `/system/…`, Cap `FS_SYSTEM`).
3. `encode("Once upon a time")` = `[1, 403, 407, 261, 378]`.
4. Greedy-Generierung mit 60 Tokens (§7.18 Nr. 5). Ausgaben: `[llm] ids=<60 Zahlen, Komma ohne Leerzeichen>`, `[llm] text="<escaped>"` (Escape: `\` → `\\`, `"` → `\"`, Zeilenumbruch → `\n`, andere Bytes < 0x20 oder ≥ 0x7F → `\xNN` mit zwei Hex-Kleinbuchstaben), `[llm] tokens=60 bytes=164 ms=<ms> tok_s=<x.y>`.
5. IDs und Text gleich §11.8 → `[llm] selftest ok`, Exit 0. Sonst `[llm] selftest FAIL <schritt>`, Exit 1.

### 11.5 `fpustress`

unverändert.

### 11.6 Manuelle Checkliste (nach bestandenem `--test`)

Offene Punkte aus Rev 7 §11.6 bleiben. **Neu in M6b** (mit `--run`):
- [ ] TT-Term: `llm Once upon a time` → Text erscheint Wort für Wort, danach `llm: stories260K, … tok/s`.
- [ ] Alt+Space, `?Once upon a time`, Enter → Antwort läuft in der Leiste mit. `Esc` bricht ab. `Ctrl+Enter` öffnet TT-AI mit der Antwort.
- [ ] TT-AI im Stealth-Modus ohne `ai_bridge.py`: Statuszeile `Lokal: stories260K`, Antwort streamt.
- [ ] TT-Settings > KI: `Host-Bridge` + `dauerhaft speichern` → Neustart (entsperrt) → Quelle `gespeichert`. Zurück auf `Lokal`.
- [ ] `--run` mit `python scripts/ai_bridge.py --echo` und Route Host: TT-AI antwortet `ECHO: …`. Kill-Switch an: Host-Route meldet gesperrt, lokale Route funktioniert weiter.
- [ ] `python scripts/build_iso.py --run --model stories15M` (nach `fetch_runtimes.py --only model:stories15M`): `llm --info` listet beide Modelle, TT-AI nutzt `stories15M`.
- [ ] TT-Files zeigt `/models` schreibgeschützt.

### 11.7 Release-Smoke (Owner kernel_core)

Wie Rev 7 §11.7, geändert: Das Image hat 1 MiB wie die übrigen Test-Images (A90). **Marker:** `TTOS_MODELS_OK` direkt nach `TTOS_INITRD_OK`, **`TTOS_AI_ROUTE route=local source=default`** direkt nach `TTOS_NET_OK nic=e1000` (kein COM2 im Smoke). **Verboten** zusätzlich: `TTOS_MODELS_NONE`, `TTOS_MODELS_BAD`. Zusätzlich prüft `--release` nach dem Build: `models.tar` in der ISO, `THIRD_PARTY.txt` enthält die Zeilen `llama2.c`, `350e04fe35433e6d2941dce5a1f53308f87058eb`, `TinyStories stories260K`, `CDLA-Sharing-1.0` (sonst `RuntimeError`).

### 11.8 Referenzwerte des LLM-Tests (neu, normativ)

| Größe | Wert |
|---|---|
| Modell | `/models/stories260K/model.bin` (1056540 Byte, SHA-256 `b0a507e7…2f696`), Header `dim 64, hidden 172, layers 5, heads 8, kv_heads 4, vocab 512 (geteilt), seq 512` |
| Tokenizer | `/models/stories260K/tokenizer.bin` (6227 Byte, SHA-256 `037cb335…0c312`), `max_token_length` 7 |
| Prompt | `Once upon a time` (16 Byte) |
| Prompt-IDs | `1,403,407,261,378` |
| Parameter | Temperatur 0 (Argmax), `max_tokens` 60, `top_p` und `seed` ohne Einfluss |
| Antwort-IDs (60) | `432,383,286,261,376,298,315,421,395,317,426,338,401,396,267,337,410,408,419,292,411,322,265,282,295,433,426,385,328,432,358,394,261,370,432,352,266,268,388,426,338,391,266,267,337,335,312,432,398,312,286,267,414,270,333,415,426,13,438,310` |
| Antworttext (164 Byte, C-Literal) | `", there was a little girl named Lily. She loved to play outside in the park. One day, she saw a big, red ball. She wanted to play with it, but it was too high.\nLily"` |
| SHA-256 des Textes | `e4e11d5cec0882af04efd561c5e2dd575cf78d012b50c65d59a038376f954832` |
| kleinster Logit-Abstand (Referenz, double) | 0,0711 |
| Plausibilität | Leerer Prompt, 40 Tokens → `Once upon a time, there was a little girl named Lily. She loved to play outside in the park. One day, she saw a big, r` (deckt sich mit `readme.md` des Modells) |

---

## 12. Ownership

### 12.1 FROZEN (nur der Architekt ändert)

| Datei | Umfang | M6b |
|---|---|---|
| `kernel/include/ttos/abi/syscall.h` | komplett | **ändert sched_abi wörtlich** (§10.10: 45–47, COUNT 48) |
| `kernel/include/ttos/abi/caps.h` | komplett | **ändert sched_abi wörtlich** (§10.10: `AI`, `ALL_DEFINED`, `AUTO_GRANT`) |
| **`kernel/include/ttos/abi/ai.h`** | komplett | **neu, legt sched_abi wörtlich an** (§10.10) |
| `kernel/include/ttos/abi/{types,fs,proc,win,net}.h` | komplett | unverändert |
| `kernel/include/ttos/abi/kernel_rust.h` | komplett | **ändert rust_drivers wörtlich** (§8.13) |
| `kernel/fs/initrd.hpp` | komplett | **ändert sched_abi wörtlich** (§10.10: `ModelStore`) |
| `kernel/proc/proc.hpp` | komplett | **ändert sched_abi wörtlich** (§10.10: `llm_service_poll`) |
| `kernel/fs/vfs.hpp` | komplett | **ändert rust_drivers wörtlich** (§10.10: `module_file`, Kommentare) |
| `kernel/apps/registry.hpp` | komplett | **ändert shell_ui wörtlich** (§10.10: `launcher_answer_*`) |
| `userspace/libttos/include/ttos.h` | komplett | **ändert kernel_core wörtlich** (§10.10) |
| `kernel/fs/sbdb.hpp`, `kernel/power/power.hpp`, `kernel/gui/wm.hpp`, `kernel/gui/ui.hpp`, `userspace/tt_ui/include/tt_ui.h` | komplett | unverändert |
| `kernel/mm/address_space.hpp`, `kernel/drivers/rtc.hpp` | komplett | unverändert |
| `kernel/drivers/keyboard.hpp`, `kernel/arch/x86_64/idt.hpp` | FROZEN-Teile | unverändert |
| `userspace/runtimes/quickjs/port/qjs_port.h`, `…/ts_strip.h` | komplett | unverändert |
| `scripts/build_micropython.py`, `scripts/build_quickjs.py` (`build_objects`), `scripts/vendor_crates.py` (`verify_offline`), **`scripts/build_llm.py` (`build_objects`, §2.10)** | Signaturen | unverändert bzw. neu wie angegeben |
| `rust_modules/Cargo.toml`, `.cargo/config.toml`, `Cargo.lock`, `vendor/` | Inhalt | unverändert |
| `userspace/runtimes/llama2c/upstream/**` | Inhalt | nur durch `fetch_runtimes.py` (Hash-geprüft) |
| `docs/**`, `PLAN.md`, diese Datei, Archive Rev 5, 6, 7 | komplett | – |

### 12.2 Schreibrechte pro Worker (exklusiv)

**kernel_core**
- wie Rev 7 §12.2 (u. a. `boot/**`, `Makefile`, `scripts/**` außer `fetch_runtimes.py`, `build_micropython.py`, `build_quickjs.py`, `vendor_crates.py`, **`build_llm.py`**; `kernel/main.cpp`; `kernel/mm/**`; `kernel/drivers/**` außer `framebuffer.*`; `kernel/power/**`; `userspace/libttos/**` außer `include/math.h`, `src/math/**`)
- neu: **`scripts/llm_ref.py`**, neue libttos-Quellen (z. B. `src/ai.c`, `src/mapfile.c`)

**sched_abi**
- wie Rev 7 §12.2 (`kernel/arch/x86_64/{idt.*,interrupts.asm}`, `kernel/proc/**`, `kernel/syscall/**`, `kernel/fs/initrd.cpp`, `kernel/include/ttos/abi/{syscall,caps,net}.h` nur nach Spec, `userspace/runtimes/**` außer `quickjs/port/mod_tt_ui.c` und `quickjs/port/ts_strip.{h,c}`, `runtimes.lock` außer `crate:`-Zeilen, `scripts/fetch_runtimes.py`, `build_micropython.py`, `build_quickjs.py`)
- neu: **`kernel/include/ttos/abi/ai.h`** (nur wörtlich), **`kernel/fs/initrd.hpp`** (nur §10.10), **`kernel/syscall/sys_ai.cpp`**, **`kernel/proc/llm_service.cpp`**, **`userspace/runtimes/llama2c/**`**, **`userspace/models/**`**, **`scripts/build_llm.py`**

**rust_drivers**
- wie Rev 7 §12.2 (`rust_modules/**` außer `Cargo.toml`, `Cargo.lock`, `.cargo/`, `vendor/`; `kernel/fs/{vfs.cpp,sbdb.cpp,fs_selftest.cpp}`; `vfs.hpp`/`sbdb.hpp`/`kernel_rust.h` nur nach Spec; `scripts/vendor_crates.py`; libm; `mathtest`; `ts_strip.{h,c}`; `share/js/tests/**`)

**wm**
- wie Rev 7 §12.2 (`kernel/gui/**`, `kernel/drivers/framebuffer.*`, `userspace/tt_ui/**`, `userspace/apps/uidemo/**`, `quickjs/port/mod_tt_ui.c`)

**shell_ui**
- wie Rev 7 §12.2 (`kernel/apps/**`, `userspace/apps/**` außer `mathtest/`, `uidemo/`, `userspace/share/**` außer `share/js/tests/**`)
- neu: **`kernel/apps/registry.hpp`** (nur §10.10)

Niemand schreibt in M6b in `userspace/tt_ai/`, `docs/`, `.agents/prompts/`, `agent_pipeline.py`. Ausnahmen mit Vertrag: `Pmm::hhdm_offset()` (kernel_core, genutzt von sched_abi), `Initrd::find` (sched_abi, genutzt von `main.cpp`), `ModelStore::*` (sched_abi, genutzt von `main.cpp` und `vfs.cpp`).

### 12.3 Abhängigkeiten zur Link-Zeit

| Konsument | benötigt von |
|---|---|
| kernel_core (`main.cpp`) | sched_abi (`ModelStore::init/model_count`, `Initrd::find`, `proc::llm_service_poll`), rust_drivers (`ttai_local_init`) |
| kernel_core (`build_iso.py`) | sched_abi (`build_llm.build_objects`, `userspace/models/**`, `runtimes.lock`) |
| kernel_core (libttos) | sched_abi (Header `ai.h`, `syscall.h`) |
| sched_abi (Kernel) | kernel_core (`Pmm::hhdm_offset`, `as_map_phys`), rust_drivers (`ttai_*` A.6b, `Vfs::module_file`, `Vfs::stat/normalize`, `ttsb_cap_for_path`) |
| sched_abi (`llm.elf`) | kernel_core (`ttos_map_file`, `ttos_ai_serve_*`, libc), rust_drivers (libm `exp/pow/cos/sin`) |
| rust_drivers (`vfs.cpp`) | sched_abi (`ModelStore::*`) |
| rust_drivers (Rust) | sched_abi (Header `ai.h`, `caps.h`) |
| wm | shell_ui (`launcher_answer_*`), rust_drivers (`ttai_get_info`) |
| shell_ui | rust_drivers (`ttai_submit_ex/read/cancel/set_route/get_info`), kernel_core (`ttos_ai_*` für `selftest`), wm (`Wm::*`) |

---

## 13. Arbeitspakete M6b

### 13.0 Definition of Done (für alle Pakete)

1. Alle Symbole der Checkliste sind implementiert und signaturgleich mit den FROZEN-Headern.
2. Selbstprüfung (§2.5) für **jede** geänderte oder neue Datei grün, ohne Warnungen aus `-Wall -Wextra` in eigenem Code (Ausnahme: `upstream/run.c` mit den Flags aus §2.2).
3. Keine Datei außerhalb der eigenen Ownership verändert, außer den wörtlichen FROZEN-Änderungen aus §12.1. Keine weak-Symbole, keine Platzhalter.
4. Die eigenen Marker und Pflichtzeilen werden exakt so geloggt (§3.4, §5.13, §7.18, §8.12, §11.3, §11.4).
5. Kein Regress gegenüber M7a (§0.4.8). Regeln §0.4.11 eingehalten.
6. Abschlussbericht nach §0.4.7.

M5a–M7a sind abgeschlossen. Die dort genannten Symbole bestehen und behalten ihre Signaturen.

### 13.1 `kernel_core`: Boot-Modul, libttos, models.tar, Harness, Release, Referenz

1. **Zuerst:** `ttos.h` nach §10.10.
2. **libttos:** `ttos_map_file`, `ttos_ai_params_init`, `ttos_ai_submit/read/cancel/info`, `ttos_ai_serve_ready/take/emit/done` (Semantik §10.10).
3. **`main.cpp`:** `TTOS_BUILD … spec=8`, Modul `models.tar` suchen, Schritt 5b (`ModelStore::init`, ohne Modul `TTOS_MODELS_NONE`), Schritt 8c `ttai_local_init(available, stealth)`, Hauptschleife 4b `proc::llm_service_poll`.
4. **`boot/limine.conf`** nach §3.2. Test- und Release-Config-Erzeugung behalten beide `module_path`-Zeilen. Stealth-Testconfig ohne `aitest=1`.
5. **`build_iso.py`:** `--model`, Prüfung der vendorten Modelle, `build_models_tar` (§2.11), `boot/models.tar` in allen ISOs, `build_llm.build_objects` + Link `llm.elf` + `bin/llm.manifest`, `share/THIRD_PARTY.txt` in die Initrd, Release-Erweiterungen (§2.9: `models.tar`, `THIRD_PARTY.txt`, `SHA256SUMS`, `RELEASE.txt spec=8`), Harness: Timeouts, Stealth ohne COM2/KI-Attrappe, Referenzprüfung, Gast-LLM-Prüfung, Marker/Pflichtzeilen/Verbote §11.3, Smoke-Marker §11.7.
6. **`scripts/llm_ref.py`** nach §11.2.
7. **Eigene Prüfung:** C++-Syntaxprüfung `main.cpp` (dev und `-DTTOS_RELEASE=1`), libttos-Wrapper in `<TEMP>` übersetzen und mit einem Testprogramm linken, `python -m py_compile scripts/build_iso.py scripts/llm_ref.py`, `python scripts/llm_ref.py --check`, Host-Selbsttest der Python-Hilfen (Limine-Config mit zwei Modulen, Stealth-Tokens, `models.tar`-Erzeugung deterministisch: zweimal bauen → gleicher SHA-256, Header-Prüfung, `THIRD_PARTY.txt`-Inhalt) mit einem kleinen Skript in `<TEMP>`.

**Symbole:** `ttos_map_file`, `ttos_ai_params_init`, `ttos_ai_submit`, `ttos_ai_read`, `ttos_ai_cancel`, `ttos_ai_info`, `ttos_ai_serve_ready`, `ttos_ai_serve_take`, `ttos_ai_serve_emit`, `ttos_ai_serve_done`, Python-Funktionen `build_models_tar`, Referenz `llm_ref.generate`.

### 13.2 `sched_abi`: ABI-Header, ModelStore, Syscalls 45–47, AI_ASK-Routing, Dienst, Vendoring, Engine

1. **Zuerst:** `ai.h` wörtlich anlegen, `syscall.h`, `caps.h`, `initrd.hpp`, `proc.hpp` wörtlich nach §10.10.
2. **Vendoring** (einmal Internet, §0.4.10): `fetch_runtimes.py` nach §2.10 erweitern und mit `--only llama2c` und `--only models` ausführen. `runtimes.lock`-Zeilen, `upstream/VERSION`, `userspace/models/NOTICE.txt`.
3. **`initrd.cpp`:** `ModelStore` nach §5.13, Seitenrest-Nullung auch in `Initrd::init`.
4. **`sys_ai.cpp`:** `MAP_FILE` (§4.8), `AI_STREAM` (§4.9, Task-Felder `ai_stream_id/off`, E7-Neustart), `AI_SERVE` (§4.9). Dispatcher-Einträge 45–47, `static_assert(TTOS_SYS_COUNT == 48)`. **`AI_ASK`** in `sys_net.cpp` nach §4.6 (Route, Cap, `ttai_submit_ex`, `LIMIT`, Fehler).
5. **Proc:** Exit-Pfad ruft `ttai_proc_exited(pid)` nach `ttnet_proc_exited(pid)`. `llm_service.cpp` mit `llm_service_poll` nach §7.18.
6. **Engine:** `userspace/runtimes/llama2c/port/**` und `app.manifest` nach §7.18, `scripts/build_llm.py` nach §2.10 (Hash-Prüfung, Flags §2.2). Gepinnte Testwerte §11.8 in `llm_main.c`.
7. **Manifeste:** `python` und `qjs` um `ai` erweitern.
8. **Eigene Prüfung:** Header einzeln (C11 und C++), Kernel-C++-Syntaxprüfung (`sys_ai.cpp`, `sys_net.cpp`, `llm_service.cpp`, `initrd.cpp`, Proc-Dateien), `build_llm.build_objects` nach `<TEMP>` (Port ohne Warnungen), Testlink `llm.elf` in `<TEMP>`. Optional (§0.4.11): Host-Build der Port-Generierung gegen die Werte aus §11.8 in `%LOCALAPPDATA%\TTOS_1-0\hosttest\sched_abi`.

**Symbole:** Dispatcher 45/46/47, `ModelStore::init/ready/count/at/find/model_count`, `proc::llm_service_poll`, `main` in `llm.elf` (Modi CLI, `--selftest`, `--serve`, `--info`), `llm_sscanf`, Compat-`open/close/mmap/munmap`, `build_llm.build_objects`.

### 13.3 `rust_drivers`: kernel_rust.h, ai_bridge, Sandbox, sandbox.db, VFS

1. **Zuerst:** `kernel_rust.h` nach §8.13, `vfs.hpp` nach §10.10.
2. **`abi.rs`:** Spiegel von `ai.h` (Größenprüfungen), `TTOS_CAP_AI`, `ALL_DEFINED`, `AUTO_GRANT`.
3. **Sandbox:** Keyword `ai`, `ttsb_cap_describe(AI)`, Pfadregel `/models` (lesen → `AI`, schreiben → `FS_SYSTEM`), `sandbox.db` Byte 21 (Laden/Speichern/Dirty, §8.10).
4. **`ai_bridge`:** lokaler Slot, Routing, Info, Serve-Zustandsmaschine, `proc_exited`, alle A.6b-Funktionen nach §8.12. Kill-Switch nur Host. Wipe-Erweiterung (§8.11).
5. **`vfs.cpp`:** `/models` über `ModelStore` (§5.4 Nr. 21–24), `module_file`, `list("/")` ohne Doppel.
6. **`fs_selftest.cpp`:** Seed-Schritt 4b (§8.3 ff.).
7. **Eigene Prüfung:** `cargo check` (§2.5), Stack-Prüfung (§0.4.11), Host-Tests (Laden einer M7a-`sandbox.db` mit Byte 21 = 0, Rundlauf mit Route 1/2, Byte 21 = 3 → `IO`; Zustandsmaschine des lokalen Slots inkl. Abbruch, Engine-Tod in `STARTING`/`BUSY`, `TOOBIG`; Parameterprüfung), Syntaxprüfung `vfs.cpp`, `fs_selftest.cpp`.

**Symbole:** alle Funktionen aus §8.13 (A.6b), `Vfs::module_file`, geänderte `ttsb_cap_for_path`, `ttsb_db_load/serialize` (Byte 21).

### 13.4 `wm`: Spotlight-Antwortmodus, [AI]-Knopf

1. **Spotlight-Antwortmodus** nach §6.12 und Tasten nach §6.4 (Aufruf von `launcher_answer_*`, statischer 4-KiB-Puffer, Damage nur für das Antwortrechteck).
2. **`[AI]`-Knopf** nach §6.7 (`ttai_get_info`, höchstens 1/s).
3. **Eigene Prüfung:** C++-Syntaxprüfung von `kernel/gui/**` (benötigt `registry.hpp` von shell_ui, §0.4.9).

**Symbole:** keine neuen öffentlichen Symbole. Geändertes Verhalten von `Compositor::handle_key_event`, `tick_and_render` und des Spotlight-Overlays.

### 13.5 `shell_ui`: registry.hpp, Launcher, TT-AI, TT-Settings, TT-Term, TT-Monitor, Selftest

1. **Zuerst:** `registry.hpp` wörtlich nach §10.10.
2. **Launcher:** `launcher_answer_start/poll/status/cancel/to_ai`, Untertitel `ASSISTANT` (§7.19, §7.2).
3. **TT-AI** nach §7.19 (Route, Statuszeile, Badge, Streaming, Übergabe).
4. **TT-Settings** Bereich `KI`, System-Zeile `Spec Rev 8`, Ueber (§7.16).
5. **TT-Term** Befehle `ai …` (§7.3), **TT-Monitor** KI-Zeile (§7.2).
6. **Selftest:** Prüfungen 38–40 nach §11.4, `persist=2`-Logik, Manifest um `ai` erweitern. Prüfungen 1–37 unverändert.
7. **Share:** `README.txt` nach §7.4.
8. **Eigene Prüfung:** C++-Syntaxprüfung der Apps, `selftest` kompilieren und gegen libttos linken (benötigt die Wrapper von kernel_core, §0.4.9).

**Symbole:** `launcher_answer_start`, `launcher_answer_poll`, `launcher_answer_status`, `launcher_answer_cancel`, `launcher_answer_to_ai`, `main` in `selftest`, geänderte `App`-Methoden von TT-AI, TT-Settings, TT-Term, TT-Monitor.

### 13.6 Integrationsreihenfolge

Alle Pakete laufen parallel. Innerhalb der Welle gilt: sched_abi legt **zuerst** `ai.h` an und ändert `syscall.h`, `caps.h`, `initrd.hpp`, `proc.hpp`. rust_drivers **zuerst** `kernel_rust.h`, `vfs.hpp` (braucht `ai.h`, notfalls am Ende erneut prüfen). shell_ui **zuerst** `registry.hpp`. kernel_core **zuerst** `ttos.h`. Nach der Welle gilt §11.1. Bei Fehlern startet eine **Reparaturwelle** nur mit den betroffenen Ownern und dem Build- bzw. Serial-Log.

### 13.7 Folge-Meilensteine (Vorschau, **nicht** eingefroren, in M6b nicht implementieren)

| Meilenstein | Inhalt | Geplante Schnittstellen |
|---|---|---|
| **M7b Ring-3-Plattform** | wie Rev 7 §13.7 (Built-in-Apps nach Ring 3, `TTOS_CAP_NET_RAW`, Promise-JS-Sockets, UTF-8-Tastatureingabe, Tresor-Passwort im Popup, TT-UI-Erweiterungen) | wie Rev 7 §13.7, aber **Syscalls ab 48** (`NET_POLL`, `NET_CAP_*`, `NET_SCAN_*`, `NET_FW_*`, `SB_DB_*`, `POWER`) und **`TTOS_CAP_NET_RAW` = Bit 11**. TT-AI in Ring 3 nutzt `AI_STREAM` (Nr. 46). |
| **M6c TT-AI Ausbau** (optional) | `AI_STREAM` in Python/JS (`ttos.ai_stream(...)` als Generator bzw. Promise), Modellwahl in TT-Settings, quantisierte Modelle (int8, `runq.c`-Port), kleines Chat-Modell | `qjs_port.h`-Event-Quelle für Streams (mit M7b), `ttos_ai_params_t.model` in der GUI |

---

## 14. Änderungen & Klarstellungen gegenüber Headern und Docs

| ID | Betrifft | Festlegung |
|---|---|---|
| A1–A79 | wie Rev 3–7 | gelten weiter (Archive Rev 5 §14, Rev 6 §14, Rev 7 §14) |
| A80 | Rev 6/7 §13.7 (M6b als Vorschau) | umgesetzt in dieser Revision (§0.2) |
| A81 | `caps.h` Bit 10 „reserviert NET_RAW“ | Bit 10 = `TTOS_CAP_AI`, `NET_RAW` rückt auf Bit 11 (M7b), `ALL_DEFINED` 0x7FF |
| A82 | Rev 7 §9.1 „AUTO_GRANT bleibt CONSOLE\|GUI\|SYSINFO“ | AUTO = `CONSOLE\|GUI\|SYSINFO\|AI` |
| A83 | Rev 5 §9.3, `sandbox` (`/models` → `FS_SYSTEM`) | `/models` lesen → `AI`, schreiben → `FS_SYSTEM`. Das TTFS-Verzeichnis `/models` ist verdeckt (§5.4 Nr. 21). |
| A84 | `syscall.h` (`TTOS_SYS_COUNT` 45, „≥ 45 ab M7b“) | 45 `MAP_FILE`, 46 `AI_STREAM`, 47 `AI_SERVE`, COUNT 48, M7b ab 48 |
| A85 | Rev 6 §4.4/§4.6 (`AI_ASK` braucht `NET`, Kill-Switch → `NETDOWN`) | Cap und Fehler hängen von der Route ab (§4.6). Kill-Switch wirkt nur auf die Host-Route. |
| A86 | Rev 6 §7.15.3 (eine Anfrage gleichzeitig) | eine Anfrage **pro Route** |
| A87 | Rev 6 §7.15.5 (Spotlight übergibt nur an TT-AI) | Antwort direkt in der Leiste (§6.12), Übergabe mit Ctrl+Enter |
| A88 | Rev 7 §11.2/§11.3 (Stealth-Lauf mit COM2-Attrappe, `aitest=1`, Prüfung 33 ok) | Stealth-Lauf ohne COM2 und ohne `aitest=1`, Prüfung 33 `skip`, lokale Route geprüft |
| A89 | Rev 7 §8.10 (Bytes 21–31 Nullen) | Byte 21 = `ai_route`, Version bleibt 1 |
| A90 | Rev 7 §11.7 („16 MiB wie die anderen Images“) | Test-Images haben 1 MiB (`Ata::BLOCK_COUNT` 256 × 4 KiB), CR kernel_core M7a Nr. 11 |
| A91 | Rev 7 §5.12 Shutdown-Schritt 5 `Sbdb::flush()` | `Sbdb::flush_if_dirty(~0ULL)` (CR kernel_core M7a Nr. 4) |
| A92 | `vfs.hpp` `VfsStat.in_initrd` | gilt für alle Boot-Modul-Einträge (Initrd und `models.tar`) |
| A93 | `initrd.hpp` (ein Modul) | zusätzlich `ModelStore` für `models.tar` |
| A94 | Rev 7 §0.2 („lokales LLM nicht Teil von M7“) | M6b zwischen M7a und M7b |
| A95 | `TTOS_FILE_MAX` (48 KiB) | bleibt für `OPEN`/`READ` und TTFS. Große Boot-Modul-Dateien nur über `MAP_FILE` |
| A96 | Rev 6 §7.15.4 (TT-AI-Ablauf, ASCII-Umschreibung) | §7.19 (Route, Streaming). UTF-8-Anzeige bleibt wie Rev 7 §7.2. |
| A97 | `docs/GUI_AND_APPS.md`, `PLAN.md` („llama2.c/GGUF“) | nur das llama2.c-Checkpoint-Format v0, kein GGUF |
| A98 | Rev 7 §0.4.10 (kein Internet) | einmalige Ausnahme für sched_abi (gepinnte Downloads, §2.10) |
| A99 | Rev 7 §11.2 (Timeouts 330 s / 150 s) | 420 s / 200 s |
| A100 | Rev 7 §7.16 (Seitenleiste) | neuer Bereich `KI` vor `System` |
| A101 | `cr_kernel_core.md` M7a Nr. 1–16, `cr_sched_abi.md` M7a Nr. 1–9 | gelten als normative Klarstellungen von Rev 7 |
| A102 | `PLAN.md` „lokales Mini-LLM im RAM (für den Stealth-Modus)“ | umgesetzt: Modell als RAM-Modul, Stealth-Standard lokal |
| A103 | `userspace/runtimes/runtimes.lock` (nur Runtimes und `crate:`) | zusätzlich `file:`, `model:`, `model-opt:`-Zeilen (gleiches 3-Feld-Format, §2.10) |