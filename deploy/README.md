# Relay in der Cloud betreiben

Diese Anleitung bringt das arcConnect-Relay auf einen kleinen Linux-Server im
Internet. Danach können sich Host und Viewer von überall verbinden, z. B. aus
zwei verschiedenen Netzen.

**Wichtig:** Ein normaler Webspace (z. B. bei dogado) reicht dafür nicht. Dort
laufen nur Webseiten und PHP. Das Relay ist aber ein Programm, das dauerhaft
läuft und einen eigenen Port braucht. Ihre **Domain** bei dogado können Sie
trotzdem verwenden: Eine Subdomain wie `relay.ihredomain.de` zeigt dann auf den
Server.

```
 Viewer ──┐                                   ┌── Host
          └──▶ relay.ihredomain.de:443 (vServer) ◀──┘
                     ▲
          DNS bei dogado: A-Eintrag "relay" → IP des vServers
```

## Was Sie brauchen

| | |
|---|---|
| **vServer** | Kleinster Linux-vServer reicht (1 CPU, 1–2 GB RAM). Betriebssystem **Ubuntu 24.04** (oder 22.04 / Debian 12), x86_64 oder ARM64. **Kostenlos:** Oracle Cloud „Always Free“ (siehe [unten](#oracle-cloud-always-free)). Sonst z. B. Hetzner Cloud CX22 (ca. 4 € im Monat). Sie brauchen Zugang per SSH mit `sudo`-Rechten. |
| **Domain** | Ihre Domain bei dogado, in der Sie einen DNS-Eintrag anlegen können. |
| **E-Mail-Adresse** | Für Let's Encrypt (Hinweise, falls ein Zertifikat abläuft). |

## Schritt 1: vServer bestellen

Für Oracle Cloud gibt es einen [eigenen Abschnitt](#oracle-cloud-always-free), danach geht es mit Schritt 2 weiter.

1. Server mit **Ubuntu 24.04** bestellen.
2. Die **IPv4-Adresse** des Servers notieren, z. B. `203.0.113.10`.
3. Prüfen, dass Sie sich anmelden können. Unter Windows geht das in PowerShell:
   ```powershell
   ssh root@203.0.113.10
   ```

## Schritt 2: DNS-Eintrag bei dogado

Im dogado-Kundenbereich bei Ihrer Domain die **DNS-Einstellungen** öffnen. Die
genaue Bezeichnung im Menü kann abweichen, meist heißt es „DNS verwalten“ oder
„DNS-Einträge“. Dort einen neuen Eintrag anlegen:

| Typ | Name / Host | Wert / Ziel | TTL |
|-----|-------------|-------------|-----|
| `A` | `relay` | IPv4-Adresse des vServers, z. B. `203.0.113.10` | Standard (z. B. 3600) |

- Damit gibt es `relay.ihredomain.de`. Den Namen `relay` können Sie frei wählen.
- **Keinen `AAAA`-Eintrag (IPv6) anlegen.** Das Relay lauscht im Moment nur auf IPv4.
- Ihre Webseite und E-Mails bei dogado bleiben unverändert, weil nur die Subdomain auf den Server zeigt.

Die Änderung braucht einige Minuten, manchmal bis zu einer Stunde. Prüfen
können Sie das unter Windows mit:

```powershell
nslookup relay.ihredomain.de
```

Wenn dort die IP des vServers erscheint, geht es weiter.

## Schritt 3: Relay installieren

Auf dem Server (per SSH angemeldet, bei Oracle als `ubuntu`, sonst meist `root`):

```bash
sudo apt-get update && sudo apt-get install -y git
git clone https://github.com/poeciliteria/arcConnect.git
cd arcConnect
sudo ./deploy/install-relay.sh relay.ihredomain.de ihre@email.de
```

Das Skript läuft einige Minuten und erledigt alles:

1. Es installiert Compiler, Boost, OpenSSL, certbot und die Firewall `ufw`.
2. Es prüft, ob der DNS-Eintrag auf diesen Server zeigt.
3. Es baut das Relay und installiert es nach `/opt/arcconnect`.
4. Es legt den Systembenutzer `arcrelay` an. Das Relay läuft nicht als root.
5. **Firewall:** Offen bleiben nur SSH (22), 80 für die Zertifikatserneuerung und der Relay-Port 443. Auf Oracle-Images ergänzt es die vorhandenen iptables-Regeln, sonst nutzt es `ufw`.
6. Es holt ein **Let's-Encrypt-Zertifikat** und richtet die automatische Erneuerung ein. Nach jeder Erneuerung startet das Relay automatisch neu.
7. Es richtet den **systemd-Dienst `arc-relay`** ein. Der startet beim Booten und nach Abstürzen automatisch.

Am Ende steht:

```
 arcConnect-Relay läuft:  relay.ihredomain.de:443
```

**Warum Port 443?** Das ist der normale HTTPS-Port und in fast jedem Firmen- und
Hotelnetz offen. Ein anderer Port geht als drittes Argument, z. B.
`./deploy/install-relay.sh relay.ihredomain.de ihre@email.de 8443`.

## Schritt 4: Windows-PCs umstellen

Auf **beiden** PCs (Host und Viewer) in
`C:\Daten\Projekte\Software\arcConnect\programm\relay.txt` die Zeile ersetzen durch:

```
relay.ihredomain.de:443
```

`--ca` ist dafür nicht nötig, denn Windows vertraut Let's-Encrypt-Zertifikaten
automatisch. `arcConnect.bat` gibt das Zertifikat nur bei `localhost` mit.

Dann mit `arcConnect.bat` starten: auf dem einen PC **1 (Host)**, auf dem anderen
**2 (Viewer)** und den Sitzungscode eingeben.

**Test über zwei Netze:** Am einfachsten verbinden Sie einen der beiden PCs
(z. B. einen Laptop) über den Hotspot Ihres Handys statt über das eigene WLAN.

## Oracle Cloud (Always Free)

Oracle bietet dauerhaft kostenlose Server an. Für das Relay reicht die
kleinste ARM-Instanz.

**Instanz anlegen** (Compute → Instances → Create instance, Region z. B. Frankfurt):

| Einstellung | Wert |
|-------------|------|
| Image | **Canonical Ubuntu 24.04** (nicht Oracle Linux) |
| Shape | **VM.Standard.A1.Flex** („Always Free-eligible“), 1 OCPU und 6 GB reichen |
| Networking | Neues VCN mit **öffentlichem Subnetz**, „Automatically assign public IPv4 address“ an |
| SSH-Keys | „Generate a key pair for me“, **Private Key herunterladen** und gut aufheben |

Nach dem Anlegen steht die **Public IP** auf der Instanzseite. Anmelden unter Windows:

```powershell
ssh -i C:\Pfad\zum\ssh-key.key ubuntu@<Public IP>
```

Meldet SSH „bad permissions“, im Explorer bei der Key-Datei unter Eigenschaften → Sicherheit alle Benutzer außer Ihrem eigenen entfernen.

**Ports in der Oracle-Firewall öffnen.** Oracle hat **zwei** Firewalls, beide müssen 80 und 443 durchlassen:

1. **Security List des VCN** (im Browser): Instanz öffnen → beim Subnetz auf den Namen klicken → *Security* bzw. *Security Lists* → „Default Security List“ → *Ingress Rules* (Eingangsregeln) → **Add Ingress Rules**. Zwei Regeln anlegen:

   | Source CIDR | IP Protocol | Destination Port Range |
   |-------------|-------------|------------------------|
   | `0.0.0.0/0` | TCP | `80` |
   | `0.0.0.0/0` | TCP | `443` |

   Die übrigen Felder bleiben leer bzw. auf Standard. Die Menünamen können je nach Konsolenversion leicht abweichen.
2. **iptables im Ubuntu-Image**: Darum kümmert sich `install-relay.sh` selbst. Es fügt Regeln für 80 und 443 vor Oracles Sperrregel ein und speichert sie dauerhaft. `ufw` wird auf Oracle bewusst **nicht** benutzt, weil es Oracles eigene Regeln stört.

**Hinweis zur DNS-Prüfung:** Das Skript meldet auf Oracle eine Warnung, dass die
IP nicht übereinstimmt. Das ist normal, denn der Server kennt nur seine interne
Adresse (NAT).

**Hinweis zu Always Free:** Oracle kann Always-Free-Instanzen stoppen, die
längere Zeit fast nichts tun. Läuft das Relay einmal nicht, starten Sie die
Instanz in der Konsole wieder. Das Relay startet dann von selbst mit.

## Betrieb

| Aufgabe | Befehl auf dem Server |
|---------|-----------------------|
| Läuft das Relay? | `systemctl status arc-relay` |
| Protokoll live ansehen | `journalctl -u arc-relay -f` |
| Neu starten | `systemctl restart arc-relay` |
| Update auf neuen Stand | `cd ~/arcConnect && git pull && sudo ./deploy/install-relay.sh relay.ihredomain.de ihre@email.de` |
| Zertifikatserneuerung testen | `certbot renew --dry-run` |

Im Protokoll stehen Verbindungen, Fehlversuche und Sperren. Sitzungscodes
erscheinen dort nur gekürzt (`482******`).

## Fehlersuche

| Meldung | Ursache und Lösung |
|---------|---------------------|
| `hat noch keinen A-Eintrag` | Der DNS-Eintrag fehlt oder ist noch nicht verbreitet. Einige Minuten warten, mit `nslookup` prüfen. |
| `Port 80 ist belegt` | Auf dem Server läuft schon ein Webserver. Mit `systemctl disable --now apache2` bzw. `nginx` beenden, falls er nicht gebraucht wird. |
| certbot: `Timeout during connect` | Port 80 ist von außen nicht erreichbar. Manche Anbieter haben zusätzlich eine Firewall im Kundenbereich, dort 80 und 443 (TCP) freigeben. Bei Oracle: Ingress Rules der Security List prüfen (siehe oben). |
| Windows: `certificate verify failed` | In `relay.txt` steht ein anderer Name als im Zertifikat, z. B. die IP-Adresse statt `relay.ihredomain.de`. Immer den Domainnamen verwenden. |
| Windows: Verbindung hängt | Port 443 in der Firewall des Anbieters freigeben, `systemctl status arc-relay` prüfen. |

## Sicherheit

- Das Relay sieht die Bild- und Eingabedaten unverschlüsselt (TLS endet am Relay). Betreiben Sie es deshalb nur auf einem Server, den nur Sie verwalten.
- Halten Sie den Server aktuell: `apt-get update && apt-get upgrade`. Ubuntu installiert Sicherheitsupdates standardmäßig automatisch (`unattended-upgrades`).
- Melden Sie sich per SSH am besten mit Schlüssel statt Passwort an.
