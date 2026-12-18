#!/bin/sh
# Certbot deploy hook for a systemd LoadCredential deployment. Only restart
# an active Session listener when its certificate has actually changed.
set -eu
[ "${RENEWED_LINEAGE:-}" = /etc/letsencrypt/live/ichat.life ] || exit 0
unit=maichat-session-sync.service
systemctl is-active --quiet "$unit" || exit 0
cert="$RENEWED_LINEAGE/fullchain.pem"
key="$RENEWED_LINEAGE/privkey.pem"
openssl x509 -noout -checkend 86400 -in "$cert" >/dev/null
openssl x509 -noout -checkhost ichat.life -in "$cert" |grep -q 'does match certificate'
public=$(openssl x509 -in "$cert" -noout -pubkey)
[ -n "$public" ] && [ "$public" = "$(openssl pkey -in "$key" -pubout)" ] || exit 1
current=$(timeout 5 openssl s_client -connect 127.0.0.1:8443 -servername ichat.life -alpn maiim/1 </dev/null 2>/dev/null |
  openssl x509 -noout -fingerprint -sha256 2>/dev/null) || exit 1
[ "$current" != "$(openssl x509 -in "$cert" -noout -fingerprint -sha256)" ] || exit 0
systemctl try-restart "$unit"
