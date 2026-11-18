Ich habe den Projektstand geprüft. Die Spezifikation in `.agents/state/architecture_spec.md` konnte ich nicht aktualisieren, weil die Schreibberechtigung verweigert wurde, wie schon beim letzten Lauf.

**Wichtigster Befund: Vom letzten Pipeline-Lauf ist kein Code angekommen.** `kernel/include/ttos/abi/` existiert nicht, und `kernel/proc/`, `sandbox/`, `net_sec/` und `userspace/` sind leer. Keiner der Worker hat seine Aufgabe bekommen. Laut Logs fragen alle zurück: „Welche Aufgabe soll ich übernehmen?“

Diese Blocker kommen vor allen Kernel-Themen:

| ID | Prio | Ursache | Lösung |
|---|---|---|---|
| B1 | P0 | `subprocess.run(..., shell=True)` (`agent_pipeline.py:25`) schickt die Prompts unter Windows durch `cmd.exe`. Das schneidet mehrzeilige Prompts nach der ersten Zeile ab, die Worker sehen also nur die erste Zeile des Templates. | `shell=False`, das Programm per `shutil.which("claude")` bzw. `which("agy")` suchen und den Prompt über stdin übergeben. |
| B2 | P0 | WSL ist nicht installiert (`build_errors.log`, UTF-16). Deshalb schlägt jeder Durchlauf fehl, egal wie der Code aussieht. | `wsl --install` und die Toolchain einrichten. Außerdem eine Vorabprüfung, damit die Pipeline gleich abbricht statt fünfmal sinnlos zu wiederholen. |
| B3 | P0 | Die Worker-Namen passen nicht zusammen. `WORKERS` und `orchestrator.md` nutzen `kernel_core`/`sched_abi`, `tasks.json` und die Spezifikation (§11) nutzen `boot_mm`/`sched_ipc`. `if w_id in WORKERS` verwirft solche Aufgaben ohne Meldung. | Überall die Namen `boot_mm`, `sched_ipc`, `rust_drivers`, `wm`, `shell_ui` verwenden. Unbekannte Namen sollen einen Fehler auslösen. |
| B4 | P0 | `worker_template.md` verweist auf das leere `include/`, und die Arbeitsbereiche in `WORKERS` überschneiden sich. | Auf `kernel/include/ttos/abi/` umstellen und die Bereiche aus §11 übernehmen. |
| B5 | P0 | Die Pipeline baut nur `ttos.elf`, testet das alte ISO und prüft nicht auf `TTOS_BOOT_OK`. | `wsl make iso` bauen und nach §10 testen. |
| B6 | P1 | Die Anweisungen an den Architekten widersprechen sich: „Datei aktualisieren“ gegen „als Markdown ausgeben“. Deshalb ist meine Chat-Einleitung in der Spezifikation gelandet. | Ich schreibe die Datei selbst, meine normale Ausgabe geht nur ins Log. |
| B7 | P1 | Das Fehlerlog aus WSL ist UTF-16, der Orchestrator liest es als Datenmüll. | `WSL_UTF8=1` setzen. |
| B8 | P1 | Alle Worker laufen gleichzeitig, obwohl M0 (die ABI-Header) die Voraussetzung für alle ist. | Erst M0 in Welle 1 grün bauen, danach M1 und folgende parallel. |

Der Vertrag in §1–13 (Syscall-ABI, FFI zu Rust, Fenster-System, Zuständigkeiten pro Datei) gilt weiterhin unverändert. Neu ist nur dieser Abschnitt „§0.0 Pipeline-Blocker“, der vor dem bestehenden Text stehen soll. Er ersetzt dort auch die alte Einleitung „Ich konnte die Datei nicht anlegen …“.

**Nächste Schritte, du entscheidest:**
1. Gib mir Schreibrechte für `.agents/state/`, dann trage ich §0.0 in die Spezifikation ein.
2. Soll ich B1, B3, B4, B5 und B7 direkt in `agent_pipeline.py`, `orchestrator.md` und `worker_template.md` beheben? Das ist Code außerhalb meiner Rolle als Architekt, deshalb frage ich vorher.
3. B2 musst du selbst erledigen: WSL installieren (`wsl --install`, braucht Adminrechte und einen Neustart). Alternativ legen wir fest, auf welchem anderen System gebaut wird.