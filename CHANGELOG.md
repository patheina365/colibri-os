# Was ist neu

Jede Version, die auf den Stick kommt, bekommt hier einen Eintrag.
Die fertigen Stick-Inhalte liegen als ZIP bei den GitHub-Releases
(und auf dem Mac in `releases.nosync/`).

**Die Versionsnummer hat vier Zahlen: A.B.C.D**

- **D** – kleine Änderung. Bei der zehnten springt stattdessen C eins hoch.
- **C** – mittlere Änderung
- **B** – große Änderung
- **A** – geht erst bei der ersten echten Version auf 1

Die genaue Nummer steht beim Hochfahren, in Einstellungen → General,
im Terminal (`version`) und in der Notfall-Konsole.

## 0.9.9.6 — 23.12.2026

- **Debians Sicherheitsfixes in den Runtimes:** Die Skripte holen Debians Paketlisten jetzt frisch (statt einmal für
  immer) und zusätzlich aus dem Sicherheits-Archiv `trixie-security`; von jedem Paket kommt die neueste Version.
  Neu drin: FFmpeg 7.1.6 (Media), OpenSSL 3.5.10, Kerberos, D-Bus und zstd – in Linux Base 2.7, X11, GTK und Media.
  `tools/security_check.py` sagt jetzt klar, ob Debian 13 einen Fix hat, der uns noch fehlt („To update now“).

## 0.9.9.5 — 23.12.2026

- **Wächter gegen Hänger, auch wenn die Kernel-Sperre festhängt:** Hält ein Teil des Systems den Kern länger als
  30 Sekunden fest, ohne voranzukommen, erkennt das jetzt jeder Prozessorkern – und es kommt der Absturzbildschirm
  mit dem Namen des Übeltäters, mit **F8 für die Notfall-Konsole**. Vorher blieb der PC einfach stehen, und F8 ging
  nicht (so beim Zurücksetzen). Zum Ausprobieren: `sudo crash lock`.
- **„Diesen PC zurücksetzen“ beendet zuerst alle Programme**, bevor gelöscht wird – niemand benutzt dann noch
  Dateien, die gerade verschwinden (bei dir: `gpu-glass` mit Nvidias Bibliotheken, dabei kam „Page freed twice“).
- **„Stick“ oder „SSD“, je nachdem:** Colibri sagt jetzt „SSD“, wenn es von der SSD läuft (Speichern,
  Absturzbericht, Startbildschirm, Notfall-Konsole), und „Stick“ nur noch, wenn es vom Stick läuft.
- **Sicherheits-Prüfung:** `tools/security_check.py` listet alle fremden Teile auf und gleicht sie mit der
  Lücken-Datenbank OSV.dev ab. Die README auf GitHub ist auf den neuen Stand gebracht.

## 0.9.9.4 — 22.12.2026

- **Messung für den Abbau der großen Kernel-Sperre:** Das Protokoll sagt alle 10 Sekunden, welcher Teil der
  Kernel-Schleife (Zeichnen, Eingabe, USB, Netzwerk, Speichern …) am längsten gebraucht hat, wenn einer 15 ms oder
  mehr brauchte. Daran entscheidet sich, welcher Teil zuerst ohne die Sperre auskommen muss.

## 0.9.9.3 — 22.12.2026

- **Uhrzeit ohne Warten:** Programme fragen die Uhrzeit jetzt ab, ohne auf die Kernel-Sperre zu warten (und
  genauer: auf die Nanosekunde statt auf die Millisekunde). Nvidias Bibliothek fragt bei jedem Glas-Auftrag gut
  zehnmal – und wartete dabei auf den Bildschirm-Kern, der auf genau diesen Auftrag wartete. Hilft allen
  Programmen, die oft die Zeit abfragen (Browser, Spiele, Java).
- `gpu-glass` holt sich eigene Prozessorkerne und meldet alle 5 Sekunden, wie schnell die Karte war.
- **Spotify und andere geschützte Musik/Videos in Firefox:** Firefox darf den Kopierschutz-Baustein (Widevine)
  benutzen und lädt ihn selbst von Google. Programme, die UDP an etwas anderes als Namens-Abfragen schicken wollen,
  hören jetzt sofort „geht nicht“ und nehmen den normalen Weg – Spotify lud vorher über 10 Minuten.

## 0.9.9.2 — 22.12.2026

- **Glas auf der Grafikkarte, zweiter Anlauf:** Die Karte hat nicht rechtzeitig geantwortet, weil der Zeitgeber
  der anderen Prozessorkerne das Hilfsprogramm anhielt, solange der Bildschirm-Kern auf genau dieses Programm
  wartete. Jetzt laufen Programme auf den anderen Kernen weiter, wenn die Kernel-Sperre gerade besetzt ist – das
  hilft allen Programmen. `gpu-glass` liegt jetzt fest in `/system/bin` (`sudo gpu-glass`).
- **Ton knistert nicht mehr:** Viele Töne gleichzeitig wurden oben hart abgeschnitten. Jetzt dreht ein Begrenzer
  die Gesamtlautstärke kurz sanft herunter und langsam wieder hoch – kurz leiser, aber sauber.

## 0.9.9.1 — 22.12.2026

- **Glas auf der Grafikkarte (Nvidia):** Das neue Hilfsprogramm `gpu-glass` rechnet das Milchglas auf der Karte –
  Pixel für Pixel dasselbe Bild wie bisher, aber ein ganzer Bildschirm voll Glas braucht auf einer RTX 5060 etwa
  1,6 ms statt 4 ms mit allen 8 Kernen. Es wird mit `sudo` gestartet; ohne Nvidia-Karte, ohne das Programm oder
  wenn die Karte einmal nicht schnell genug antwortet, rechnet wie bisher der Prozessor.

## 0.9.9.0 — 22.12.2026

- **Nvidia: Vulkan findet die RTX 5060.** Programme, die auf eine Meldung der Grafikkarte warten („Auftrag
  erledigt“), bekommen sie jetzt: Der Treiber holt die Meldungen der Karte ab, sobald sie sich meldet, auch wenn
  gerade niemand sonst etwas von ihm will. Vorher blieb Vulkan beim Einrichten der Karte hängen.
- Linux-Programme finden die Speicher-Einstellung `/sys/devices/system/memory/auto_online_blocks`.
- Vorbereitung für das Glas auf der Grafikkarte: ein Messprogramm, das das Milchglas auf der Karte rechnet und mit
  dem Prozessor vergleicht.

## 0.9.8.9 — 21.12.2026

- **Sichereres Speichern auf dem Stick/der SSD:** Eine Datei wird erst ersetzt, wenn die neue ganz gespeichert ist;
  Dateinamen mit Emojis und anderen Schriften kommen richtig an; im Terminal lassen sich `help`, `history` und
  `clear` in eine Datei umleiten.
- **Umbenennen ohne Datenverlust:** Werden große, noch nicht gelesene Dateien hin und her umbenannt (zum Beispiel
  zwei Dateien über einen Hilfsnamen getauscht), geschieht das jetzt in der richtigen Reihenfolge – vorher konnte
  dabei der Inhalt einer Datei verloren gehen. Eine Datei, die nach `/tmp` geschoben wird, bleibt lesbar.
- **Speichern bleibt nicht mehr hängen:** Klappt ein Verschieben oder Löschen immer wieder nicht, gibt Colibri es
  nach fünf Versuchen mit einer Meldung auf, statt gar nichts mehr zu speichern. Ist der Stick voll, kommt eine Meldung.
- **USB-Audio:** Lautsprecher und Headsets am USB-Anschluss.
- **Nvidia:** Vulkan-Programme können sich beim Treiber anmelden (das ging bisher schief).
- Gepackte Downloads über 48 MB werden als Fehler gemeldet statt abgeschnitten.

## 0.9.8.8 — 21.12.2026

- **Große Dateien waren nach einem Neustart 0 Byte groß**: Beim Start liest die Firmware des PCs die
  Dateien ein; bei großen Dateien scheiterte dieser eine große Lesebefehl auf der SSD, und Colibri zählte die Datei
  dann als leer. Jetzt wird in 4-MB-Stücken gelesen, und klappt es trotzdem nicht, liest Colibris eigener
  Laufwerks-Treiber die Datei, wenn sie geöffnet wird – nie mehr „leer“. Das Protokoll sagt, wie viele es waren.
- **WLAN verbindet nach dem Einschalten schneller:** Die Karte wurde zweimal hintereinander gestartet (einmal zum
  Umschauen, einmal zum Verbinden), zusammen etwa 20 Sekunden. Jetzt einmal.
- **Netze im Menü springen nicht mehr:** feste Reihenfolge – verbundenes Netz, gespeichertes, dann nach Namen.
- **Nvidia:** das Steuer-Gerät bekommt seine Ereignis-Sperre (beim Freigeben stürzte Nvidias Kern sonst ab).
- **Aus der Prüfer-Runde:** kein Absturz mehr, wenn ein Vulkan-Programm mitten in einem Grafikkarten-Auftrag
  beendet wird; die Ton-Prüfung lässt sich nicht mehr mit einer riesigen Zahl umgehen; gepackte Downloads halten
  die 48-MB-Grenze ein, kaputte gelten nicht mehr als Erfolg; Onyx löscht eine Instanz nur, wenn nichts lädt oder
  läuft; die Testbalken und 5 Sekunden Warten bei `gpu nvidia show` sind weg; die Helfer-Kerne werden nicht mehr
  umsonst geweckt; der Wayland-Teil gibt kopierte Texte wieder frei.

## 0.9.8.7 — 21.12.2026

- **Große Dateien gingen beim Speichern verloren:** Auf deinem PC waren per SSH kopierte Dateien nach dem Neustart
  0 Byte groß. Colibri brauchte zum Speichern ein zusammenhängendes Stück Speicher in Dateigröße, fand bei laufendem
  Firefox keins und ließ die Datei leer. Jetzt geht das ohne zusammenhängendes Stück (Test: 40 MB vollständig
  gespeichert). Wenn trotzdem kein Speicher da ist, steht es im Protokoll.
- **Kopieren und Einfügen in Firefox** (und allen Linux-Programmen): Text und Kopier-Knöpfe auf Webseiten landen
  in Colibris Zwischenablage, Einfügen holt von dort.
- **Nvidia:** Vulkan scheiterte am ersten Auftrag an die Karte – das Steuer-Gerät fehlte ein Merkmal, an dem
  Nvidias Kern es erkennt.
- `log-before.txt` enthält jetzt wirklich das Protokoll des Starts davor.
- **CountBird 2.6:** kein Absturz mehr, wenn der Speicher voll ist (Verlauf, Kopieren, Zeilen einfügen/löschen).

## 0.9.8.6 — 21.12.2026

- **Alle Kerne auch beim Start von der SSD:** Auf deinem PC lief Colibri von der SSD nur auf 1 von 12 Kernen. Die
  anderen Kerne brauchen zum Aufwachen ein kleines Stück Speicher unter 1 MB, und das war beim SSD-Start schon
  belegt. Jetzt sichert sich Colibri das gleich als Allererstes. Davon profitiert alles, YouTube in Firefox
  besonders.

## 0.9.8.5 — 21.12.2026

- **YouTube mit Ton und Video:** Neue Runtime **Media** (FFmpeg 7.1.5 aus Debian, 124 MB, wird mitgeliefert und
  automatisch installiert). Firefox für Linux spielt AAC-Ton und H.264-Video nur damit ab; vorher fehlte der
  Ton-Decoder („no decoder found for audio/mp4a-latm“). Andere Programme können sie auch nutzen.
- Beim Start von der SSD steht nicht mehr „Loading files from the stick“, sondern „Loading Colibri's files“; der
  Helfer heißt „Saving files“ statt „Stick saving“.

## 0.9.8.4 — 21.12.2026

- **Netz:** Colibri bestätigt jetzt zwei empfangene Pakete auf einmal (wie jedes andere System), statt jedes
  einzeln. Vorher lief im Heimnetz die Sende-Warteschlange der WLAN-Karte über, Bestätigungen gingen verloren und
  der Sender wartete (gemessen: 0,3 MB/s). Im Test-PC jetzt 24 MB/s vom Mac.
- **Scrollen in Firefox:** Mausrad-Schritte, die ein beschäftigtes Programm noch nicht abgeholt hat, werden zu
  einem zusammengefasst – es scrollt in einem Rutsch nach, statt Schritt für Schritt hinterherzulaufen. Eine Maus,
  die mehrere Rasten auf einmal meldet, verliert keine mehr.

## 0.9.8.3 — 21.12.2026

- **WLAN schneller:** Auf deinem PC gemessen kamen nur 3 MB/s aus dem Internet (der Mac im selben WLAN: 29 MB/s).
  Der Zwischenspeicher zwischen WLAN-Treiber und Netz fasste nur 32 Pakete und wurde alle 5 ms geleert – lief er
  über, ging ein Paket verloren und der Server bremste. Jetzt 512 Pakete, das Netz wird beim ersten Paket sofort
  geweckt, und solange Daten fließen, schaut Colibri jede Millisekunde nach.

## 0.9.8.2 — 21.12.2026

- **Internet viel schneller:** Colibri ließ pro Verbindung nur 64 KB „unterwegs“ zu und musste dann warten – bei
  Servern im Internet nur ein paar MB/s. Jetzt sind es 1 MB (mit „Fensterskalierung“ wie bei Windows/macOS), und
  Pakete, die in falscher Reihenfolge ankommen (im WLAN häufig), werden aufgehoben statt weggeworfen. Hilft
  Onyx, Firefox, pip – allen.
- **Onyx 1.3:** Anleitung für die App-ID Schritt für Schritt (eigenes Microsoft-Verzeichnis, Azure, Mojang); beim
  Laden steht unter dem Balken, welche Datei gerade kommt und wie weit sie ist. `onyx play` im Terminal stürzte
  beim ersten Start ab (fragte nach Java, bevor Mojangs Liste gelesen war) – behoben.
- **Nach einem plötzlichen Neustart:** Das Protokoll des Starts davor bleibt als `/system/log-before.txt`
  erhalten, und das Protokoll wird alle 10 Sekunden gespeichert statt jede Minute.

## 0.9.8.1 — 20.12.2026

- **Firefox lädt schneller:** Sein Seiten-Zwischenspeicher liegt jetzt im Arbeitsspeicher (256 MB) statt auf dem
  Stick bzw. der Platte – vorher war jedes zwischengespeicherte Bild eine Datei mehr zum Speichern (im Test bis
  7 Sekunden pro Speichern). Offene Tabs merkt er sich jede Minute statt alle 15 Sekunden. Firefox-Runtime
  153.9.0esr-3.

## 0.9.8.0 — 20.12.2026

- **Nach der Einrichtung: die Kolibri-Reise.** Während Colibri die mitgelieferten Programme installiert (Firefox,
  Java, Python …), fliegt ein bunter Kolibri endlos durch Wald, Wüste und Wiese – mit Schneebergen, Tafelbergen,
  Kakteen, Lichtstrahlen, Blättern, Geiern, Vogelschwärmen und Schmetterlingen. Darunter ein Ladebalken mit dem
  echten Fortschritt („Firefox wird installiert“). Der Schreibtisch kommt erst, wenn alles da ist: Firefox & Co.
  starten sofort. Die Animation steckt im SDK (`c_journey_frame`).
- **Stick-Start viel kürzer:** Die mitgelieferten Pakete (749 MB) werden beim Start nicht mehr in den Speicher
  gelesen, sondern erst, wenn der Installer sie öffnet.
- **Firefox gehört zur Firefox-App:** Programme gehören jetzt zu der App, die sie gestartet hat, und ein Fenster
  kann für ein anderes Programm stehen (der Wayland-Teil sagt das für jedes Linux-Fenster). Das Dock zeigt Firefox
  als laufend, statt zu hüpfen und es dann als geschlossen zu zeigen; oben steht „Firefox“.
- **Firefox mit Colibris Titelleiste:** keine eigenen Knöpfe rechts mehr.
- **Colibris Mauszeiger für alle Programme:** fünf neue Zeiger (Text, Hand, Fadenkreuz, Verschieben, Sanduhr).
  Programme wählen sie mit `c_cursor_shape`, Linux-Programme über Wayland (`wp_cursor_shape`) – Firefox zeigt
  damit Colibris scharfe Zeiger statt eigener, pixeliger.
- **WLAN-Schalter oben in der Leiste gleitet** jetzt, statt zu springen (die Leiste zeichnet weiter, solange
  etwas gleitet: `c_animating`).
- **Sperren mit Animation:** Der Sperrbildschirm gleitet von oben herein. Im Passwortfeld blinkt ein Textcursor.
- Einstellungen, die mit `now.` beginnen, werden nicht gespeichert (gelten bis zum nächsten Start).

## 0.9.7.1 — 20.12.2026

- **Colibri auf der SSD frisch neu installieren:** Die Einrichtung vom Stick bietet jetzt „Colibri neu
  installieren auf …“ an, wenn auf einer Platte schon ein Colibri liegt. Nur dessen eigener Bereich wird neu
  gemacht (formatiert und frisch bespielt, mit allen mitgelieferten Runtimes); Windows und alle anderen Bereiche
  bleiben, wie sie sind (im Test-PC geprüft: kein Byte in den Windows-Bereichen geändert).

## 0.9.7.0 — 20.12.2026

- **Onyx 1.2:** aufgebaut wie die Einstellungen (Seitenleiste, Gruppen, Instanzen als Liste), jede Frage als
  saubere Karte vor dem Fenster (neue Instanz, Anmelden, Offline-Name, Löschen, Konto entfernen), Fehler auf
  einer eigenen Karte in einfachen Worten, Ladebalken mit „worauf gewartet wird“, deutsche Texte neu, nichts
  ragt über.
- **SDK, für alle Apps:** große Dialog-Karte, OK-Karte für Hinweise und Fehler, Ladebalken auch ohne bekannte
  Gesamtgröße, Meldungszeile, Kürzen zu langer Texte mit „…“, ausgegraute Knöpfe, Werkzeugleisten-Knöpfe nach
  Textbreite; Frage-Karten brechen Titel und Text um; der Zeilenumbruch zerteilt keine Umlaute mehr.

## 0.9.6.3 — 20.12.2026

- **Die Notfall-Konsole ist unabhängig:** Wie der Absturz-Bildschirm gehört ihr der PC, solange sie offen ist:
  die anderen Kerne halten an, und auf ihrem Kern zählen die Kern-Sperre und jede Geräte-Sperre als ihre eigene.
  Nichts, was ein hängender Teil festhält, kann sie bremsen. Vorher wartet sie höchstens 3 Sekunden, bis gerade
  nichts auf den Stick geschrieben wird; mit Esc läuft alles dort weiter, wo es stand.

## 0.9.6.2 — 20.12.2026

- **Firefox mit seinem echten Symbol** im Dock und in der App-Liste (statt eines „F“). Eine App kann jetzt
  in `icon-from.txt` sagen, woher ihr Symbol kommt (Firefox: aus seinem Download, nicht in Git).
- **Einrichtung ohne Tastatur- und Maus-Prüfung:** Die Seite mit Code-Tippen und Punkt-Klicken ist weg;
  die Prüfung neuer Tastaturen und Mäuse ist ab Werk aus (einschalten: `sudo devices on`).

## 0.9.6.1 — 20.12.2026

- **Kein Hängen mehr nach dem Start (Grundursache):** Liest ein Programm eine Datei, die noch auf dem Stick
  liegt, hielt der Kern dabei alles an – Bildschirm, Maus, auch die Notfall-Konsole. Bei großen Dateien
  (Firefox' 150-MB-Bibliothek) Sekunden. Jetzt liest ein Aufruf höchstens 256 KB am Stück; das Programm
  macht gleich danach weiter, die anderen laufen dazwischen. Dateien ab 512 KB werden stückweise gelesen.
- **Speicher-Suche 64-mal schneller:** Große Speicher-Anforderungen (die Kopie beim Speichern einer großen
  Datei) prüften Millionen Seiten einzeln, mit gesperrtem Kern – über eine halbe Sekunde Stillstand.
- **Speichern lässt Lesen dazwischen:** Eine lange Speicher-Runde (nach dem Installieren der Runtimes
  Minuten) gibt den Stick alle 50 ms kurz frei.
- **Bildschirm-Helfer** bleiben 40 ms nach einem Bild wach (vorher 2 ms in 0.9.6.0: zu kurz, dann rechnete
  der Hauptkern das Glas wieder allein).
- **Protokoll:** „Lock: held …“ nennt jetzt den Systemaufruf und das Programm, das den Kern so lange hielt.

## 0.9.6.0 — 20.12.2026

- **Ton: jeder Ausgang wählbar.** Colibri schaut beim Start alle Soundchips durch (auch HDMI über die
  Grafikkarte) und merkt sich jeden Lautsprecher-, Kopfhörer-, Line- und HDMI-Ausgang. In Einstellungen ›
  Ton › „Wiedergabe über“ wählt man einen oder „Automatisch“; im Terminal `sound outputs` und
  `sound use NAME|auto`. Der Wechsel geht sofort.
- **Kein 2-Minuten-Hänger mehr beim Ändern von Benutzern:** Ein geändertes Recht oder Passwort wartete,
  bis *alles* Ungespeicherte auf dem Stick war – direkt nach dem Installieren der Runtimes minutenlang, mit
  angehaltenem PC. Jetzt speichert es im Hintergrund in Sekunden.
- **Kein Ruckeln mehr beim Installieren großer Pakete:** Der Installer liest und schreibt in 4-MB-Stücken;
  der Kern war vorher bis zu 1,7 Sekunden am Stück belegt (jetzt unter 0,2 s).
- **Sperren geht immer:** Auch ohne Passwort lässt sich der Bildschirm sperren (dann öffnet Enter ihn).
- **WLAN-Schalter gleitet** auch in der oberen Leiste (das Einschalten wartet, bis der Knopf angekommen ist;
  gemeinsam im SDK: `c_wifi_power`).
- **Bildschirm-Helfer schlafen**, wenn nichts zu rechnen ist, statt 300 ms nach jedem Glas-Bild die Kerne zu
  belegen – Birdwatcher zeigt die Kerne jetzt frei.
- **Birdwatcher:** Unterprozesse eines Programms (Firefox: einer pro Webseite) stehen in einer Zeile,
  „Firefox (8)“, mit zusammengezählter Last; Beenden beendet alle.

## 0.9.5.1 — 20.12.2026

- **Admin ohne Passwort war ausgesperrt:** Wer bei der Einrichtung „Kein Passwort“ wählte, wurde von
  einigen Teilen trotzdem nach einem sudo-Passwort gefragt, das es nicht gibt (SSH-Code anzeigen,
  Zurücksetzen, Dienste, Laufwerke …). Jetzt fragt jede sudo-Prüfung im Kern dieselbe Regel
  (`process_sudo_now`): Passwort eben eingegeben – oder keins da, das man eingeben könnte.
- **Eigenes Passwort ohne Admin ändern:** Ein Benutzer ohne Admin-Recht ändert sein Passwort jetzt mit
  seinem alten Passwort, statt nach dem eines Admins gefragt zu werden.
- **SSH-Kopplung:** Die Code-Abfrage sagt jetzt, dass man den Namen der Person nehmen muss, die gerade am PC
  angemeldet ist (ohne diesen Namen zu verraten).

## 0.9.5.0 — 20.12.2026

- **Runtimes immer dabei:** Linux Base, Sound, GTK, Python, Firefox, Java 21 und Java 25 liegen jetzt auf dem
  Stick. Nach der Einrichtung installiert Colibri selbst, was fehlt oder veraltet ist – nur von Colibri
  unterschriebene Pakete (`/system/packages`, jede Runtime sagt das selbst mit `"preinstalled": true`).
  Java 8, Java 17 und X11 werden wie bisher erst geladen, wenn ein Programm sie braucht.
- **X11 ist nur noch der X-Server für alte Programme:** Die X11-Bibliotheken, Schrift- und Bild-Bibliotheken
  (FreeType, libpng, pixman …) sind jetzt in Linux Base 2.6. Firefox und GTK brauchen X11 nicht mehr.
  Dabei fielen vier doppelte Bibliotheken weg (libGL, libGLX, libGLdispatch, zlib).
- **Firefox scharf und in der richtigen Größe:** Colibri sagt Linux-Programmen jetzt die echte
  Bildschirm-Feinheit (Skalierung 2 auf feinen Bildschirmen) und kann den Wayland-„Viewporter“, mit dem
  Firefox die Größe seines Seitenbilds ansagt. Vorher war Firefox verpixelt oder doppelt so groß.
- **Installer:** Das Fenster wächst mit seinem Inhalt; lange Texte brechen um statt aus dem Fenster zu laufen,
  und die Statuszeile liegt nicht mehr unter den Knöpfen. Der Bau verweigert Paket-Texte, die nicht ganz
  hineinpassen würden.
- **Dock-Größe:** Der Regler in den Einstellungen wirkt jetzt (beim Loslassen).

## 0.9.4.0 — 20.12.2026

- **X11-Programme (pygame, PyPC) viel flüssiger:** Lokale Verbindungen hatten nur 16 KB Puffer; ein Programm,
  das sein ganzes Bild an X11 schickt (mehrere MB), musste dafür hunderte Male warten — etwa 0,8 Sekunden pro
  Bild. Jetzt 256 KB für lokale Verbindungen (39 MB/s im Test-PC) und 64 KB für Pipes wie bei Linux.
- **Die Maus verschwindet nicht mehr über X11-Fenstern:** Xwayland meldet „kein eigener Zeiger“ für jedes
  X11-Fenster; das versteckte die Maus wie bei einem Spiel, und sie kam nach dem Verlassen nicht zurück.
- **Programme können ihren eigenen Mauszeiger setzen** (SDK: `c_cursor_image`): über ihrem Fensterinhalt
  zeigt Colibri ihr Bild, auf der Titelleiste und anderswo den normalen Pfeil. Linux-Programme (Wayland und
  X11) bekommen das automatisch.

## 0.9.3.9 — 20.12.2026

- **Terminal: kein grauer Geist mehr beim Löschen.** Der halb durchsichtige Hintergrund wurde über das alte
  Bild gemischt, statt es zu ersetzen; gelöschte Buchstaben und der alte Cursor schienen noch kurz durch.
  Neu im SDK: `c_clear` fängt das Bild eines Fensters ganz neu an, auch mit durchsichtiger Farbe.

## 0.9.3.8 — 20.12.2026

- **Nvidia-Vulkan, zweiter Schritt:** Nvidias Linux-Teile fragen zuerst, ob der Treiber läuft
  (`/sys/module/nvidia/initstate`) und lesen Infos zur Karte (`/proc/driver/nvidia/gpus/…`). Die gibt es jetzt,
  solange eine Nvidia-Karte läuft. `stat` und `access` kennen jetzt auch die `/proc`- und `/sys`-Dateien.
  Fehlgeschlagene Aufträge an die Karte landen im Protokoll.
- **Linux Base 2.5:** dazu die Verteiler für OpenGL/EGL (libglvnd) und Vulkan, die ein Programm an den Treiber
  seiner Grafikkarte weiterreichen, sowie `vulkaninfo` und `vkcube` zum Ausprobieren.
- `/proc/self/comm` (der Name des Programms) für Linux-Programme.

## 0.9.3.7 — 20.12.2026

- **Firefox startet wieder:** Linux Base 2.4 enthält jetzt die C++-Bibliothek, glib und zlib (2.3 war ohne
  sie gebaut). Firefox und GTK verlangen ab jetzt „Linux Base 2.4 oder neuer“.
- **Installer:** nimmt jetzt auch Dateinamen mit + @ , = an (z. B. `libstdc++.so.6`). Der Bau prüft jeden
  Dateinamen schon vorher, damit kein Paket mehr erst beim Installieren scheitert.

## 0.9.3.6 — 20.12.2026

- **Programme können mit der Nvidia-Karte reden (erster Schritt zu Vulkan/OpenGL):** Sobald der Treiber die
  Karte gestartet hat, gibt es `/dev/nvidiactl`, `/dev/nvidia0` und `/proc/driver/nvidia/version` wie unter Linux.
  Aufträge der Programme gehen über den Treiber-Helfer an Nvidias Kern, Speicher der Karte lässt sich einblenden,
  Ereignisse kommen an. Nvidias eigene Vulkan/OpenGL-Teile sind nicht dabei (sie dürfen nicht weitergegeben
  werden). Auf echter Hardware noch nicht getestet.
- **Mitteilungen** liegen jetzt über den Programmen, aber unter den Menüs der Leiste.

## 0.9.3.5 — 20.12.2026

- **Das Glas rechnen jetzt mehrere Kerne zusammen:** Die anderen Kerne helfen dem Bildschirm-Kern beim
  Verkleinern und Vergrößern (jeder nimmt sich das nächste Stück). Sie schlafen, solange sich nichts bewegt,
  und bleiben 0,3 s nach dem letzten Bild wach. Beim Start misst Colibri mit und ohne Helfer und nimmt den
  schnelleren Weg. Im Test-PC mit 4 Kernen: 104 → 36 ms für einen ganzen Bildschirm Glas (2560 × 1600).

## 0.9.3.4 — 20.12.2026

- **Glas deutlich schneller auf großen Bildschirmen:** Auf feinen Bildschirmen (ab 2560 × 1440) wird das
  Glas auf einem Achtel statt einem Viertel gerechnet (gleiches Aussehen, ein Viertel der Arbeit), die Tönung
  auf dem kleinen Bild, und beim Vergrößern wird jede Zeile nur einmal gemischt. Im Test-PC mit 2560 × 1600:
  260 ms → 100 ms für einen ganzen Bildschirm Glas (auf deinem PC etwa 36 → 14 ms).
- **Nvidia: das Bild im Kartenspeicher wird schnell geschrieben** (write-combining wie das Firmware-Bild statt
  jedes Pixel einzeln über PCIe).

## 0.9.3.3 — 20.12.2026

- **Nvidia: das Bild über die Karte ist sichtbar** (seit 0.9.3.1), aber Rot und Blau waren vertauscht: Colibri
  hat dem Bildspeicher der Karte die falsche Farbreihenfolge zugeordnet. Jetzt richtig. (Auf deinem Foto: die
  roten Fenster-Knöpfe waren blau, die orangen Paket-Symbole hellblau.)

## 0.9.3.2 — 20.12.2026

- **Die Notfall-Konsole braucht keinen Grafiktreiber mehr:** Zeigt ein Treiber das Bild (z. B. Nvidia nach
  `sudo gpu nvidia show`), gibt er es beim Öffnen der Konsole (F8 5 Sekunden halten) an das einfache Bild der
  Firmware zurück. Die Konsole ist also auch dann zu sehen, wenn das Bild über die Karte schwarz bleibt.
  Allgemein gebaut: Jeder Treiber, der das Bild übernimmt, sagt, wie er es zurückgibt. Nach einem Absturz wird
  der Treiber nicht gefragt (er könnte die Ursache sein). Auf echter Hardware noch nicht getestet.

## 0.9.3.1 — 20.12.2026

- **Nvidia, Bild über die Karte (Stufe 3b):** Die Stärke des Bildausgangs stand auf 0. Bei jedem vollen
  Bildwechsel schickt Nvidias Teil sie an die Karte, und jeder Bildpunkt wurde schwarz (Monitor an, Bild
  schwarz). Jetzt steht sie auf „voll“, wie bei Nvidias eigenem Linux-Treiber. Auf echter Hardware noch nicht getestet.

## 0.9.3.0 — 20.12.2026

- **Java 8, 17, 21 und 25 nebeneinander:** Programme fragen das System nach einer Java-Version („java 8“,
  „java>=21“). Fehlt sie, fragt Colibri, ob es sie herunterladen soll: Größe und Herkunft werden gezeigt,
  das Paket ist signiert und wird geprüft, dann sudo-Passwort und Installation. Gilt für alle Runtimes,
  nicht nur Java. Im Terminal: `runtimes find java 8`, `runtimes need java 25`; `java` ist immer die neueste.
- **Onyx 1.1** nimmt für jede Minecraft-Version das Java, das Mojang dafür nennt, und fragt danach, wenn es fehlt.
- **CountBird 2.5:** die Formel-Rechnung ist eine eigene Datei und wird auf dem Mac getestet (41 Prüfungen).
  Gefundener Fehler: `DATE()` rechnete mit der Zeitzone und lag dadurch je nach Rechner einen Tag daneben.
- **Aufgeräumt:** alle doppelten Stellen aus der Code-Bewertung sind jetzt einmal da (WLAN-Beitritt,
  Rückgängig in PageBird 2.8 und PowerBird 2.9, Byte- und UTF-8-Helfer für Kern und Programme, Viewer-Gerüst,
  Treiber-Helfer, Knopfbreite, Sortieren); toter Code beim Start entfernt.
- **Downloads über 48 MB** sind für Programme jetzt möglich (mit Fortschrittsanzeige).

## 0.9.2.1 — 20.12.2026

- **Verlorene Tasten und Klicks behoben:** Die „faire“ Kern-Sperre aus 0.9.1.1 ließ den Kern, der den Bildschirm
  zeichnet, bis zu 250 ms am Stück warten; Tastendrücke und Klicks gingen verloren. Zurück zur bewährten Sperre
  (jetzt wieder ~30 ms). Die Treiber-Helfer bleiben auf eigenen Kernen.
- **Onyx 1.0 – Minecraft-Launcher für Colibri:** Versionen, Fabric mit Fabric API, Mods über Modrinth, eigene
  Instanzen, Offline-Namen; alles auch im Terminal mit dem Befehl `onyx`. Das Spiel selbst startet, bis es sein
  Fenster öffnen will (dafür fehlt noch OpenGL).
- **Apps bringen eigene Befehle mit:** Was eine App im Ordner `bin` mitbringt, findet das Terminal (und SSH)
  automatisch; ein Name, den Colibri schon hat, wird bei der Installation abgelehnt.
- **Untertitel unter App-Namen** (Einstellungen, Installer, Startmenü).
- **Firefox (echt, von Mozilla) als App:** startet, zeigt Wikipedia und YouTube; Ton über den neuen Sound-Treiber.
  Dazu viel Allgemeines im Linux-Unterbau (geteilter Speicher, /proc, Wayland-Unterflächen, GTK-Runtime, Ton für
  Linux-Programme). Auf echter Hardware noch nicht getestet.
- **Ton:** Treiber für Intel HD Audio (die meisten PCs) und der Befehl `sound`.
- **2048 Threads** im ganzen System statt 256 (Firefox mit Video braucht mehr).
- **Namensauflösung für Linux-Programme repariert** (sie brach durch eine neue Socket-Abfrage).

## 0.9.2.0 — 20.12.2026

Mittlere Version: Birdwatcher wächst, Dateien teilen über Speicher, Skripte.

- **Birdwatcher:** jeder Kern einzeln; der Speicher aufgeteilt in Programme, Dateien, System und Gepacktes; eine
  Netz-Seite (was rein- und rausgeht, als Grafik); Laufwerke mit dem Speichern auf den Stick (wie oft, wie lange);
  Treiber mit ihren Helfern und dem Kern, auf dem sie arbeiten, der Grafikkarte und den Diensten.
- **Befehle:** `free` zeigt, wofür der Speicher gebraucht wird; `disks` zeigt das Speichern auf den Stick.
- **Dateien gemeinsam über Speicher:** Programme, die eine Datei gemeinsam einblenden (MAP_SHARED), schreiben direkt
  in die Datei – alle sehen dasselbe, und es wird gespeichert. Das brauchen Datenbanken wie SQLite (Firefox'
  Lesezeichen), LMDB und viele Zwischenspeicher.
- **Dateien länger machen:** `ftruncate` kann eine Datei jetzt auch verlängern (vorher nur kürzen).
- **Skripte:** `sh DATEI` führt ein Skript Zeile für Zeile aus.

## 0.9.1.5 — 20.12.2026

- **Nvidia Stufe 3b:** Die Farbumrechnung der Bildebene stand auf lauter Nullen – jede Farbe wurde mal null
  gerechnet, also schwarz. Jetzt steht sie auf „unverändert“, wie bei Nvidias eigenem Linux-Treiber. Die Teststreifen
  bleiben zum Prüfen.

## 0.9.1.4 — 20.12.2026

- **Nvidia Stufe 3b, Fehlersuche:** Das Bild bleibt noch schwarz. Jetzt erst der eigene Modus des Monitors (statt des
  schnellsten), vier farbige Streifen für 5 Sekunden zum Prüfen und die Antwort der Karte im Bericht.
- **Kein Ruckeln mehr beim Stick-Speichern (hoffentlich):** Der Speicher-Helfer fragt den USB-Chip nicht mehr
  ununterbrochen ab, sondern wartet kurz dazwischen – vor allem auf PCs mit wenigen Kernen, deren Tastatur am selben
  USB-Chip hängt (Surface).

## 0.9.1.3 — 20.12.2026

- **Nvidia Stufe 3b:** Das Bild blieb schwarz, obwohl der Monitor mit 180 Hz lief: Die Grafikkarte hatte sich ihr
  erstes (schwarzes) Bild gemerkt und nie wieder nachgeschaut. Jetzt liest sie das Bild immer neu. Der Bericht sagt
  zusätzlich, ob der Prozessor den Bildspeicher erreicht.

## 0.9.1.2 — 20.12.2026

Kleine Version: das Bild über die Grafikkarte (zum Ausprobieren) und Kleinigkeiten.

- **Nvidia Stufe 3b (neu, zum Testen):** `sudo gpu nvidia show` zeigt das Bild über den eigenen Treiber der Karte,
  in der schnellsten Bildrate der aktuellen Auflösung (bei 2560 × 1440 bis 144 Hz). Klappt ein Schritt nicht,
  bleibt das alte Bild. Auf echter Hardware noch nicht getestet.
- **Schalter gleiten einmal sauber,** auch wenn sie einen Systemzustand zeigen (WLAN, Dienste): Der Klick bleibt
  sichtbar, bis das System nachkommt.
- **1024 offene Dateien pro Programm** wie bei Linux (Firefox, Java und Chromium brauchen mehr als 128).
- Der Notfall-Speicher für Absturzberichte im Grafikspeicher wird nicht mehr benutzt, sobald der Nvidia-Treiber
  die Karte übernimmt.

## 0.9.1.1 — 19.12.2026

Kleine Version: Schluss mit dem kurzen Einfrieren.

- **Kein Einfrieren mehr beim WLAN-Einschalten (hoffentlich):** Die zentrale Sperre im Kern ist jetzt fair – wer
  wartet, kommt der Reihe nach dran. Vorher wartete auf einem PC mit 12 Kernen ein Kern über 100 ms, obwohl niemand die Sperre
  länger als 15 ms hielt. Auf echter Hardware noch zu prüfen.
- **Netz bleibt während Nvidia:** Jeder Treiber-Helfer (WLAN, Nvidia, Stick-Speichern, Akku) hat jetzt seinen
  eigenen Prozessorkern. Vorher teilten sich alle einen, und während Nvidia die Karte startete, war der PC nicht
  im Netz.
- **Sichere Downloads für alle:** HTTPS lebt jetzt im SDK statt nur im Browser. `curl` kann https, und es gibt
  dieselbe Liste der Stammzertifikate für Colibri-Apps und Linux-Programme (`/system/certs/roots.pem`).

## 0.9.1.0 — 19.12.2026

Mittlere Version: Speicher für große Dateien, Dateien über SSH, Internet für Linux-Programme und ein einheitlicheres Aussehen.

- **Große Dateien:** Dateien liegen jetzt in einem eigenen Bereich, die 256-MB-Grenze ist weg. Große Dateien vom
  Stick werden Stück für Stück gelesen statt ganz in den Speicher (eine 600-MB-Datei geht auch mit 380 MB frei).
  Eine Stick-Datei verschieben verschiebt nur ihren Eintrag, statt sie ganz zu lesen.
- **SSH kopiert Dateien in beide Richtungen:** SFTP (wie FileZilla, Cyberduck, WinSCP und das heutige scp es
  nutzen) und das alte scp (`scp -O`, auch Ordner mit `-r`). Mit den Rechten der angemeldeten Person: `/system`
  ohne sudo bleibt zu.
- **Internet für Linux-Programme:** Python & Co. finden Internet-Namen (getaddrinfo fragt IPv4 und IPv6 auf einmal)
  und vertrauen HTTPS-Seiten: eine Datei mit Stammzertifikaten für das ganze System (`/system/certs/roots.pem`).
- **Terminal:** Linux-Programme wissen, was das Colibri-Terminal kann (Farben, Tasten): Pythons Eingabe mit Farben und
  Verlauf, keine Warnungen mehr beim Start.
- **Ein Passwort-Fenster für alle:** Das sudo-Passwort fragt ein eigenes kleines Fenster, immer vorne, in jeder App
  gleich – auch beim Ablegen auf dem Schreibtisch (vorher lag die Frage hinter allen Fenstern).
- **Schreibtisch:** Eine App-Verknüpfung heißt im Menü „Vom Schreibtisch entfernen“ statt „Löschen“.
- **Knöpfe:** flach und weich gerundet wie Karten und Felder, ohne Rahmen und Schatten – in allen Apps.

## 0.9.0.1 — 19.12.2026

Kleine Version: die Sauberkeits-Prüfung von 0.9.0.0 und der Nvidia-Hänger.

- **Nvidia:** Der Hänger in Stufe 3a (Bildschirme lesen) auf der RTX 5060 ist behoben: Eine Unterbrechung der Karte
  behielt die GPU-Sperre, bis ihr zweiter Teil lief – und der wartete auf das Ende des Schritts, der die Sperre
  brauchte. Gilt für jede Karte dieses Treibers. Am echten PC noch nicht getestet.
- **Datenverlust behoben:** Ein Ordner umbenennen, dessen Dateien noch auf dem Stick lagen, verlor sie. Eine Löschung,
  die nicht vorgemerkt werden kann, geschieht jetzt gar nicht statt still verloren zu gehen.
- `cp a.txt A.TXT` löschte die Datei (das Dateisystem kennt keinen Unterschied zwischen groß und klein).
- Eine Datei, die ein Programm ständig schreibt, hält das Speichern nicht mehr für immer auf.
- **Ein Wächter für alle Treiber:** Hängt WLAN, wird es angehalten, der Rest läuft weiter (wie schon bei Nvidia).
- Installation auf die SSD kopiert den aktuellen Stand (gelöschte oder geänderte Dateien brachen sie ab).
- Schalter in langen Listen glitten nicht mehr endlos, ein ruhender Daumen halbiert nicht mehr die Zeigergeschwindigkeit.
- Aufgeräumt: klickbare Zeilen, Bilder-Verkleinern, PNG-Speichern, Ablegen von Dateien und mehr gibt es je nur noch
  einmal im SDK statt in vielen Kopien. Die Hintergrund-Auswahl zeigt bis zu 64 Bilder und merkt neue von selbst.

## 0.9.0.0 — 19.12.2026

Große Version: Der Speicher ist neu gebaut, nichts stürzt mehr wegen vollem Speicher ab, und viele Wünsche
aus 0.8.0.0 sind erfüllt.

**Speicher**
- **Voller Speicher ist kein Absturz mehr.** Ein Programm, das mehr braucht, wartet. Ein Fenster zeigt alle
  Programme mit ihrem Verbrauch, „Beenden“ gibt den Speicher frei. Strg+Umschalt+Esc öffnet es jederzeit,
  bei 90 % kommt eine Warnung. Der Kern hält sich eine eigene Reserve.
- **Zusammenpressen:** Wird es knapp, packt Colibri Seiten zusammen, die lange keiner angefasst hat (wie macOS
  und Windows). Im Test passten 1040 MB Daten in 892 MB Arbeitsspeicher, jedes Byte kam richtig zurück.
- **Programme teilen Dateien:** Vier Pythons gleichzeitig brauchen 44 MB statt 106 MB.
- **fork kopiert erst beim Ändern:** drei Kinder eines Pythons mit 50 MB kosten 4 MB statt 150 MB.
- **Vom Stick fehlt nichts mehr:** Vorher wurde alles über 512 MB beim Start einfach weggelassen. Jetzt kommt das
  System immer, der Rest, solange er in die Hälfte des Speichers passt, und alles andere beim ersten Öffnen.
- **Absturz behoben:** Wer in eine Datei vom Stick schrieb, überschrieb fremden Speicher (PyPC lief deshalb nicht).

**Sicherheit**
- Ein Benutzer ohne sudo-Recht bekam sudo, wenn der Haupt-Benutzer kein Passwort hatte (er konnte z. B.
  Systemdateien löschen). Das ist zu.
- Etwas in einen Systemordner legen (ziehen, einfügen, verschieben) fragt nach dem Passwort.

**Treiber**
- WLAN und das Speichern auf den Stick laufen in eigenen Arbeitern: Beim Netz-Ausschalten oder Speichern bleibt
  der Bildschirm nicht mehr stehen. USB-Stick, SATA und NVMe warten ohne die große Sperre.

**Dateien**
- Dateien kopieren und einfügen geht, Ziehen und Ablegen auch mit dem Touchpad, eine Datei ins Terminal ziehen
  schreibt ihren Pfad. Ein Bild im Hintergrund-Ordner wird ein wählbarer Hintergrund, „Als Hintergrund
  verwenden“ im Rechtsklick-Menü.
- Neuer Befehl `bytes datei`: die rohen Bytes einer Datei. Die Vorschau ist dafür einfacher: keine Pfeile, kein
  „Öffnen mit“, die Infos stehen immer rechts.

**Aussehen**
- Neue Knöpfe überall (weiche Kanten, leichter Verlauf), Schalter gleiten, runder Zurück-Pfeil oben in der Leiste.
- Einstellungen: jede Seite mit eigener Farbe, farbige Symbole vor den Zeilen, die Seitenleiste scrollt, das
  Fenster endet über dem Dock und lässt sich vergrößern, ein Klick in der Seitenleiste führt zur Übersicht zurück.
- Benutzer hinzufügen in einem eigenen Fenster (Name, Passwort, Farbe, Administrator).
- Einrichtung: neuer Schritt „Wähle einen Hintergrund“.
- Dock-Größe einstellbar (Darstellung).
- Sperrbildschirm: Das Aus-Menü blendet weich ein, der Benutzerwechsel ist animiert.

**Runtimes:** Python 3.13.18-4, Linux Base 2.2, X11 24.1.6-2, Java 21.0.13-3. Bitte neu installieren: vorher
schrieben die Pakete alle Dateinamen klein, so fehlte Python z. B. `xml.dom.minidom`.

**Noch nicht:** Dateien aus einzelnen Seiten (große Dateien brauchen noch einen Block am Stück), eine Sprache pro
Benutzer, ein Foto für Benutzer.

## 0.8.0.0 — 19.12.2026

Große Version: Linux-Programme bekommen echte Fenster, und Colibri hat Dienste.

- **Wayland ist fest im System:** Linux-Programme, die Wayland sprechen, bekommen echte Colibri-Fenster mit Titel,
  Maus und Tastatur.
- **Neue Runtime X11 (24 MB):** bringt Xwayland und die X11-Bibliotheken für ältere Programme mit. Xwayland startet
  erst, wenn ein X11-Programm anklopft. Ein kleiner eigener Fenster-Manager gibt X11-Fenstern Titel und ✕.
  **pygame-Fenster gehen** (über X11): Zeichnen, Text, Maus und Tasten.
- **Dienste:** Jedes Paket kann in `service.txt` Dienste mitbringen und sagen, wann sie starten: immer, wenn eine
  App sie braucht, oder wenn ein Programm anklopft. Schreibtisch, Leiste und Wayland sind jetzt solche Dienste.
  Fällt einer aus, startet er neu.
- **`services`** im Terminal zeigt alle Dienste, `sudo services start|stop|off|on NAME` steuert sie.
  In den Einstellungen unter **Allgemein › Autostart & Dienste** gibt es dasselbe mit Schaltern.
- **Absturz behoben:** Wer zum ersten Mal in eine Datei vom Stick schrieb (z. B. PyPCs 8-MB-Festplattenbild),
  bekam zu wenig Platz, und der Kern kopierte die ganze Datei über fremden Speicher. Das ließ Programme und danach
  den Kern abstürzen. PyPCs `build.py` läuft jetzt durch.
- **Für Linux-Programme neu im Kern:** echtes `fork`, `select`, lokale Verbindungen über Namen (Unix-Sockets) mit
  Übergabe von Dateien, `link`, `fallocate`. Ein Programm darf 128 Dateien offen haben (vorher 32).
- **Behoben:** Python-`subprocess` mit Eingabe hing für immer. `fdopen` auf Pipes ging nicht.
- Linux Base ist jetzt 2.1 (mit den Wayland-Bibliotheken). Bitte neu installieren.
- GitHub-Releases haben ab jetzt englischen Text.
- Noch nicht: Glas standardmäßig aus, Nachladen vom Stick im Hintergrund, 3D (Mesa).

## 0.7.1.0 — 19.12.2026

Mittlere Version: Linux-Programme laufen viel vollständiger.

- **Nur noch ein Baukasten für Linux-Programme:** Linux Base 2.0 hat nur noch glibc, musl ist raus.
  Java (21.0.13-2) und Python (3.13.18-3) sind jetzt die glibc-Ausgaben. Bitte alle drei neu installieren.
- **pip findet fertige Pakete:** Linux-Programme sehen bei `uname` jetzt „Linux“. Vorher wollte pip jedes Paket
  (z. B. pygame, numpy) selbst bauen, und dafür fehlt Colibri ein C-Compiler.
- **Programme starten Programme:** `vfork` ist da. Pythons `subprocess`, pip und Javas `ProcessBuilder` können
  andere Programme starten.
- **asyncio und Netzwerk-Programme:** `epoll` (auf viele Verbindungen gleichzeitig warten) und `socketpair`
  sind da. Pipes sagen jetzt ehrlich, ob Daten da sind.
- **Lange Dateinamen:** bis 255 Zeichen wie unter Linux (vorher 63). Beim Start liest Colibri bis zu 16 384
  Dateien vom Stick (vorher 2048) und Ordner bis Tiefe 16.
- **Eigener Namensserver:** `sudo ip dns 1.1.1.1` nimmt einen Namensserver deiner Wahl, `sudo ip dns auto` wieder den vom Router.
- **Terminal und Shell:** `2>&1` (Fehler in dieselbe Ausgabe) geht, in der Shell auch `2> datei`.
- `python` ist ein zweiter Name für `python3`.
- Noch nicht: ein pygame-**Fenster** (dafür fehlt die Brücke von SDL zu Colibri-Fenstern), echtes `fork`.

## 0.7.0.1 — 18.12.2026

Kleine Version.

- **Unsignierte Pakete:** Der Installer fragt in einem eigenen Fenster „Trotzdem installieren?“.
  Der Knopf geht erst nach einer Sekunde und nie mit Enter.
- **Notfall-Konsole:** `test cpu` sagt jetzt, wie viele Kerne laufen (vorher stand dort noch „ein Kern“).

## 0.7.0.0 — 18.12.2026

Große Version: Programme dürfen ins Netz (über das System), Python, unterschriebene Pakete und
aufgeräumte Einstellungen.

- **Einstellungen geordnet:** Die Seitenleiste hat Gruppen (Netz, Sicherheit, Persönlich, System, Apps).
  Jede Seite zeigt zuerst eine Übersicht, ein Klick auf „›“ öffnet die Unterseite, „‹“ geht zurück.
  Neu ist die Seite **Sicherheit**, und **Apps** hat für jede App eine eigene Seite.
- **Datenschutz:** In einem neuen Tab legst du fest, welche Programme ins Netz dürfen. Gesperrte
  bekommen gar keine Verbindung. Im Terminal: `privacy`, Ändern mit `sudo privacy block NAME`.
  Dazu kommt, wer gerade den Bildschirm sieht.
- **Netz für Linux-Programme:** Python, Java und andere fragen das System, das System verbindet sie.
- **Python 3.13** gibt es als Laufzeit (wie Java): `python3` im Terminal, Pakete mit
  `python3 -m pip install --user NAME`. Sie landen in `/documents/.local`.
- **Unterschriebene Pakete:** Jede App und jede Laufzeit ist von Colibri unterschrieben. Der Installer
  zeigt „Von Colibri geprüft“, warnt bei Paketen ohne Unterschrift und lehnt veränderte ab.
- **Auf GitHub** hat jedes Paket einen eigenen Zweig, die Startseite listet sie nach Gruppen.
- **Neue Symbole** und **viele Fehler behoben:** Zahlen in CountBird gingen beim Speichern verloren,
  `printf`, Kommazahlen und Mathe waren ungenau, progressive und CMYK-JPEGs hatten falsche Farben, der
  Browser hing bei langem CSS-Text, und ein präpariertes USB-Gerät konnte den Kern lange beschäftigen.
- **CountBird 2.4, PowerBird 2.8, PageBird 2.7, Test Virus 1.2:** innen aufgeräumt.
- Neue Tests für den Mac: `python3 tests/host/run_all.py` (über 16 000 Prüfungen).

## 0.6.1.0 — 18.12.2026

Neue Einstellungen, neue Symbole, und das System ist auf Deutsch.

- **Einstellungen neu:** Jede Seite scrollt, wenn sie länger als das Fenster ist.
  - **Netzwerk:** Die WLAN-Netze in der Nähe stehen direkt in der Liste, ein
    Klick verbindet (mit Passwort-Fenster). Neu ist **Verbindung testen**: wie
    schnell Router und Internet antworten, wie viel verloren geht, ob Namen
    gefunden werden, und am Ende ein Satz, was los ist.
  - **Sprache & Region** (neu): Sprache, Zeitzone über eine Stadtsuche, Datum
    und Uhrzeit.
  - **Tastatur:** Layout Deutsch oder US, gilt sofort für jede Tastatur.
  - **Darstellung:** Akzentfarben zum Anklicken.
  - **Allgemein:** Speicherplatz mit Balken. **Apps:** Version und Größe.
- **Neue Befehle:** `nettest`, `timezone`, `keyboard`, `apps`. Sie können
  dasselbe wie die Einstellungen.
- **Neue Symbole:** weich gezeichnet und in jeder Größe scharf, in fünf
  Varianten (Kachel, Kreis, getönt, zweifarbig, schlicht).
- **Apps wählen ihr Aussehen:** den Einstellungen folgen, immer hell, immer
  dunkel oder ohne Glas, auch nur für einen Teil des Fensters.
- **Deutsch:** Schreibtisch, Leisten, Dock, Dateien, Texteditor, Rechner,
  Einstellungen und mehr sind übersetzt.
- **Datei-Leser:** Ein Programm des Systems liest Dateien für alle Apps
  (`open --text datei` im Terminal). **CountBird 2.3** öffnet damit auch
  Excel-Dateien.

## 0.6.0.0 — 18.12.2026

Große Änderung: Vorschau, Deutsch, und alle Befehle gehen auch über SSH.

- Neue App **Vorschau**: Sie öffnet fast jede Datei. Bilder, PDFs, 3D-Modelle
  (drehen und zoomen), Text und Code in Farbe (auch zum Bearbeiten), Markdown,
  Tabellen (CSV), Schriften, SVG-Zeichnungen, Word, Excel und PowerPoint als
  Text, und Infos zu Ton- und Filmdateien. ZIP- und TAR-Dateien werden beim
  Öffnen entpackt. In Dateien zeigt die Leertaste schnell, was drin ist.
- **Standard-Apps:** Unter Einstellungen → Default Apps wählst du, welche App
  welche Art von Datei öffnet.
- **Deutsch:** Beim ersten Start fragt Colibri nach der Sprache, umschalten
  geht mit `language`. Das System ist auf Deutsch, die Apps folgen nach und nach.
- **Bildschirm aufnehmen:** Eine App fragt jetzt in einem kleinen Fenster, ob
  sie den Bildschirm sehen darf. Die Leiste unten bleibt dabei stehen. Ein Klick
  auf das rote Zeichen oben zeigt, was die App sieht, oder beendet es.
- **Mitteilungen** zeigen den ganzen Text, haben ein × zum Schließen und
  bleiben stehen, solange die Maus darauf ist. Die Texte sind verständlicher.
- **Vollbild:** Apps können den Vollbild-Modus des Systems nutzen. Raus kommt
  man immer: Maus ganz nach oben, die Win-Taste (zeigt Leiste und Dock) oder F11.
  Keine App kann mehr den ganzen Bildschirm zusperren.
- **PowerBird 2.7:** Die Präsentation läuft im Vollbild, Esc beendet sie.
- **Alle Befehle** des Terminals (`wifi`, `ip`, `ping`, `gpu`, `disks`,
  `sensors`, `accent` …) sind eigene Programme. Sie gehen jetzt auch über SSH.
  Neu: `ping -c 10 router` misst die Antwortzeit zum Router.
- **Touchpad der Surface-Tastatur:** mit zwei Fingern scrollen, tippen zum
  Klicken, mit zwei Fingern tippen für die rechte Maustaste. Noch nicht auf
  einer echten Surface ausprobiert.
- SSH meldet einen Computer nur noch einmal, nicht bei jeder Verbindung.
- Kein Programm kann sich mehr als Einstellungen ausgeben.
- PageBird 2.6, CountBird 2.2: kleine Änderungen an den Meldungen.

## 0.5.1.1 — 17.12.2026

Kleine Änderung.

- WLAN: Der PC blieb manchmal „verbunden“, obwohl der Router ihn längst
  abgemeldet hatte. Dann ging nichts mehr, bis man neu verband. Jetzt fragt
  Colibri beim Router nach und verbindet sich von selbst neu.
- `wifi debug` zeigt, wie oft der Router den PC abgemeldet hat und warum.

## 0.5.1.0 — 17.12.2026

Mittlere Änderung: Der Bildschirm live auf dem Mac.

- Neue App **Streamer** zum Installieren: Sie zeigt den Bildschirm dieses PCs
  live auf einem Mac, verschlüsselt über SSH. Auf dem Mac läuft ein
  Python-Skript, das Bild erscheint im Browser. Wie es geht, steht im Fenster
  der App und im README.
- Der PC fragt jedes Mal, bevor jemand etwas sieht. Beenden geht jederzeit
  oben in der Menüleiste. Der andere Computer kann nur zusehen.
- Auf langsamer Leitung sinkt die Qualität; sobald es ruhiger wird, wird das
  Bild Stück für Stück wieder scharf.
- Sicherer: Beschädigte Bilder (JPEG, GIF, PNG) können kein Programm mehr
  durcheinanderbringen. Fotos stehen richtig herum, so wie die Kamera
  gehalten wurde.
- Behoben: Ein Programm konnte den Ordner „documents“ umbenennen.

## 0.5.0.0 — 17.12.2026

Große Änderung: Fotos und Videos vom Bildschirm.

- **Win + I** öffnet die Aufnahme-Leiste; das Dock macht ihr Platz. Foto oder
  Video, ganzer Bildschirm oder ein Bereich, den man mit der Maus zieht.
  Win + I noch einmal oder Esc schließt sie.
- Fotos (.png) und Videos (.mp4) liegen danach auf dem Schreibtisch. Die
  Videos laufen überall, auch auf Mac und Handy. Ton gibt es noch nicht.
- Während einer Aufnahme steht oben ein rotes Zeichen mit der Zeit. Ein Klick
  darauf beendet sie.
- Andere Programme dürfen den Bildschirm nur sehen, wenn man es erlaubt. Die
  Frage kommt jedes Mal, und man wählt, welchen Teil sie sehen. Der
  Sperrbildschirm ist nie im Bild.
- Für Programme: Bildschirm aufnehmen, Video (H.264, .mp4), Bilder speichern
  und Daten packen als fertige Bausteine im SDK.

## 0.4.9.0 — 17.12.2026

Mittlere Änderung: SSH ist komplett.

- `ssh` zeigt den anderen Computer jetzt als volles Terminal: Programme wie
  `vim`, `nano` oder `top` laufen darin, mit Farben und allen Tasten.
  Enter, dann `~.` trennt, auch wenn nichts mehr antwortet.
- Computer mit Namen speichern: `ssh --save pi admin@192.168.1.20`, danach
  reicht `ssh pi`. `ssh` allein zeigt die Liste.
- `scp` kopiert Dateien in beide Richtungen, `ssh-copy-id` richtet die
  Anmeldung ohne Passwort ein.
- `remote` stellt im Terminal ein, wer sich an diesem PC anmelden darf:
  an, aus, Code für einen neuen Computer, Computer entfernen.
- Neue App **SSH** zum Installieren: Computer speichern, per Klick
  verbinden, mehrere gleichzeitig, Dateien hin und her kopieren.
- Wer sich an diesem PC anmeldet, hat jetzt Pfeiltasten und alte Befehle.
- Für Programme: ein Terminal als fertiger Baustein im SDK (`c_term_...`).
- Files, `rm`, `mv` und das Terminal fragen auch im Ordner `/drivers` nach
  dem Passwort.
- Behoben: `sh` im Terminal zeigte Steuerzeichen.

## 0.4.8.0 — 16.12.2026

Mittlere Änderung: Das System ist geschützt.

- Alles in `/system` (auch die Schriften), `/apps` und `/drivers` lässt sich
  nur noch mit sudo ändern. Lesen darf weiterhin jeder.
- Remote Login: Die Liste der erlaubten Computer liegt jetzt im geschützten
  Bereich. Kein Programm kann sich selbst dort eintragen. Einstellungen →
  Remote Login zeigt sie; „Remove“ wirft einen Computer sofort hinaus, auch
  wenn er gerade angemeldet ist. Computer aus 0.4.7 müssen einmal neu
  hinzugefügt werden.
- Den eigenen geheimen SSH-Schlüssel können nur noch `ssh` und `ssh-keygen`
  lesen.
- Behoben: Über SSH war das sudo-Passwort beim Tippen zu sehen.
- Über SSH kennt Colibri jetzt die Fenstergröße des anderen Computers.
- Birdwatcher: Die Programme bleiben an ihrem Platz, nur die Zahlen ändern
  sich. Ein Klick auf eine Überschrift sortiert neu.
- Browser: Jeder Benutzer hat eigene Lesezeichen. Die alten werden übernommen.
- Installer: Nach einem Klick erscheint die nächste Seite sofort.

## 0.4.7.1 — 16.12.2026

Kleine Änderung.

- Das Terminal bleibt benutzbar, während der Nvidia-Treiber arbeitet
  (`sudo gpu nvidia ...`). Der Bericht kommt nebenbei herein.
- Files zeigt Verknüpfungen wie der Schreibtisch ohne „.shortcut“.
- Aufgeräumt: Nvidia-, WLAN- und Akku-Treiber benutzen dieselben Bausteine,
  Ausschalten und Neustarten gehen überall denselben Weg.

## 0.4.7.0 — 16.12.2026

Mittlere Änderung: Anmelden von einem anderen Computer, Akku und Helligkeit.

- **Fern-Anmeldung (SSH):** Einstellungen → „Remote Login“. Sie ist
  ausgeschaltet, bis man sie einschaltet. Hinein kommt man nur mit einem
  Schlüssel, nie mit dem Passwort. Einen neuen Computer fügt man mit einem
  Code hinzu, den die Einstellungen zeigen (5 Minuten, gilt einmal). Jede
  Anmeldung meldet Colibri oben rechts.
- Neue Befehle: `ssh` und `ssh-keygen` zum Anmelden bei anderen Computern,
  `sh` als kleine Shell.
- **Akku:** Prozent und Symbol oben rechts, Restzeit und Zustand in
  Einstellungen → Battery & Power, `battery` im Terminal, Warnung bei 10 % und
  5 %. Gelesen wird über uACPI, den üblichen Weg für Laptops.
- **Helligkeit:** Regler in den Einstellungen und die Tasten auf der Tastatur.
  Kann Colibri das Licht nicht selbst dimmen, macht es das Bild dunkler.
- Auf Geräten mit Akku speichert ein kurzer Druck auf den Ein-/Aus-Knopf alles
  und schaltet aus.
- **Dock:** Apps lassen sich auf den Schreibtisch ziehen, dort entsteht eine
  Verknüpfung. Die Symbole gleiten immer gleich schnell zur Seite.
- Während der Einrichtung erscheinen keine Nachrichten mehr.
- Ist ein Passwort nach zu vielen Versuchen gesperrt, sagen das jetzt alle
  Programme, statt „falsches Passwort“.
- Die Dateien mit Passwörtern und Schlüsseln kann kein Programm mehr lesen.
- Programme haben jetzt eigene Versionsnummern: PowerBird 2.6, PageBird 2.5,
  CountBird 2.1, DOOM 1.1.

## 0.4.6.0 — 16.12.2026

Mittlere Änderung: Der Nvidia-Treiber kann Colibri nicht mehr einfrieren.

- **Eigener Arbeiter:** Der Treiber läuft für sich auf dem letzten
  Prozessorkern. Maus, Fenster und Programme gehen daneben weiter. Nur das Bild
  steht kurz still, während die Karte startet (Nvidias Treiber verlangt das).
- **Wächter:** Sagt der Treiber 15 Sekunden lang nichts, steht im Bericht, an
  welcher Stelle er gerade ist. Nach 60 Sekunden wird er angehalten, und
  Colibri läuft weiter.
- **Bericht:** Das Terminal zeigt ihn Zeile für Zeile, während der Treiber
  arbeitet. Er wird laufend nach `/system/nvidia-report.txt` gesichert.
- **Schnellerer Start:** Treiber und Firmware von Nvidia (rund 90 MB) werden
  erst gelesen, wenn `sudo gpu nvidia` sie braucht.
- Zum Testen ohne Karte: `sudo gpu nvidia hangtest` und `crashtest`.

## 0.4.5.1 — 16.12.2026

Kleine Änderung: Colibri ist öffentlich.

- Die Lizenzen aller fremden Teile (WLAN-Treiber, Intels WLAN-Firmware,
  Nvidias offener Treiber, QuickJS, BearSSL) liegen jetzt im System:
  `/system/licenses.txt`.
- Der WLAN-Treiber nennt in seinen Meldungen keine Ordner vom Bau-Computer mehr.
- Neue Anleitung auf der Startseite: was Colibri kann, wie man es auf einen
  Stick bringt und selbst baut.

## 0.4.5.0 — 16.12.2026

Mittlere Änderung: Colibri kann sich jetzt selbst vom USB-Stick updaten.

- Stick mit einer neueren Version einstecken: Colibri merkt es und sagt
  Bescheid. Einstellungen → General → „Update Colibri...“, Passwort, fertig.
  Im Terminal: `update` und `sudo update`. Konto, Dateien, Apps und
  Einstellungen bleiben.
- Startet man vom Stick und auf der SSD liegt ein älteres Colibri, bietet die
  Einrichtung „Update Colibri on ...“ an. Das geht auch mit 0.4.4.x.
- Erst wird jede neue Datei vom Stick gelesen und geprüft, dann geschrieben,
  der Kernel ganz am Schluss. Nach einem Stromausfall startet das alte Colibri,
  und das Update läuft beim nächsten Mal zu Ende.
- Auch normales Speichern ist jetzt sicher gegen Stromausfall: Die alte Fassung
  einer Datei geht erst weg, wenn die neue ganz geschrieben ist.
- Die SSD heißt jetzt „Crucial T500“ statt „CT2000T500SSD8“.
- Ein Stick, der abgezogen und wieder eingesteckt wird, wird wiedererkannt.
- Nvidias Firmware ist aus Lizenzgründen nicht im Download. Beim Update bleibt
  die vorhandene erhalten.

## 0.4.4.1 — 15.12.2026

Kleine Änderung.

- Aufgeräumt: Die Teile-Liste eines Laufwerks (GPT) liest Colibri jetzt an
  einer einzigen Stelle, mit Prüfsummen-Kontrolle. Die Formate von GPT, MBR
  und FAT32 haben feste Namen statt Zahlen-Abständen. Das ist wichtig, weil
  Colibri jetzt direkt neben Windows schreibt.
- Eine beschädigte Teile-Liste zeigt `disks` als beschädigt an, statt sie
  falsch zu lesen.
- Einrichten: Fehler und Warnungen nutzen die gemeinsamen Farben.

## 0.4.4.0 — 15.12.2026

Mittlere Änderung.

- **Colibri auf die SSD:** Wenn Colibri vom Stick startet, fragt das
  Einrichten jetzt „Where should Colibri live?“. Zur Wahl stehen: auf dem
  Stick bleiben, Linux ersetzen, Windows ersetzen, freien Platz nehmen
  (mit Schieberegler in GB) oder ein leeres Laufwerk nehmen. Ist kein Platz
  frei, zeigt es, wie man in Windows Platz macht.
- Dreimal bestätigen (Continue, „Erase and install“, „Yes, erase it“),
  danach 10 Sekunden, in denen „Cancel“ alles stoppt.
- Beim Installieren darf Colibri nur die Teile-Liste und seinen eigenen
  neuen Teil beschreiben. Alles andere auf der SSD ist gesperrt.
- Nach dem Neustart trägt sich Colibri ins Startmenü des PCs ein
  („Colibri“) und startet von der SSD. Dort speichert es auch.
- SSD und SATA-Festplatten können jetzt schreiben, aber nur in Colibris
  eigenem Teil.
- **Behoben:** „Reset This PC“ hat bei vielen Dateien vergessen, einige
  Dateien auch auf dem Stick zu löschen. Dadurch blieb das alte Konto da.
- **Behoben:** Ein Text, der nicht ganz in seinen Platz passte, konnte den
  Kernel hängen lassen.

## 0.4.3.1 — 14.12.2026

Kleine Änderung.

- Größen zeigt Colibri jetzt überall gleich an (`disks`, `df`, Dateien,
  Startbildschirm). Bei großen Laufwerken steht in `disks` zusätzlich die
  Größe, wie sie auf der Packung steht.
- Aufgeräumt: USB, Startbildschirm und Laufwerke benutzen gemeinsame
  Bausteine statt eigener Kopien.

## 0.4.3.0 — 14.12.2026

Mittlere Änderung.

- **SSDs und Festplatten:** Colibri erkennt jetzt NVMe-SSDs (M.2) und
  SATA-Laufwerke (Festplatten und SATA-SSDs). Beide Treiber **lesen nur**:
  Sie schicken nie einen Schreib-, Lösch- oder Formatier-Befehl.
- Neue Befehle im Terminal:
  - `disks`: alle Laufwerke (SSD, Festplatte, USB-Stick) mit ihren Teilen
    (GPT oder MBR), was darin ist (NTFS, FAT32, BitLocker …) und wie viel
    Platz frei ist.
  - `disk 0`: ein Laufwerk genau, bei NVMe auch Zustand, Temperatur,
    Abnutzung und Betriebsstunden.
  - `sudo disk 0 dump 0`: einen Block als Hex ansehen (nur mit Passwort).
- Der Geräte-Manager zeigt die SSD/SATA-Treiber als laufend.
- Gemeinsame Laufwerks-Liste im Kernel: Stick, SSD und Festplatte werden
  gleich gelesen. Darauf baut später die Installation auf die SSD auf.

## 0.4.2.1 — 14.12.2026

Kleine Änderung.

- **Grafikkarte:** `sudo gpu nvidia screens` stürzte am PC in Nvidias
  Bildschirm-Teil ab (Colibri hat den Absturz abgefangen). Grund: Colibri gab
  dem Treiber große Speicherstücke, ohne sie vorher zu leeren. Jetzt sind sie
  leer, wie es die Schnittstelle verspricht.

## 0.4.2.0 — 14.12.2026

Mittlere Änderung.

- **Grafikkarte, Stufe 3a:** Nvidias Bildschirm-Teil (NVKMS, Open Source, MIT)
  ist jetzt im Treiber. `sudo gpu nvidia screens` startet die Karte und liest
  dann aus, welche Buchsen sie hat, welcher Bildschirm dranhängt (Name aus dem
  EDID), ob er G-Sync/FreeSync kann und welche Auflösungen und Hz er schafft.
  Es wird nur gelesen: Das Bild bleibt wie bisher.
- Der Bericht steht wie immer auch in `\COLIBRI\SYSTEM\nvidia-report.txt`.

## 0.4.1.4 — 14.12.2026

Kleine Änderung.

- **Geräte können klingeln (MSI):** Ein Gerät meldet sich jetzt selbst beim Prozessor,
  statt dass Colibri ständig nachfragt. Kann ein Gerät das nicht oder kommt das
  Klingeln nicht an, fragt Colibri von selbst nach. Die Grafikkarte benutzt das
  zuerst (ihr Treiber prüft beim Start, ob das Klingeln ankommt).
- Aufgeräumt: ein PCI-Baustein im Kern statt vier Kopien der Geräte-Suche.

## 0.4.1.3 — 14.12.2026

Kleine Änderung.

- **Grafikkarte (Stufe 2):** Der Nvidia-Kern bekommt jetzt das echte Datum statt
  der Zeit seit dem Start. Und die Karte darf selbst aus dem Arbeitsspeicher
  lesen (dort liegt ihr Start-Code); das wird vorher eingeschaltet, wie bei Linux.
- „PC zurücksetzen“ löscht jetzt auch das Start-Protokoll und den Nvidia-Bericht.
- Aufgeräumt: feste Zahlen für die Prozessorkerne haben Namen.

## 0.4.1.2 — 14.12.2026

Kleine Änderung.

- **Langsamer Start:** Die anderen Prozessorkerne liefen beim Start noch in einer
  Schleife der Firmware, in Speicher, den Colibri schon neu benutzte. Jetzt schlafen
  sie ab dem ersten Moment, bis Colibri sie weckt.
- **Start-Protokoll:** `\COLIBRI\SYSTEM\boot-log.txt` hält die ersten 20 Sekunden fest.
- Aufgeräumt: eine Funktion schreibt im Kern ganze Dateien (statt 9 Kopien).

## 0.4.1.1 — 14.12.2026

Kleine Änderung.

- **DOOM fehlte auf dem Desktop:** Nach einem Update blieben neue Pakete im
  gemeinsamen Ordner hängen, sobald eins davon schon auf deinem Desktop lag. Jetzt
  kommen alle an; ein neueres Paket ersetzt das alte, deine eigenen Dateien
  werden nie überschrieben. Das Update entfernt alte Pakete (z. B. ABSTURZ).
- **Nvidia-Test:** Der ganze Bericht von `sudo gpu nvidia start` steht zusätzlich in
  `\COLIBRI\SYSTEM\nvidia-report.txt` auf dem Stick.
- Aufgeräumt: eine Stelle schreibt das Protokoll, der Ein-Kern-Notschalter ist erklärt.

## 0.4.1.0 — 14.12.2026

Mittlere Änderung.

- **Neustart-Schleife behoben:** Auf echten AMD-PCs startete Colibri direkt nach
  „Starting the desktop“ immer wieder neu. Schuld war das Wecken der anderen
  Prozessorkerne. Vorher wird jetzt das Protokoll auf den Stick geschrieben. Liegt
  `/system/onecore.txt` auf dem Stick, startet Colibri nur mit einem Kern.
- **Spielmenü PlayBird (Win+G):** Leiste oben, verschiebbare Bausteine für
  Spielmodus, Leistung (Kerne, Speicher, FPS, Temperatur) und Overlays.
  Mit der Nadel bleibt ein Wert als Overlay über dem Spiel.
- **Spielmodus:** Das Spiel bekommt alle Kerne außer einem, Glas und Stromsparen
  gehen aus, Nachrichten warten. Im Terminal: `gamemode`.
- Die Windows-Taste allein öffnet das Startmenü beim Loslassen.
- Linux-Programme mit glibc laufen (Linux Base 1.1).
- PowerBird speichert sicher; „absturz“ heißt jetzt „crashtest“; viele Teile
  nutzen jetzt gemeinsame SDK-Bausteine statt eigener Kopien.

## 0.4.0.0 — 14.12.2026

Große Änderung.

- **Mehrere Kerne:** Programme laufen auf allen Kernen des Prozessors.
  System-Programme bleiben auf Kern 1, schwere Programme bekommen eigene Kerne.
  Im Stromsparmodus arbeiten nur 2 Kerne. `cores` zeigt, wer wo läuft
  (`sudo cores off` schaltet es ab, falls etwas hakt)
- **Birdwatcher** (Task-Manager): Programme sehen und beenden, Leistung pro Kern,
  Sensoren, Verlauf
- **Grafikkarte, Stufe 2:** Der Steuer-Prozessor (GSP) von Nvidia-Karten
  ab Turing (RTX 20xx und neuer) wird gestartet – das ist der erste echte Test am PC
- **Dock:** Nur Apps, die du selbst hineinziehst; Rechtsklick → Entfernen
- **Ziehen und Ablegen** zwischen Files, Schreibtisch und Dock
- **Schreibtisch:** Symbole verschieben, auf Ordner ablegen,
  Rechtsklick Neu / Umbenennen / Löschen
- **Zurücksetzen:** neues Fenster mit Katzen-Animation und Lösch-Balken;
  im Terminal `sudo reset-pc`
- **DOOM** als Spiel
- **Java 21** und eine Linux-Grundlage als „Runtimes“ (`runtimes` im Terminal)
- **Terminal:** `traceroute`, `cores`, `runtimes`, `reset-pc`
- **PowerBird:** nur markierten Text formatieren, flachere Leiste, Notizen ein/aus
- Tastatur: Programme merken, wenn eine Taste losgelassen wird (für Spiele)
- Programme können den Mauszeiger kurz ausblenden
- Aufgeräumt: viele doppelte Hilfsfunktionen gibt es jetzt nur noch einmal im SDK
- `tools/flash.py`: Colibri vom Mac oder Linux aus auf einen Stick spielen

## 0.3.0.2 — 12.12.2026

Kleine Änderung.

- Dateien, die lose im Dokumente-Ordner des Sticks liegen (z. B. die Office-Apps),
  sind gleich nach der Einrichtung in den Dokumenten des ersten Benutzers,
  nicht erst nach dem nächsten Start

## 0.3.0.1 — 12.12.2026

Kleine Änderung.

- Einrichtung, „Where Are You?“: Die Städteliste lässt sich frei scrollen
  (sie springt nicht mehr zur gewählten Stadt zurück), mit Scrollbalken
- Gewählte Stadt: ganz farbig mit Haken; Stadt unter der Maus: nur ein heller Rahmen

## 0.3.0.0 — 12.12.2026

Große Änderung: mehrere Benutzer und Befehle als eigene Programme.

**Mehrere Benutzer**
- Jeder hat eigene Ordner (Dokumente, Schreibtisch, Downloads in `/users/<Name>`),
  fremde Ordner nur mit sudo
- Rechte pro Benutzer: sudo (Administrator) und Anmelden (aus = Konto abgeschaltet)
- Sperrbildschirm: alle Personen in einer Reihe, Klick oder Pfeiltasten
- Einstellungen → Users: anlegen, Rechte, Passwort, löschen
- Terminal: `users`, `whoami`, `useradd`, `usermod`, `userdel`, `passwd`
- Notfall-Konsole: `users`; `check`, `ps` und der Absturzbericht zeigen,
  welcher Benutzer das Programm gestartet hat
- Ältere Sticks: Passwort und Dateien werden automatisch der erste Benutzer

**Befehle als eigene Programme**
- 27 Befehle liegen in `/system/bin` (ls, cat, rm, cp, mv, grep, sort, tree, sudo …)
- Echte Pipes zwischen Programmen, `>` in Dateien, `&&` prüft richtig
- Strg+C bricht ab, Strg+D beendet die Eingabe
- sudo ist ein eigenes Programm: das Recht bekommt nur der eine Befehl,
  das Passwort gilt 5 Minuten pro Terminal-Fenster, `sudo -k` vergisst es

**PC zurücksetzen**
- Einstellungen → General → „Reset This PC…“ und `reset everything`
  in der Notfall-Konsole: alles Persönliche weg, Colibri bleibt

## 0.2.0.0 — 12.12.2026

Große Änderung. Im Stick-Download ist nur noch das System; PowerBird,
PageBird und CountBird liegen als eigene Dateien beim Release.

**Einrichtung neu**
- Passwortfelder mit Auge, Stärke-Balken statt „zu einfach“-Warnung
- Ohne Passwort weiter nur nach Rückfrage auf dem Knopf
- Nur die Stadt wählen; Zeitzone und Sommerzeit rechnet Colibri aus
- Uhrzeit aus dem Internet (ohne Internet: Tag/Stunde/Minute einstellen)
- Tastatur und Maus: klarere Seiten, nur Back / Skip / Continue
- Abschluss-Animation mit fliegendem Kolibri

**Sicherheit**
- Falsche Passwörter: ab dem 3. Wartezeit (1, 5, 10, 20, 60 Minuten …),
  nach 10 gesperrt, dann nur noch 3 Versuche in der Notfall-Konsole
- Sperrbildschirm mit Countdown und Aus-Knopf (Ausschalten / Neustart)
- Notfall-Konsole fragt nach dem Passwort und kann mehr

**Crash-Schutz**
- Genauer Absturzbericht auf dem Stick (Programm, Stelle, Protokoll)
- Bunter toter Vogel bei Hardware-Fehlern, grauer bei Software-Fehlern
- Aufpasser-Uhr: hängt Colibri, startet der PC neu
- Selbsttests für Speicher, Grafik und Prozessor, Fehler-Simulator

**System**
- Geräte-Manager startet jetzt die Treiber selbst
- Prozessor-Temperatur (Einstellungen → Devices, Terminal `sensors`),
  Warnung, wenn er zu heiß wird
- Hintergrundbild füllt den ganzen Bildschirm
- Echtes Vollbild (grüner Knopf oder F11)
- Glatte Fensterknöpfe, Stromsparmodus (Einstellungen → Battery & Power)
- Terminal: viel mehr Befehle, `|`, `>`, Verlauf, Tab-Ergänzung, `version`

**Apps**
- PageBird: weiches Scrollen, Menüs blenden ein, Wortzähler
- CountBird: Ausfüllkästchen wie in Excel
- Fehler behoben: schräge Linien konnten Programme einfrieren

## 0.1.0.0 — 12.12.2026

(Damals noch als „v0.1.0“, mit drei Zahlen.)

Erste Version in der Versionsverwaltung. Alles, was bis heute gebaut wurde:

- eigener 64-Bit-Kernel, startet per UEFI vom USB-Stick
- Fenster mit Glas-Look, Dock, Menüleiste oben, Mitteilungen oben rechts
- Einrichtung mit Look-Auswahl, WLAN und Tastatur-/Maus-Prüfung
- Sperrbildschirm mit Entsperr-Animation
- Terminal mit sudo, `kill` per Name, `hardware`, `ping`, `curl`, `wifi`
- Kabel-Netzwerk und WLAN (Intel AX210, aus OpenBSD übernommen)
- Browser mit HTML, CSS und ersten JavaScript-Teilen
- Geräte-Manager (Einstellungen → Devices)
- Mini-OS für Abstürze (F8 / `repair`)
- Nvidia-Treiber Stufe 1 (Karte wird erkannt)
- Office-Apps PowerBird, PageBird, CountBird zum Herunterladen

## Ältere Stände (vor 0.1.0)

Bevor es die Versionsverwaltung gab, wurde jeder Build überschrieben.
Gerettet wurden die Testbuilds aus der Testmaschine (11.12. 17:43 bis
12.12. 03:50) und die Vorgänger-Systeme TB-32, TBOS 0.1 und TOOBAD-OS PC.
Sie liegen nur im privaten Archiv. Bildschirmfotos aus der Entwicklung:
`docs/bilder/`.
