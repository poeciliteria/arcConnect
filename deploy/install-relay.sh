#!/usr/bin/env bash
# Installiert das arcConnect-Relay auf einem frischen Linux-vServer
# (Ubuntu 22.04/24.04 oder Debian 12).
#
#   git clone https://github.com/poeciliteria/arcConnect.git
#   cd arcConnect
#   sudo ./deploy/install-relay.sh relay.meinedomain.de meine@email.de [port]
#
# Was das Skript macht:
#   1. Pakete installieren (Compiler, Boost, OpenSSL, certbot, ufw)
#   2. Relay bauen und nach /opt/arcconnect installieren
#   3. Systembenutzer "arcrelay" anlegen (ohne Anmeldung)
#   4. Firewall: nur SSH, 80 (Zertifikat) und der Relay-Port
#   5. Let's-Encrypt-Zertifikat holen, automatische Erneuerung einrichten
#   6. systemd-Dienst "arc-relay" einrichten und starten
#
# Das Skript kann gefahrlos erneut ausgeführt werden, z. B. für ein Update
# nach "git pull".
set -euo pipefail

DOMAIN="${1:-}"
EMAIL="${2:-}"
PORT="${3:-443}"

if [[ -z "$DOMAIN" || -z "$EMAIL" ]]; then
    echo "Aufruf: sudo $0 <domain> <email> [port]"
    echo "Beispiel: sudo $0 relay.meinedomain.de meine@email.de 443"
    exit 1
fi
if [[ $EUID -ne 0 ]]; then
    echo "Bitte mit sudo ausführen."
    exit 1
fi
if ! [[ "$PORT" =~ ^[0-9]+$ ]] || (( PORT < 1 || PORT > 65535 )); then
    echo "Ungültiger Port: $PORT"
    exit 1
fi
if [[ "$PORT" == "80" ]]; then
    echo "Port 80 wird für die Zertifikatserneuerung gebraucht. Bitte 443 oder 8443 nehmen."
    exit 1
fi

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PREFIX=/opt/arcconnect
CONF=/etc/arcconnect

step() { echo; echo "==> $*"; }

# --- 1. Pakete ----------------------------------------------------------------
step "Pakete installieren"
export DEBIAN_FRONTEND=noninteractive
apt-get update -q
apt-get install -y -q build-essential cmake libboost-dev libssl-dev certbot ufw dnsutils

# --- 2. DNS prüfen ----------------------------------------------------------------
step "DNS-Eintrag für $DOMAIN prüfen"
SERVER_IPS="$(hostname -I)"
DNS_IP="$(dig +short A "$DOMAIN" | tail -n1)"
if [[ -z "$DNS_IP" ]]; then
    echo "FEHLER: $DOMAIN hat noch keinen A-Eintrag. Bitte zuerst den DNS-Eintrag anlegen"
    echo "(siehe deploy/README.md) und nach einigen Minuten erneut versuchen."
    exit 1
fi
if ! grep -qw "$DNS_IP" <<<"$SERVER_IPS"; then
    echo "WARNUNG: $DOMAIN zeigt auf $DNS_IP, dieser Server hat aber: $SERVER_IPS"
    echo "Bei manchen Anbietern ist das normal (NAT). Wenn das Zertifikat gleich"
    echo "fehlschlägt, stimmt der DNS-Eintrag nicht."
fi

# --- 3. Relay bauen -----------------------------------------------------------------
step "Relay bauen"
BUILD_DIR="$(mktemp -d)"
trap 'rm -rf "$BUILD_DIR"' EXIT
cmake -S "$REPO_DIR" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release -DARC_BUILD_CLIENTS=OFF \
      -DCMAKE_INSTALL_PREFIX="$PREFIX"
cmake --build "$BUILD_DIR" -j"$(nproc)"
cmake --install "$BUILD_DIR"

# --- 4. Benutzer und Konfiguration ----------------------------------------------
step "Benutzer und Konfiguration"
id arcrelay &>/dev/null || useradd --system --no-create-home --shell /usr/sbin/nologin arcrelay
install -d -m 750 -o root -g arcrelay "$CONF"
echo "ARC_PORT=$PORT" > "$CONF/relay.env"
echo "ARC_DOMAIN=$DOMAIN" >> "$CONF/relay.env"

# --- 5. Firewall --------------------------------------------------------------------
step "Firewall einrichten"
ufw allow OpenSSH >/dev/null
ufw allow 80/tcp comment 'Lets Encrypt' >/dev/null
ufw allow "$PORT/tcp" comment 'arcConnect Relay' >/dev/null
ufw --force enable
ufw status

# --- 6. Zertifikat ------------------------------------------------------------------
step "Let's-Encrypt-Zertifikat holen"
# Kopiert das Zertifikat nach jeder Erneuerung dorthin, wo der Dienst es lesen
# darf, und startet das Relay neu.
HOOK=/etc/letsencrypt/renewal-hooks/deploy/arcconnect.sh
install -d /etc/letsencrypt/renewal-hooks/deploy
cat > "$HOOK" <<HOOKEOF
#!/bin/sh
set -e
LIVE=/etc/letsencrypt/live/$DOMAIN
install -m 640 -o root -g arcrelay "\$LIVE/fullchain.pem" $CONF/fullchain.pem
install -m 640 -o root -g arcrelay "\$LIVE/privkey.pem"   $CONF/privkey.pem
systemctl try-restart arc-relay.service || true
HOOKEOF
chmod 755 "$HOOK"

# Ein anderer Dienst auf Port 80 (z. B. ein vorinstallierter Webserver) würde
# certbot --standalone blockieren.
if ss -ltn 'sport = :80' | grep -q LISTEN; then
    echo "FEHLER: Port 80 ist belegt:"
    ss -ltnp 'sport = :80'
    echo "Bitte den Dienst beenden (z. B. 'systemctl disable --now apache2') und erneut starten."
    exit 1
fi
certbot certonly --standalone --non-interactive --agree-tos -m "$EMAIL" -d "$DOMAIN" --keep-until-expiring
RENEWED_LINEAGE="/etc/letsencrypt/live/$DOMAIN" "$HOOK"

# --- 7. Dienst ----------------------------------------------------------------------
step "Dienst einrichten und starten"
install -m 644 "$REPO_DIR/deploy/arc-relay.service" /etc/systemd/system/arc-relay.service
systemctl daemon-reload
systemctl enable arc-relay.service >/dev/null
systemctl restart arc-relay.service
sleep 2
if systemctl is-active --quiet arc-relay.service; then
    echo
    echo "================================================================"
    echo " arcConnect-Relay läuft:  $DOMAIN:$PORT"
    echo
    echo " Auf den Windows-PCs in programm\\relay.txt eintragen:"
    echo "     $DOMAIN:$PORT"
    echo
    echo " Protokoll ansehen:  journalctl -u arc-relay -f"
    echo "================================================================"
else
    echo "FEHLER: Der Dienst läuft nicht. Details:"
    journalctl -u arc-relay -n 30 --no-pager
    exit 1
fi
