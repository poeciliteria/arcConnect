# arcConnect

Einfache Fernwartung zwischen zwei Windows-PCs über ein Cloud-Relay, in C++.

> **Status: Prototyp.** Bild, Maus und Tastatur funktionieren über das Relay,
> die Verbindung ist per TLS verschlüsselt und muss am ferngewarteten PC
> bestätigt werden. Für den produktiven Einsatz fehlt noch einiges, siehe
> [Grenzen](#grenzen-des-prototyps).

## Aufbau

```
 ┌──────────────┐   wss:// (TLS)   ┌──────────────┐   wss:// (TLS)   ┌──────────────┐
 │  arc-viewer  │ ───────────────▶ │  arc-relay   │ ◀─────────────── │   arc-host   │
 │  (Techniker) │  Maus, Tastatur  │ (Cloud/VPS)  │   JPEG-Bilder    │ (Kunden-PC)  │
 └──────────────┘                  └──────────────┘                  └──────────────┘
```

| Teil | Aufgabe | Plattform |
|------|---------|-----------|
| `arc-host` | Nimmt den Bildschirm per **DXGI Desktop Duplication** auf, komprimiert mit **libjpeg-turbo** und führt Eingaben per **SendInput** aus. | Windows 10/11 |
| `arc-viewer` | Win32-Fenster, zeigt die Bilder skaliert an und schickt Maus und Tastatur zurück. | Windows 10/11 |
| `arc-relay` | WebSocket-über-TLS-Server (**Boost.Beast**). Vergibt Sitzungscodes und leitet Daten zwischen Host und Viewer weiter. | Linux oder Windows |

Beide PCs bauen die Verbindung **von sich aus** zum Relay auf. Am Kunden-PC
müssen daher keine Ports freigegeben werden, und NAT oder Firewalls stören nicht.

### Ablauf einer Sitzung

1. Der Kunde startet `arc-host`. Das Relay vergibt einen zufälligen **9-stelligen Sitzungscode**, der im Konsolenfenster erscheint.
2. Der Kunde nennt dem Techniker den Code, z. B. am Telefon.
3. Der Techniker startet `arc-viewer` mit dem Code.
4. Am Kunden-PC erscheint ein Dialog: **„Verbindung zulassen?“** Erst nach „Ja“ werden Bilder gesendet und Eingaben ausgeführt.
5. Die Sitzung endet, wenn eine Seite das Fenster schließt oder der Kunde im Host-Fenster **Strg+C** drückt.

## Sicherheit

Fernwartung ohne Absicherung ist ein offenes Scheunentor. Daher ist von Anfang an eingebaut:

- **TLS 1.2+** für alle Verbindungen. Host und Viewer prüfen das Zertifikat des Relays **und** den Hostnamen. Ohne gültiges Zertifikat kommt keine Verbindung zustande.
- **Zufälliger Sitzungscode** (9 Ziffern), vom Relay erzeugt und nur gültig, solange der Host läuft.
- **Schutz gegen Durchprobieren:** Nach 5 falschen Codes wird eine IP-Adresse für 10 Minuten gesperrt.
- **Bestätigung am Host:** Jede Verbindung muss am ferngewarteten PC ausdrücklich erlaubt werden. Vorher werden weder Bilder gesendet noch Eingaben ausgeführt.
- **Ein Viewer pro Host:** Weitere Viewer werden abgewiesen, solange eine Sitzung besteht.
- Gedrückte Tasten werden bei Sitzungsende und Fokusverlust automatisch losgelassen.

Nicht enthalten (siehe [Grenzen](#grenzen-des-prototyps)): Ende-zu-Ende-Verschlüsselung. Das Relay entschlüsselt TLS und könnte die Daten theoretisch mitlesen. Betreiben Sie es deshalb nur auf einem Server, dem Sie vertrauen.

## Bauen

### Voraussetzungen (Windows)

- Visual Studio 2022 mit der Workload **„Desktopentwicklung mit C++“** (enthält CMake)
- [vcpkg](https://github.com/microsoft/vcpkg):
  ```powershell
  git clone https://github.com/microsoft/vcpkg C:\vcpkg
  C:\vcpkg\bootstrap-vcpkg.bat
  setx VCPKG_ROOT C:\vcpkg
  ```
  Danach eine **neue** Konsole öffnen, damit `VCPKG_ROOT` gesetzt ist.

  `vcpkg.json` legt die Paketversionen per `builtin-baseline` fest. Ihr vcpkg-Checkout muss diesen Commit enthalten (ggf. `git pull` im vcpkg-Ordner).

  **Achtung:** Die „Developer PowerShell for VS“ setzt `VCPKG_ROOT` auf das mit Visual Studio gelieferte vcpkg. Setzen Sie die Variable daher **nach** dem Öffnen der Dev-Shell erneut:
  ```powershell
  $env:VCPKG_ROOT = "C:\vcpkg"   # Pfad zu Ihrem vcpkg
  ```

### Host, Viewer und Relay für Windows

In der „Developer PowerShell for VS 2022“ im Projektordner:

```powershell
cmake --preset windows
cmake --build --preset windows-release
```

Beim ersten Mal lädt und baut vcpkg Boost, OpenSSL und libjpeg-turbo (das dauert einige Minuten). Die fertigen Programme liegen in `build\windows\Release\`:
`arc-host.exe`, `arc-viewer.exe`, `arc-relay.exe`. Sie sind statisch gelinkt und können einfach auf andere PCs kopiert werden.

### Auf Dirks PC (bat-Dateien)

Wie bei arcCore: `tools/windows/` enthält Kopien der Skripte.

| Datei | Liegt auf dem PC in | Zweck |
|-------|---------------------|-------|
| `arcConnect-aktualisieren.bat` | `C:\Daten\Projekte\Software\arcConnect` | Holt den Stand aus `branch.txt`, baut und legt die Programme in `programm` daneben (`-MitTests` baut und startet zusätzlich den Relay-Test) |
| `arcConnect.bat` | `C:\Daten\Projekte\Software\arcConnect` | Startmenü: Host, Viewer, lokaler Test oder nur Relay |
| `bauen.ps1` | `C:\arc\arcConnect-dev` | Eigentliches Bauskript (Bauordner mit kurzem Pfad) |

Welcher Branch gebaut wird, steht in `C:\arc\arcConnect-dev\branch.txt`. Die Relay-Adresse steht in `programm\relay.txt` (Standard `localhost:8443`). Für ein anderes Relay mit selbstsigniertem Zertifikat legen Sie dessen Zertifikat als `programm\relay-ca.pem` ab.

### Relay auf einem Linux-Server

**Für den echten Betrieb im Internet** (vServer, Let's Encrypt, systemd, Firewall, DNS bei dogado) gibt es eine eigene Anleitung mit Installationsskript: [`deploy/README.md`](deploy/README.md).

Nur bauen:

Am einfachsten mit den Systempaketen (Ubuntu/Debian):

```bash
sudo apt install build-essential cmake libboost-dev libssl-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DARC_BUILD_CLIENTS=OFF
cmake --build build -j
```

Alternativ mit vcpkg: `cmake --preset linux-relay && cmake --build --preset linux-relay`.

## Starten

### 1. Zertifikat für das Relay

**Variante A: Eigene Domain (empfohlen).** Ein Zertifikat von Let's Encrypt (z. B. mit `certbot`) wird von Windows automatisch als vertrauenswürdig erkannt. Host und Viewer brauchen dann kein `--ca`.

**Variante B: Selbstsigniert (für Tests).** Auf dem Relay-Server:

```bash
./tools/make-dev-cert.sh relay.example.com   # oder die IP-Adresse des Servers
```

Das erzeugt `relay-cert.pem` und `relay-key.pem`. Kopieren Sie **nur** `relay-cert.pem` auf Host- und Viewer-PC und geben Sie es dort mit `--ca` an. Der Schlüssel `relay-key.pem` bleibt geheim auf dem Server.

Unter Windows ist `openssl` z. B. in der Git Bash enthalten.

### 2. Relay starten (Server)

```bash
./arc-relay --cert relay-cert.pem --key relay-key.pem --port 8443
# mit Let's Encrypt:
./arc-relay --cert /etc/letsencrypt/live/relay.example.com/fullchain.pem \
            --key  /etc/letsencrypt/live/relay.example.com/privkey.pem
```

Port 8443/TCP muss in der Firewall des Servers offen sein.

### 3. Host starten (Kunden-PC)

```powershell
arc-host.exe --relay relay.example.com:8443 --ca relay-cert.pem
```

Ausgabe:

```
  Sitzungscode:  482 915 307
```

Optionen: `--fps 15` (maximale Bildrate, 1–60) und `--quality 70` (JPEG-Qualität, 10–95).

### 4. Viewer starten (Techniker-PC)

```powershell
arc-viewer.exe --relay relay.example.com:8443 --ca relay-cert.pem --code 482915307
```

Ohne `--code` fragt der Viewer den Code ab. Nachdem der Kunde den Dialog bestätigt hat, erscheint sein Bildschirm.

### Lokal ausprobieren (ein PC)

Alles auf einem Rechner, mit selbstsigniertem Zertifikat für `localhost`:

```powershell
# in der Git Bash: ./tools/make-dev-cert.sh localhost
.\arc-relay.exe --cert relay-cert.pem --key relay-key.pem
.\arc-host.exe   --relay localhost:8443 --ca relay-cert.pem     # zweite Konsole
.\arc-viewer.exe --relay localhost:8443 --ca relay-cert.pem     # dritte Konsole
```

Der Viewer zeigt dann den eigenen Bildschirm (Spiegel im Spiegel). Das ist für einen Funktionstest normal.

## Test

Für das Relay gibt es einen End-to-End-Test. Er prüft Kopplung, Weiterleitung, Abweisung eines zweiten Viewers, Trennen, Sitzungsende und die Sperre nach falschen Codes:

```bash
cmake -S . -B build -DARC_BUILD_CLIENTS=OFF -DARC_BUILD_TESTS=ON && cmake --build build -j
cd build && ../tools/make-dev-cert.sh localhost
./arc-relay --cert relay-cert.pem --key relay-key.pem --port 18443 &
./arc-relay-test --relay localhost:18443 --ca relay-cert.pem
```

Die GitHub Action unter `.github/workflows/build.yml` führt diesen Test aus und baut zusätzlich alle drei Programme für Windows.

## Protokoll

WebSocket über TLS. Die Anmeldung läuft über Textnachrichten, danach leitet das Relay Binärnachrichten unverändert weiter. Das erste Byte ist der Typ, Zahlen sind Little Endian. Details stehen in [`common/protocol.hpp`](common/protocol.hpp).

| Typ | Richtung | Inhalt |
|-----|----------|--------|
| `Frame` (1) | Host → Viewer | u16 Breite, u16 Höhe, JPEG |
| `MouseMove` (2) | Viewer → Host | u16 x, u16 y |
| `MouseButton` (3) | Viewer → Host | u8 Taste, u8 gedrückt |
| `MouseWheel` (4) | Viewer → Host | i16 Delta |
| `Key` (5) | Viewer → Host | u16 VK, u16 Scancode, u8 gedrückt, u8 erweitert |
| `FrameAck` (6) | Viewer → Host | Flusskontrolle: höchstens 2 Bilder unterwegs |
| `Accept`/`Reject` (7/8) | Host → Viewer | Ergebnis des Bestätigungsdialogs |

Die Flusskontrolle über `FrameAck` verhindert, dass sich bei langsamer Leitung Bilder stauen. Der Viewer sieht immer das neueste Bild, statt hinterherzuhinken.

## Projektstruktur

```
common/   Protokoll, Kommandozeile, WebSocket/TLS-Client (Host + Viewer)
relay/    Relay-Server
host/     Bildschirmaufnahme (capture), Eingaben (input), Hauptprogramm
viewer/   Win32-Viewer
tests/    End-to-End-Test für das Relay
tools/    Skript für Testzertifikate, tools/windows: bat-Dateien und bauen.ps1
```

## Grenzen des Prototyps

- **Nur der Hauptbildschirm** wird übertragen.
- **Mauszeiger:** Die Desktop Duplication liefert das Bild ohne Zeiger. Im Viewer sieht man den eigenen, lokalen Zeiger.
- **UAC-Abfragen, Sperrbildschirm, Strg+Alt+Entf:** Dafür müsste der Host als Windows-Dienst unter SYSTEM laufen. Während einer UAC-Abfrage friert das Bild ein und läuft danach weiter.
- **Windows-Taste und Alt+Tab** wirken auf den Viewer-PC, nicht auf den Host. Dafür bräuchte es einen Low-Level-Tastaturhook.
- **Bandbreite:** Es wird bei jeder Änderung das ganze Bild als JPEG gesendet. Bei Full HD sind das ca. 100 bis 300 kB pro Bild. Nächste Schritte wären „nur geänderte Bereiche“ (`GetFrameDirtyRects`) oder H.264.
- **Keine Ende-zu-Ende-Verschlüsselung:** Das Relay sieht die Daten im Klartext.
- **Keine Benutzerkonten:** Wer Relay-Adresse und Code kennt und am Host bestätigt wird, bekommt Zugriff. Für mehr Schutz fehlen noch eine Anmeldung am Relay und ein Protokoll der Sitzungen.
- Keine Zwischenablage, keine Dateiübertragung, kein Ton.
