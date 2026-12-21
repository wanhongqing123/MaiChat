#!/usr/bin/env bash
# First install only. Never rotate a live secret or take over another listener.
set -euo pipefail
umask 077
cd "$(dirname "$0")"
private=$1
public=$2
python3 - "$private" "$public" <<'PY'
import ipaddress, sys
local, external = map(ipaddress.IPv4Address, sys.argv[1:])
if not local.is_private or not external.is_global:
    raise SystemExit("Expected private and public IPv4 addresses")
PY
ip -4 -o address show | awk '{print $4}' | cut -d/ -f1 | grep -Fxq "$private"
test ! -e /etc/maichat-turn
test ! -e /etc/systemd/system/maichat-turn.service
test -x /opt/maichat/rtc/4.19.2/turnserver
if ss -H -lntu 'sport = :3478' | grep -q .; then exit 1; fi
if ! id maichat-turn >/dev/null 2>&1; then
    useradd -r -U -d /run/maichat-turn -s /sbin/nologin maichat-turn
fi
install -d -m0750 -g maichat-turn /etc/maichat-turn
conf=/etc/maichat-turn/turnserver.conf
sed -e "s/@PRIVATE@/$private/g" -e "s/@PUBLIC@/$public/g" turnserver.conf.in > "$conf"
printf 'static-auth-secret=' >> "$conf"
openssl rand -hex 32 >> "$conf"
chgrp maichat-turn "$conf"
chmod 0640 "$conf"
install -m0644 maichat-turn.service /etc/systemd/system/
systemctl daemon-reload
systemctl start maichat-turn
sleep 2
systemctl is-active --quiet maichat-turn
ss -H -lnut 'sport = :3478' | awk '{print $1}' | sort -u | grep -qx tcp
ss -H -lnut 'sport = :3478' | awk '{print $1}' | sort -u | grep -qx udp
systemctl enable maichat-turn
