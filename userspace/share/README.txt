========================================================================
TTOS 1.0 - Trusted Tiny Operating System (Meilenstein M6)
========================================================================

Willkommen auf TTOS 1.0!

1. Desktop-Kuerzel
------------------
  Alt+Space     Spotlight-Schnellsuche oeffnen/schliessen ('?' fuer TT-AI)
  Alt+Tab       Zum naechsten Fenster wechseln
  Alt+F4        Fokussiertes Fenster schliessen
  Ctrl+Alt+T    TT-Term oeffnen
  Ctrl+Alt+K    Network-Kill-Switch sofort einschalten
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
  python        MicroPython 1.24.1 Runtime (REPL oder Skript, mit json/re/io/socket)
  qjs           QuickJS 2025-04-26 JavaScript/TypeScript Runtime (mit socket)
  uidemo        TT-UI Widget-Demonstration
  mathtest      Referenztest fuer libm
  fpustress     FPU/SSE-Isolationstest
  nettest       Netzwerk- und KI-Bridge-Selbsttest
  selftest      Automatisierter Systemtest

4. Shell-, Python- & JS/TS-Demos ausprobieren
---------------------------------------------
  In TT-Term ausfuehren:
    run /share/examples/hello.ttsh
    net
    ping 10.0.2.2
    python                          (interaktive Python-REPL, Ctrl+D beendet)
    python /share/python/examples/hallo.py
    python /share/python/examples/ui_hello.py
    python /share/python/examples/rechner.py
    python /share/python/examples/uhr.py
    python /share/python/examples/json_demo.py
    python /share/python/examples/portscan.py 10.0.2.2 1-100
    python /share/python/examples/http_get.py 10.0.2.2 80 /
    python /share/python/examples/tcp_server.py
    python /share/python/examples/ai_frage.py Was ist ein Port?
    qjs                             (interaktive JS-REPL, Ctrl+D beendet)
    qjs /share/js/examples/hallo.js
    qjs /share/js/examples/ui_hello.js
    qjs /share/js/examples/ui_hello.ts
    qjs /share/js/examples/rechner.ts
    qjs /share/js/examples/uhr.js
    qjs /share/js/examples/async_demo.js
    qjs /share/js/examples/portscan.js 10.0.2.2 1-100
    qjs /share/js/examples/ai_frage.js Was ist ein Port?
  Oder eine .py-, .js- oder .ts-Datei in TT-Code oeffnen und [ > Run ] druecken.
  Eigene Module koennen in /home/lib abgelegt werden (/share/python/lib
  bzw. /share/js/lib enthalten vorinstallierte Hilfsmodule).

5. TypeScript-Subset & Grenzen
------------------------------
  TypeScript (.ts) laeuft direkt ohne Compiler ueber einen positionstreuen
  Typ-Stripper (Zeilen- und Spaltennummern in Fehlermeldungen bleiben exakt
  erhalten). Es findet keine statische Typpruefung statt.
  Folgende Konstrukte werden bewusst nicht unterstuetzt (Exit-Code 4):
    - enum und const enum (ausser innerhalb von declare)
    - namespace X {...} und module X {...} (ausser innerhalb von declare)
    - Parameter-Properties (z.B. constructor(private x: number))
    - Decorators (@decorator)
    - Angle-Bracket-Typ-Assertions (<T>expr; bitte 'as' verwenden)
    - import x = ... / export = ... / export as namespace ...
    - JSX/TSX (<div> in Ausdrucksposition)

6. C-stdio (fopen) Snapshot-Semantik
------------------------------------
  Datei-Streams (FILE*) in libttos lesen beim fopen den gesamten Dateiinhalt
  (max. 48 KiB) in einen Prozesspuffer; der Kernel-FD wird sofort wieder
  geschlossen. Schreibende Streams schreiben den kompletten Puffer bei fflush
  oder fclose zurueck. Aenderungen anderer Prozesse zwischen fopen und fflush
  werden dabei ueberschrieben.

7. Netzwerk, Firewall & Security-Suite (M6)
-------------------------------------------
  - Netzwerkkarte: Intel E1000 mit TCP/IP-Stack smoltcp 0.12.0 (DHCP, IPv4,
    TCP, UDP, ICMP, DNS).
  - Berechtigungen: Ring-3-Programme benoetigen die Capability 'net' (Popup
    beim ersten Zugriff). Ausnahme: net_info, net_conns (sysinfo) und close.
  - Firewall: Eingehend gilt Default-Deny (alles blockiert ausser Antworten
    auf eigene Verbindungen und explizite ALLOW-Regeln in TT-Sec). Ausgehend
    koennen Apps in TT-Sec blockiert werden.
  - Kill-Switch: Ueber Top-Bar-Menue, TT-Sec, TT-Settings oder Ctrl+Alt+K
    aktivierbar. Kappt sofort allen Netzverkehr und die KI-Bridge. Ring 3
    kann den Kill-Switch nur einschalten, nie ausschalten.
  - Python & JS: Modul 'socket' in Python (CPython-Teilmenge) und synchrones
    ES-Modul 'socket' in QuickJS.
  - TT-Sec: Sandbox, Verbindungen, Firewall, Port-Scanner, Packet-Sniffer,
    Hex-Editor und Crypto (SHA-256, BLAKE3, ChaCha20).
  - Selbsttest: /bin/nettest.elf <up|ping|tcp <p>|udp <p>|inbound|ai|kill>.
  - Hinweis: Nur eigene oder freigegebene Netze scannen.

8. TT-AI Host-Bridge (COM2)
---------------------------
  TT-AI kommuniziert ueber COM2 (Protokoll 1) mit einer Host-Bridge:
    python scripts/ai_bridge.py        (auf dem Host starten; --echo fuer Test
                                        oder --ollama http://127.0.0.1:11434)
  Lokale Systemregeln (z.B. 'scanne', 'netz aus', 'ping', 'oeffne') laufen
  immer direkt auf TTOS, ohne den Rechner zu verlassen. Im Spotlight-Launcher
  leitet das Praefix '?' direkt an TT-AI weiter.

9. Lizenzen der eingebetteten Runtimes & Bibliotheken
-----------------------------------------------------
  - smoltcp (0.12.0): 0-Clause BSD / Apache-2.0 / MIT.
  - QuickJS (2025-04-26) von Fabrice Bellard und Charlie Gordon: MIT-Lizenz.
  - MicroPython (1.24.1): MIT-Lizenz.
  - libm-Mathematikfunktionen (Teile portiert aus musl): MIT-Lizenz.
