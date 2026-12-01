#!/usr/bin/env bash
# Installiert das arcConnect-Relay auf einem frischen Linux-vServer
# (Ubuntu 22.04/24.04 oder Debian 12).
#
#   git clone https://github.com/poeciliteria/arcConnect.git
#   cd arcConnect
#   sudo ./deploy/install-relay.sh relay.meinedomain.de meine@email.de [port]
#
# Was das Skript macht:
#   1. Pakete installieren (Compiler, Boost, OpenSSL, certbot, ggf. ufw)
#      Läuft auf x86_64 und ARM64 (z. B. Oracle Cloud Always Free, Ampere A1).
#   2. Relay bauen und nach /opt/arcconnect installieren
#   3. Systembenutzer "arcrelay" anlegen (ohne Anmeldung)
#   4. Firewall: nur SSH, 80 (Zertifikat) und der Relay-Port
#      (ufw, bzw. auf Oracle-Cloud-Images die vorhandenen iptables-Regeln)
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
apt-get install -y -q build-essential cmake libboost-dev libssl-dev certbot dnsutils

# Oracle-Cloud-Images bringen eigene iptables-Regeln mit (netfilter-persistent),
# die alles außer SSH ablehnen. Dort KEIN ufw installieren: das würde
# iptables-persistent entfernen und Oracles Pflichtregeln für den Metadaten-
# dienst durcheinanderbringen. Stattdessen werden die Ports dort direkt
# freigegeben.
ORACLE_IPTABLES=0
if [[ -f /etc/iptables/rules.v4 ]] && grep -q -- '-j REJECT' /etc/iptables/rules.v4 \
   && dpkg -s netfilter-persistent &>/dev/null; then
    ORACLE_IPTABLES=1
    echo "Vorkonfiguriertes iptables gefunden (z. B. Oracle Cloud): ufw wird nicht verwendet."
else
    apt-get install -y -q ufw
fi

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
    echo "Bei Oracle Cloud und anderen Anbietern mit NAT ist das normal. Wenn das Zertifikat gleich"
    echo "fehlschlägt, stimmt der DNS-Eintrag nicht."
fi

# --- 3. Relay bauen -----------------------------------------------------------------
step "Relay bauen"
# Kleine Instanzen (z. B. Oracle E2.1.Micro mit 1 GB RAM) brauchen zum
# Kompilieren etwas Auslagerungsspeicher.
MEM_MB=$(awk '/MemTotal/ {print int($2/1024)}' /proc/meminfo)
if (( MEM_MB < 1800 )) && ! swapon --show | grep -q .; then
    echo "Wenig Arbeitsspeicher (${MEM_MB} MB): lege 2 GB Auslagerungsdatei /swapfile an."
    fallocate -l 2G /swapfile || dd if=/dev/zero of=/swapfile bs=1M count=2048
    chmod 600 /swapfile
    mkswap /swapfile >/dev/null
    swapon /swapfile
    grep -q '^/swapfile ' /etc/fstab || echo '/swapfile none swap sw 0 0' >> /etc/fstab
fi
JOBS=$(( MEM_MB < 1800 ? 1 : $(nproc) ))
BUILD_DIR="$(mktemp -d)"
trap 'rm -rf "$BUILD_DIR"' EXIT
cmake -S "$REPO_DIR" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release -DARC_BUILD_CLIENTS=OFF \
      -DCMAKE_INSTALL_PREFIX="$PREFIX"
cmake --build "$BUILD_DIR" -j"$JOBS"
cmake --install "$BUILD_DIR"

# --- 4. Benutzer und Konfiguration ----------------------------------------------
step "Benutzer und Konfiguration"
id arcrelay &>/dev/null || useradd --system --no-create-home --shell /usr/sbin/nologin arcrelay
install -d -m 750 -o root -g arcrelay "$CONF"
echo "ARC_PORT=$PORT" > "$CONF/relay.env"
echo "ARC_DOMAIN=$DOMAIN" >> "$CONF/relay.env"

# --- 5. Firewall --------------------------------------------------------------------
step "Firewall einrichten"
if [[ $ORACLE_IPTABLES == 1 ]]; then
    for p in 80 "$PORT"; do
        # vor der REJECT-Regel einfügen, nur wenn noch nicht vorhanden
        if ! iptables -C INPUT -p tcp -m state --state NEW --dport "$p" -j ACCEPT 2>/dev/null; then
            REJECT_LINE="$(iptables -L INPUT --line-numbers -n | awk '$2=="REJECT"{print $1; exit}')"
            if [[ -n "$REJECT_LINE" ]]; then
                iptables -I INPUT "$REJECT_LINE" -p tcp -m state --state NEW --dport "$p" -j ACCEPT
            else
                iptables -A INPUT -p tcp -m state --state NEW --dport "$p" -j ACCEPT
            fi
        fi
    done
    netfilter-persistent save
    iptables -L INPUT -n --line-numbers
    echo
    echo "HINWEIS Oracle Cloud: Die Ports 80 und $PORT muessen ZUSAETZLICH in der"
    echo "Security List des VCN freigegeben sein (siehe deploy/README.md)."
else
    ufw allow OpenSSH >/dev/null
    ufw allow 80/tcp comment 'Lets Encrypt' >/dev/null
    ufw allow "$PORT/tcp" comment 'arcConnect Relay' >/dev/null
    ufw --force enable
    ufw status
fi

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
