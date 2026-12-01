#!/usr/bin/env bash
# Copyright 2026 davenonymous
# SPDX-License-Identifier: MIT
#
# Runs the end-to-end test (e2e.py) against a TF2 server in Docker: the
# public melkortf image on the host network with SourceTV, sv_lan 1 (for the
# player) and no hibernation, configured on its command line and by RCON.
# The server is removed afterwards, also when the test fails.
#
# usage: tests/e2e/run.sh <build dir>
#   environment: TF2_IMAGE (default ghcr.io/melkortf/tf2-sourcemod/i386:latest),
#                TF2_PORT (default 27015; SourceTV listens 5 above),
#                E2E_LONG_SECONDS (default 90)
set -euo pipefail

build_dir=${1:?usage: tests/e2e/run.sh <build dir>}
here=$(cd "$(dirname "$0")" && pwd)
image=${TF2_IMAGE:-ghcr.io/melkortf/tf2-sourcemod/i386:latest}
port=${TF2_PORT:-27015}
tv_port=$((port + 5))
password=tfdemo-e2e
name=tfdemo-e2e-$$

tfsourcetv=$build_dir/tfsourcetv
player_check=$build_dir/tests/tfnet_player_check
for tool in "$tfsourcetv" "$player_check"; do
	[ -x "$tool" ] || { echo "run.sh: $tool is not built (TFDEMO_BUILD_NET, tools and tests on)" >&2; exit 2; }
done

# The machine's own address: a server ignores packets from 127.0.0.1.
address=$(python3 -c 'import socket; s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.connect(("192.0.2.1", 9)); print(s.getsockname()[0])')

demos=$(mktemp -d)
chmod 777 "$demos"
cleanup() {
	docker logs "$name" > "$demos/server.log" 2>&1 || true
	docker rm -f "$name" > /dev/null 2>&1 || true
	echo "run.sh: the server's log is $demos/server.log"
}
trap cleanup EXIT

docker run -d --name "$name" --network host \
	-e RCON_PASSWORD="$password" -e PORT="$port" -e CLIENT_PORT=$((port + 1)) -e STEAM_PORT=$((port + 3)) \
	-e STV_PORT="$tv_port" -e SERVER_HOSTNAME="tfdemo e2e" -e STV_NAME="tfdemo e2e TV" \
	-v "$demos:/home/tf2/server/tf/demos" \
	"$image" +sv_pure 0 +sv_lan 1 +tv_enable 1 +tv_delay 0 +tf_allow_server_hibernation 0 +map cp_badlands \
	+maxplayers 24 > /dev/null

python3 "$here/e2e.py" --tfsourcetv "$tfsourcetv" --player-check "$player_check" --address "$address" \
	--demos "$demos" --game-port "$port" --tv-port "$tv_port" --rcon-password "$password" \
	--long-seconds "${E2E_LONG_SECONDS:-90}"
