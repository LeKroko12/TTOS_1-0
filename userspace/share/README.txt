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
  /models       KI-Modelle aus models.tar (Boot-Modul, RO)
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
  llm           Lokale Mini-LLM-Engine (llama2.c, Ring 3)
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
    python /share/python/examples/clip.py Hallo Ablage
    qjs                             (interaktive JS-REPL, Ctrl+D beendet)
    qjs /share/js/examples/hallo.js
    qjs /share/js/examples/ui_hello.js
    qjs /share/js/examples/ui_hello.ts
    qjs /share/js/examples/rechner.ts
    qjs /share/js/examples/uhr.js
    qjs /share/js/examples/async_demo.js
    qjs /share/js/examples/portscan.js 10.0.2.2 1-100
    qjs /share/js/examples/ai_frage.js Was ist ein Port?
    qjs /share/js/examples/clip.js Hallo Ablage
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

9. Herunterfahren & Zero-Trace
------------------------------
  TTOS laesst sich ueber das [TT]-Systemmenue, TT-Settings > System,
  Spotlight ('Herunterfahren' / 'Neustart'), TT-Term ('shutdown' / 'reboot')
  oder den ACPI-Power-Button sauber herunterfahren bzw. neu starten.
  Vor dem Ausschalten werden alle Benutzerprozesse beendet, Schluessel,
  Puffer, Zwischenablage, RAM-Disk, freier Heap, freie Speicherseiten
  und der Bildschirm genullt (Zero-Trace).

10. Dauerhafte Rechte (Immer erlauben, TT-Settings > Sicherheit)
----------------------------------------------------------------
  Im Berechtigungs-Popup steht fuer speicherbare Rechte der Knopf
  [ Immer erlauben ] bereit. Entscheidungen werden in /system/sandbox.db
  an Programmpfad und SHA-256 der ELF-Datei gebunden (erst nach
  Entsperren von TTFS aktiv). Verwaltung und Loeschen erfolgen in
  TT-Settings > Sicherheit; dauerhafte Firewall-Regeln werden in TT-Sec
  mit der Option 'dauerhaft' angelegt.

11. Tresor
----------
  /home/vault besitzt ein eigenes Tresor-Passwort (Einrichten, Entsperren,
  Sperren und Passwortwechsel in TT-Files oder TT-Settings > TTFS & Tresor).
  Dateien im Tresor werden zusaetzlich mit ChaCha20-Poly1305 versiegelt.
  Nach 10 Minuten ohne Zugriff sperrt sich der Tresor automatisch.
  Ein vergessenes Tresor-Passwort kann nicht wiederhergestellt werden.

12. Zwischenablage
------------------
  Die Zwischenablage speichert bis zu 16 KiB UTF-8-Text (keine
  Passwortfelder). In TT-Code und Eingabefeldern gelten Ctrl+C/X/V,
  in TT-Term Ctrl+Shift+C/V sowie der Befehl 'clip [text|-c]'.
  Programme im fokussierten Fenster duerfen ohne Popup zugreifen;
  Hintergrundprogramme benoetigen die Capability 'clipboard'.

13. Statische IP & VirtIO-Net
-----------------------------
  Neben Intel E1000 wird VirtIO-Net (Legacy) unterstuetzt (Boot-Option
  nic=e1000|virtio). Statische IPv4-Konfiguration ist ueber die
  Kernel-Cmdline (ip=a.b.c.d/p[,gw[,dns]]), TT-Settings > Netzwerk
  und TT-Term ('netcfg') moeglich und optional dauerhaft speicherbar.

14. Release-ISO
---------------
  Release-ISOs (TTOS_RELEASE=1) ignorieren alle Test-Tokens, schalten
  den Limine-Editor ab und enthalten keine Testprogramme (selftest,
  nettest sowie Testskripte unter /share entfallen).

15. Lizenzen der eingebetteten Runtimes & Bibliotheken
------------------------------------------------------
  - smoltcp (0.12.0): 0-Clause BSD / Apache-2.0 / MIT.
  - QuickJS (2025-04-26) von Fabrice Bellard und Charlie Gordon: MIT-Lizenz.
  - MicroPython (1.24.1): MIT-Lizenz.
  - libm-Mathematikfunktionen (Teile portiert aus musl): MIT-Lizenz.
  - llama2.c (Commit 350e04f) und TinyStories-Modelle: siehe Abschnitt 20
    und /share/THIRD_PARTY.txt.

16. TT-AI lokal (Mini-LLM, offline)
----------------------------------
  TTOS enthaelt eine lokale Ring-3-Inferenz-Engine (/bin/llm.elf, Port von
  llama2.c). Sie laeuft vollstaendig im RAM ohne Netz- oder COM2-Zugriff
  (auch im Stealth-Modus) und wird bei Bedarf automatisch gestartet.
  Antworten erscheinen Token fuer Token in TT-AI sowie direkt im
  Spotlight-Launcher (Alt+Space, '?' oder Eintrag 'TT-AI fragen'; Esc
  bricht ab, Ctrl+Enter uebergibt an TT-AI).
  Hinweis: Das Standardmodell (stories260K) setzt englische
  Kindergeschichten fort und ist kein Chat-Modell. Es versteht keine
  Fragen und keine deutschen Texte.

17. KI-Route (TT-Settings > KI, TT-Term: ai route)
--------------------------------------------------
  Zwischen lokaler Engine und Host-Bridge (COM2) kann umgeschaltet werden:
    - TT-Settings > KI: Auswahl 'Lokal (offline, im RAM)' oder
      'Host-Bridge (COM2)', optional dauerhaft in /system/sandbox.db.
    - TT-Term: 'ai' (Status), 'ai <text>' (Anfrage streamen, Ctrl+C
      bricht ab), 'ai stop', 'ai route', 'ai route local|host [--save]'.
  Im Stealth-Modus und ohne COM2 ist 'Lokal' der Standard. Die lokale
  Route ist unabhaengig vom Netzwerk-Kill-Switch.

18. llm im Terminal (Beispiel: llm Once upon a time)
----------------------------------------------------
  /bin/llm.elf laesst sich direkt als CLI-Programm ausfuehren:
    llm Once upon a time
    llm -n 120 -t 0.8 -p 0.9 -s 1 Once upon a time
    llm --info        (listet verfuegbare Modelle unter /models)
    llm --selftest    (deterministischer Referenztest)
  Optionen: -m <modell>, -n <max_tokens>, -t <temperatur>, -p <top_p>,
  -s <seed>.

19. Modelle unter /models
-------------------------
  /models wird aus dem zweiten Boot-Modul (models.tar) nur lesend
  bereitgestellt und ueber MAP_FILE ohne Kopie in den Adressraum
  abgebildet (Capability 'ai', bei Deklaration automatisch erteilt).
  Standardmodell ist stories260K (/models/default). Weitere Modelle
  (z. B. stories15M) koennen beim ISO-Build ueber '--model' aufgenommen
  werden.

20. Lizenzen (siehe /share/THIRD_PARTY.txt)
-------------------------------------------
  Alle vollstaendigen Lizenztexte, Herkunftsangaben und Pruefsummen der
  mitgelieferten Drittanbieter-Software und Modelle liegen unter
  /share/THIRD_PARTY.txt (u. a. llama2.c 350e04f unter MIT, TinyStories
  stories260K unter MIT sowie Trainingsdaten TinyStories unter
  CDLA-Sharing-1.0).

21. TT-Monitor und TT-Files als eigene Programme
------------------------------------------------
  TT-Monitor (/bin/tt_monitor.elf) und TT-Files (/bin/tt_files.elf)
  laufen als isolierte Ring-3-Programme auf Basis von TT-UI (mit
  Tabs, sortierbaren Tabellen, Kontextmenues, Mausrad und
  groessenveraenderlichen Fenstern). Dock, Spotlight, TT-Term ('open',
  'files', 'monitor') und Wm::open_path starten sie als Einzelinstanz.
  /system bleibt fuer Ring 3 gesperrt und wird nur ueber TT-Settings
  verwaltet.

22. Tresor-Passwort im Popup
----------------------------
  Greift ein Ring-3-Programm (z. B. TT-Files) auf /home/vault zu oder
  ruft FS_CTL VAULT_UNLOCK/SETUP auf, oeffnet der Kernel ein eigenes
  Passwort-Popup. Das Passwort wird ausschliesslich im Kernel geprueft
  und beruehrt niemals Ring-3-Speicher.

23. Tastatur: Umlaute, ss, Euro (AltGr+E)
-----------------------------------------
  Das deutsche QWERTZ-Layout liefert neben ASCII auch Umlaute
  (ae/oe/ue/Ae/Oe/Ue), ss, Paragraph, Grad, Hoch-2/3, Mikro und Euro
  (AltGr+E) als Unicode-Codepoints bzw. UTF-8 (ohne tote Tasten).
  Kernel-Widgets, TT-Term (inkl. stdin), TT-UI, Python und QuickJS
  verarbeiten die Zeichen direkt als UTF-8.

24. Popups per Tastatur (Esc, Alt+E, Alt+I)
-------------------------------------------
  Berechtigungs-Popups lassen sich gezielt per Tastatur bedienen:
    Esc     Ablehnen
    Alt+E   Einmal erlauben
    Alt+I   Immer erlauben (falls speicherbar)
  Enter bleibt in Sandbox-Popups wirkungslos, um versehentliche
  Freigaben beim Tippen zu verhindern.

25. Neue Rechte net_raw und sys_admin
-------------------------------------
  - net_raw (dauerhaft speicherbar): erlaubt Ring-3-Programmen
    Packet-Capture und Netz-Scanner (mit Prozessbesitz; Konflikte
    mit TT-Sec werden ueber 'Belegt von <app> (PID <n>)' angezeigt).
  - sys_admin (nie speicherbar, pro Prozess bestaetigen): erlaubt
    Firewall-Aenderungen, sandbox.db-Verwaltung, Herunterfahren,
    fremde Prozesse beenden und fremde Fenster schliessen.

26. JS: socket.connect_async / recv_async
-----------------------------------------
  Das QuickJS-Modul 'socket' bietet Promise-basierte Methoden
  (connect_async, recv_async, recv_text_async, send_async,
  accept_async, recv_from_async). Die Hauptschleife wartet gemeinsam
  ueber NET_POLL auf Sockets, TT-UI-Fenster und Timer.
  Beispiel: qjs /share/js/examples/async_echo.js 10.0.2.2 <port>

27. TT-Code, TT-AI, TT-Settings als eigene Programme
----------------------------------------------------
  TT-Code (/bin/tt_code.elf), TT-AI (/bin/tt_ai.elf) und TT-Settings
  (/bin/tt_settings.elf) laufen wie TT-Monitor und TT-Files als
  isolierte Ring-3-Programme auf Basis von TT-UI. Dock, Spotlight und
  Uebergaben starten sie jeweils als Einzelinstanz.

28. TT-Code: Tastenkuerzel (Ctrl+S, Ctrl+O, F5 = Run)
-----------------------------------------------------
  Der Editor in TT-Code unterstuetzt Zeilennummern, Syntax-Hervorhebung
  (Python, JS/TS, C/C++, Rust, TTSH), Auswahl und Zwischenablage:
    Ctrl+N       Neues Dokument
    Ctrl+O       Datei oeffnen (Dialog)
    Ctrl+S       Speichern
    F5 / Ctrl+R  Ausfuehren (.py/.js/.ts/.elf sofort in TT-Term,
                 .ttsh als vorbereitete Zeile in TT-Term)

29. TT-UI in Python/JS: Listen, Tabs, Menues, Dialoge, Editor
-------------------------------------------------------------
  Sowohl MicroPython (python) als auch QuickJS (qjs) stellen in 'tt_ui'
  vergroesserbare Fenster (resizable), Anker, Listen/Tabellen, Tabs,
  Scrollbereiche, Menues, Datei-/Bestaetigungs-/Eingabedialoge sowie
  den mehrzeiligen Editor bereit. In QuickJS bedient Window.run()
  zusaetzlich Promise-Sockets.
  Beispiele:
    python /share/python/examples/ui_liste.py
    qjs /share/js/examples/ui_liste.js

30. Uebergaben zwischen Apps (TT-Term-Zeile wird nicht automatisch gestartet)
-----------------------------------------------------------------------------
  Apps koennen Auftraege ueber den Desktop uebergeben (z. B. Spotlight ->
  TT-AI, TT-AI -> TT-Sec/TT-Term/TT-Settings, TT-Sec -> TT-Settings).
  Auftraege an TT-Term (auch .ttsh-Dateien aus Ring-3-Apps) fuellen
  ausschliesslich die Eingabezeile und werden erst nach Enter gestartet;
  Auftraege an TT-Sec fuellen nur das Scanner-Formular.

31. Passwoerter aendern nur im System-Popup
-------------------------------------------
  Das Aendern des TTFS- oder Tresor-Passworts (z. B. aus TT-Settings)
  oeffnet immer ein vom Kernel gezeichnetes System-Popup (Altes Passwort,
  Neues Passwort, Wiederholen). Weder altes noch neues Passwort beruehren
  jemals Ring-3-Speicher.

