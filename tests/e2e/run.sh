#!/usr/bin/env bash
# Copyright 2026 davenonymous
# SPDX-License-Identifier: MIT
#
# Runs the end-to-end test (e2e.py) against TF2 servers in Docker: the
# public melkortf image on the host network, once with SourceTV, sv_lan 1
# (for the player), no hibernation and a SourceMod admin by name and
# password (admins_simple.ini), configured on its command line and by RCON;
# once on sv_lan 0, which the player must refuse. The servers and the
# directory of admins_simple.ini are removed afterwards, also when the test
# fails; the servers' logs are kept.
#
# usage: tests/e2e/run.sh <build dir>
#   environment: TF2_IMAGE (default ghcr.io/melkortf/tf2-sourcemod/i386:latest),
#                TF2_PORT (default 27015; SourceTV listens 5 above),
#                TF2_LAN0_PORT (default TF2_PORT + 100; the sv_lan 0 server),
#                E2E_LONG_SECONDS (default 90)
set -euo pipefail

build_dir=${1:?usage: tests/e2e/run.sh <build dir>}
here=$(cd "$(dirname "$0")" && pwd)
image=${TF2_IMAGE:-ghcr.io/melkortf/tf2-sourcemod/i386:latest}
port=${TF2_PORT:-27015}
tv_port=$((port + 5))
lan0_port=${TF2_LAN0_PORT:-$((port + 100))}
password=tfdemo-e2e
admin_password=tfdemo-e2e-admin
name=tfdemo-e2e-$$
lan0_name=tfdemo-e2e-lan0-$$

tfsourcetv=$build_dir/tfsourcetv
tfplayer=$build_dir/tfplayer
for tool in "$tfsourcetv" "$tfplayer"; do
	[ -x "$tool" ] || { echo "run.sh: $tool is not built (TFDEMO_BUILD_NET, tools and tests on)" >&2; exit 2; }
done

# The machine's own address: a server ignores packets from 127.0.0.1.
address=$(python3 -c 'import socket; s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.connect(("192.0.2.1", 9)); print(s.getsockname()[0])')

demos=$(mktemp -d)
chmod 777 "$demos"
# The server's SourceMod configs, with the admin password: removed at the end.
configs=""
cleanup() {
	docker logs "$name" > "$demos/server.log" 2>&1 || true
	docker logs "$lan0_name" > "$demos/server-lan0.log" 2>&1 || true
	docker rm -f "$name" "$lan0_name" > /dev/null 2>&1 || true
	if [ -n "$configs" ]; then
		rm -rf "$configs"
	fi
	echo "run.sh: the servers' logs are $demos/server.log and $demos/server-lan0.log"
}
trap cleanup EXIT

# The admin of the admin menu check: by name, with a password (immunity 99,
# root). SourceMod reads the password from the client cvar e2e.py sets as
# its PassInfoVar.
configs=$(mktemp -d)
printf '"tfplayer-admin" "99:z" "%s"\n' "$admin_password" > "$configs/admins_simple.ini"
chmod 755 "$configs"
chmod 644 "$configs/admins_simple.ini"

docker run -d --name "$name" --network host \
	-e RCON_PASSWORD="$password" -e PORT="$port" -e CLIENT_PORT=$((port + 1)) -e STEAM_PORT=$((port + 3)) \
	-e STV_PORT="$tv_port" -e SERVER_HOSTNAME="tfdemo e2e" -e STV_NAME="tfdemo e2e TV" \
	-v "$demos:/home/tf2/server/tf/demos" \
	-v "$configs/admins_simple.ini:/home/tf2/server/tf/addons/sourcemod/configs/admins_simple.ini:ro" \
	"$image" +sv_pure 0 +sv_lan 1 +tv_enable 1 +tv_delay 0 +tf_allow_server_hibernation 0 +map cp_badlands \
	+maxplayers 24 > /dev/null

# A server that authenticates with Steam: the player must not join it.
docker run -d --name "$lan0_name" --network host \
	-e RCON_PASSWORD="$password" -e PORT="$lan0_port" -e CLIENT_PORT=$((lan0_port + 1)) \
	-e STEAM_PORT=$((lan0_port + 3)) -e STV_PORT=$((lan0_port + 5)) -e SERVER_HOSTNAME="tfdemo e2e lan0" \
	"$image" +sv_lan 0 +tv_enable 0 +map cp_badlands +maxplayers 24 > /dev/null

python3 "$here/e2e.py" --tfsourcetv "$tfsourcetv" --tfplayer "$tfplayer" --address "$address" \
	--demos "$demos" --game-port "$port" --tv-port "$tv_port" --lan0-port "$lan0_port" \
	--rcon-password "$password" --admin-password "$admin_password" --long-seconds "${E2E_LONG_SECONDS:-90}"
