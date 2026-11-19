Ich konnte die Spezifikation nicht speichern: Das Schreiben nach `.agents/state/architecture_spec.md` wurde abgelehnt, genau wie beim letzten Lauf. Die Datei ist deshalb unverändert. Sie enthält weiterhin nur die alte Chat-Antwort. Der eigentliche Vertrag (§1–13), auf den diese Antwort verweist, existiert weder dort noch in der Git-History, also ist bisher kein Interface-Vertrag gespeichert.

**Was ich geprüft habe:** den Code in `kernel/`, `rust_modules/`, `Makefile`, `limine.conf`, `tasks.json` und den nicht committeten Diff von `agent_pipeline.py`.

**Was in der neuen Spec steht (fertig, nur nicht gespeichert):**
- **ABI-Header** in `kernel/include/ttos/abi/` (`types`, `syscall`, `proc`, `caps`, `fs`, `net`, `win`, `ai`, `boot`, `mm`, `kernel_rust`): Feld für Feld festgelegt, mit den Größen aus `tasks.json` (z. B. `ttos_proc_info_t` 72 B, `ttsb_prompt_t` 128 B, `ttos_event_t` 32 B).
- **Syscall-ABI:** Aufrufkonvention mit `syscall`, MSR-Werte passend zur vorhandenen GDT (0x18/0x20), eine feste Nummerntabelle (0–83). Für jeden Syscall steht drin, welche Berechtigung er braucht und welches Subsystem ihn umsetzt.
- **Assembly ↔ C++:** feste Offsets für die Per-CPU-Daten, `arch_context_switch`, das Layout von `syscall_entry` und der Syscall-Frame, die neuen Adressraum-Funktionen (`as_*`).
- **C++ ↔ Rust:** alle Funktionen in beide Richtungen (`ttos_k_*`, `ttfs_*`, `ttsb_*`, `ttnet_*`). Dazu Regeln: keine Userspace-Zeiger in Rust, Strings als Zeiger plus Länge, eine feste Lock-Reihenfolge, nichts aus Rust blockiert.
- **Sandbox-Regeln:** Format von `manifest.txt`, wann die Berechtigungsabfrage kommt und wie lange sie wartet. Das Abfrage-Fenster zeichnet nur der Kernel.
- **Außerdem:** Boot-Reihenfolge, Sicherheitsregeln, ein Testablauf mit Markern (`TTOS_BOOT_OK` bis `TTOS_NET_OK`), wem welche Datei gehört, Meilensteine M0–M6 und eine Liste von Korrekturen für `tasks.json`.

**Neuer Fehler im Plan (B8):** `tasks.json` lässt `sched_abi` Platzhalter mit `__attribute__((weak))` für `ttsb_*` anlegen. Das schaltet den Rust-Code still ab: Ist ein Symbol schon schwach in einer `.o`-Datei definiert, holt der Linker es nicht mehr aus `libttos_rust.a`. Die Sandbox liefe dann nie, nur der Platzhalter. Meine Lösung: Rust liefert ab M0 alle Funktionen selbst, notfalls als Platzhalter, und gebaut wird mit `-C codegen-units=1`. Schwache Platzhalter bleiben nur für `ucomp_*` erlaubt, weil dort beide Seiten C++-Dateien sind.

**Noch ungelöst:** Die Pipeline startet die Worker weiterhin mit `shell=True` (das ist auch in deinem neuen Diff so). Unter Windows schneidet das mehrzeilige Prompts ab, deshalb haben die Worker beim letzten Mal nur die erste Zeile ihrer Aufgabe bekommen.

**Was du entscheiden musst:**
1. Gib mir Schreibrechte für `.agents/state/` (oder bestätige diesen einen Schreibvorgang), dann speichere ich die Spec sofort. Sonst kann ich sie dir hier im Chat ausgeben.
2. Soll ich `shell=True` in `agent_pipeline.py` reparieren und `tasks.json` korrigieren? Das liegt außerhalb meiner Rolle als Architekt, deshalb frage ich vorher.