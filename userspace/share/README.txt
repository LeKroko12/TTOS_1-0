========================================================================
TTOS 1.0 - Trusted Tiny Operating System (Meilenstein M5b)
========================================================================

Willkommen auf TTOS 1.0!

1. Desktop-Kuerzel
------------------
  Alt+Space     Spotlight-Schnellsuche oeffnen/schliessen
  Alt+Tab       Zum naechsten Fenster wechseln
  Alt+F4        Fokussiertes Fenster schliessen
  Ctrl+Alt+T    TT-Term oeffnen
  F2            Hell-/Dunkel-Design wechseln

2. Verzeichnisstruktur
----------------------
  /bin          Ring-3-Programme (*.elf) und Manifeste (Initrd, RO)
  /share        Dokumentation und Beispielskripte (Initrd, RO)
  /home         Benutzerverzeichnis (TTFS, ChaCha20-Poly1305)
  /home/vault   Gesicherter Tresor (benoetigt VAULT-Capability)
  /tmp          Temporaerer Speicherbereich in TTFS

3. Ring-3-Programme in /bin
---------------------------
  hello         Begruessung, PID und Argumente
  sysinfo       Systeminformationen und Prozessliste
  spin          Endlosschleife zum Test der Praeemption (Ctrl+C stoppt)
  crash         Schutztest: Null-Pointer-Schreibzugriff (Exit -11)
  writer        Schreibt nach /home/documents/log.txt (Popup-Demo)
  paint         Grafisches 480x320-Zeichenfenster (Klick malt, C leert)
  python        MicroPython 1.24.1 Runtime (REPL oder Skript)
  uidemo        TT-UI Widget-Demonstration
  mathtest      Referenztest fuer libm
  fpustress     FPU/SSE-Isolationstest
  selftest      Automatisierter Systemtest

4. Shell- & Python-Demos ausprobieren
-------------------------------------
  In TT-Term ausfuehren:
    run /share/examples/hello.ttsh
    python                          (interaktive Python-REPL, Ctrl+D beendet)
    python /share/python/examples/hallo.py
    python /share/python/examples/ui_hello.py
    python /share/python/examples/rechner.py
    python /share/python/examples/uhr.py
  Oder eine .py-Datei in TT-Code oeffnen und [ > Run ] druecken.
  Eigene Module koennen in /home/lib abgelegt werden (/share/python/lib
  enthaelt vorinstallierte Hilfsmodule wie mathutil).
