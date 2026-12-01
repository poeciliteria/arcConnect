#!/usr/bin/env sh
# Erzeugt ein selbstsigniertes Zertifikat für Tests mit dem Relay.
#
#   ./tools/make-dev-cert.sh relay.example.com     # DNS-Name
#   ./tools/make-dev-cert.sh 203.0.113.10          # oder IP-Adresse
#
# Ergebnis: relay-cert.pem (an Host und Viewer per --ca verteilen)
#           relay-key.pem  (bleibt geheim auf dem Relay-Server)
set -eu
NAME="${1:-localhost}"
case "$NAME" in
  *[!0-9.]*) SAN="DNS:$NAME" ;;
  *)         SAN="IP:$NAME" ;;
esac
openssl req -x509 -newkey rsa:3072 -sha256 -days 365 -nodes \
  -keyout relay-key.pem -out relay-cert.pem \
  -subj "/CN=$NAME" -addext "subjectAltName=$SAN"
chmod 600 relay-key.pem
echo "Fertig: relay-cert.pem und relay-key.pem für $NAME ($SAN)"
