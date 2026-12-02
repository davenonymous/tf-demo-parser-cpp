# The tfsourcetv tool

`tfsourcetv` watches a Team Fortress 2 server's SourceTV as a spectator and prints what it is sent, as JSON
lines: the steps of the connection, and the sources you subscribe to, such as entities in every frame, game
events or the chat. It is made for tests and scripts that need to see what a spectator sees: whether an
entity is where a plugin put it, which events a match fires, what the server answers to a command.

It is built on [libtfnet](cpp/network.md), and comes with every release archive and source build next to
`tfdemo` (see [installation.md](installation.md)).

## Contents

- [Synopsis](#synopsis)
- [What the server must allow](#what-the-server-must-allow)
- [Options](#options)
- [Commands](#commands)
- [Output](#output)
- [Exit codes](#exit-codes)
- [Recipes](#recipes)

## Synopsis

```
tfsourcetv <host:port> --tables <demo.dem> [options] [command...]
```

The address is SourceTV's port (`tv_port`, 27020 by default), not the game port. The demo gives the send
tables: SourceTV sends none and refuses a client whose tables differ from its own, so the demo must come
from the same server build. Any SourceTV demo the server recorded works (`tv_record`):

```sh
$ tfsourcetv 172.24.140.73:28020 --tables badlands.dem --seconds 3 --entity 2 --prop m_iHealth --prop m_iTeamNum
{"type":"connected","address":"172.24.140.73:28020","version":"11278981"}
{"type":"server_info","map":"cp_badlands","host_name":"SourceTV Cameras test TV","server_count":2,"max_clients":25,"tick_interval":0.0149999997,"os":"l"}
{"type":"in_game","tick":77849}
{"type":"frame","tick":77849,"entities":{"2":{"class":"CTFPlayer","serial":801,"props":{"m_iHealth":115,"m_iTeamNum":3},"simulation_tick":77853}}}
{"type":"frame","tick":77869,"entities":{"2":{"class":"CTFPlayer","serial":801,"props":{"m_iHealth":121,"m_iTeamNum":3},"simulation_tick":77873}}}
...
{"type":"end","reason":"seconds","stats":{"packets_received":178,"bytes_received":176115,"packets_sent":199,"bytes_sent":3616,"packets_lost":0,"packets_dropped":0,"reliable_transfers":5,"entity_frames":9,"level_changes":0,"seconds":3.004}}
```

## What the server must allow

- **Not loopback.** A server ignores packets from 127.0.0.1. Use the machine's own address, such as the WSL
  interface address (`ip -4 addr show eth0`) or the host's LAN address.
- **SourceTV on.** `tv_enable 1` before the map loads, and a free slot (`tv_maxclients`). A `tv_password`
  is not supported.
- **Time for the first frames.** SourceTV sends frames `tv_delay` seconds late, and the signon data (about
  140 KB) arrives at `tv_maxrate`: at its default of 8000 bytes a second that takes about 18 seconds.
  `tv_maxrate 0` removes the limit on a test server.

The version tfsourcetv connects with is the one the server tells in its server query (A2S_INFO); `--version`
gives it when the server does not answer queries.

## Options

| Option | Meaning |
|---|---|
| `--tables DEMO` | The send tables of the server's build, from a demo it recorded. Required. |
| `--seconds N` | End after N seconds (fractions allowed). Without it, the session runs until `quit`, the end of stdin, the server or a signal ends it. |
| `--stdin` | Also read commands from stdin, one per line. The end of stdin ends the session once every command read ran and the delay of the last one ran out, so a trailing `wait:` runs to its end. |
| `--document` | Print one JSON document when the session ends instead of JSON lines (see [Output](#output)). |
| `--name NAME` | The spectator's name, `tfsourcetv` by default. |
| `--version VERSION` | The game version to connect with; asked of the server by default. |
| `--timeout N` | Seconds the server may stay silent before the session ends, 30 by default. During a signon, also after a level change, the server may stay silent for 300 seconds at least, as the game's client allows. |
| `--user-info NAME=VALUE` | A client cvar sent to the server, such as `cl_interp=0.1` (repeatable). The defaults are `rate 1048576`, `cl_updaterate 66`, `cl_cmdrate 66`, `cl_interp_ratio 2` and `cl_interp 0`. |

Seconds (`--seconds`, `--timeout`, `--stats` and `stats N`) are numbers from 0.001 (one millisecond) to
86400 (24 hours); anything else, such as `0`, `inf` or `nan`, is a usage error.

Subscriptions choose what is reported. Nothing is reported unless subscribed to; each can also be changed
during the session with `subscribe:` and `unsubscribe:` (see [Commands](#commands)).

| Option | Reports |
|---|---|
| `--entity E` | Entity E in every frame (`frame`): an entity index, or a class name for every entity of that class (repeatable). `self` is refused: a spectator has no entity of its own. |
| `--prop P` | The properties reported of each entity, by name (`m_vecOrigin`) or table and name (`DT_BaseEntity.m_vecOrigin`), repeatable. `m_vecOrigin`, `m_angRotation` and `m_flSimulationTime` when none is given. |
| `--events` | Every game event (`event`). |
| `--event NAME` | The game events of this name (repeatable). |
| `--user-messages` | Every user message (`user_message`). |
| `--chat` | The chat lines (`chat`). |
| `--menus` | Menus (`menu`), once all their parts arrived. |
| `--convars` | Cvars the server sets on the client (`convars`), such as `tv_transmitall`. |
| `--prints` | The server's console text (`print`): the answers to `raw:` commands. |
| `--stats N` | The connection's statistics every N seconds (`stats`). |

## Commands

Commands are given as arguments after the options, and with `--stdin` as lines on stdin. They run in order
once the spectator is in game, each reported as a `command` line once it ran. A line on stdin that is no
command (also one with a NUL) is reported as an `error` line and skipped, and so is a command the connection
refuses: `unsubscribe:event NAME` while subscribed to every event (`--events`), since one event cannot be
taken out of all of them; `unsubscribe:events` and then `subscribe:event NAME` for each wanted one does it.
The session goes on either way.

| Command | Effect |
|---|---|
| `say:TEXT` | Says TEXT in SourceTV's chat. |
| `raw:COMMAND` | Runs a console command on the server as this client, such as `raw:status`. |
| `wait:MS` | Runs the next command MS milliseconds later, MS a whole number from 0 to 86400000 (24 hours). |
| `dump:FILE` | Writes every entity to FILE as [`tfdemo entities`](cli.md#tfdemo-entities) prints them; `tick` and `server_tick` are both the server tick. The `command` line tells how many entities were written, -1 when the file could not be written. |
| `subscribe:SOURCE` | Subscribes to a source: `entity E`, `prop P`, `events`, `event NAME`, `user-messages`, `chat`, `menus`, `convars`, `prints`, `stats N`. |
| `unsubscribe:SOURCE` | Ends a subscription, named as for `subscribe:` (`stats` without its number). |
| `quit` | Ends the session. |

## Output

Every line is one JSON object with a `type`. Ticks are server ticks. The last line is always `end`, also when
the connection failed. [docs/schema/tfsourcetv.schema.json](schema/tfsourcetv.schema.json) describes every
line, and the document of `--document`.

| `type` | When | Members |
|---|---|---|
| `connected` | The handshake is done. | `address`, `version` |
| `server_info` | A signon starts, also after a level change. | `map`, `host_name`, `server_count`, `max_clients`, `tick_interval`, `os` |
| `in_game` | The signon is complete; frames arrive. | `tick` |
| `level_change` | The server changes the level. The signon runs again on the same connection and ends with another `in_game`. | |
| `disconnected` | The connection ended. | `cause` (`server`, `timeout`, `error`, `local`), `reason` |
| `frame` | A frame was applied, with entities subscribed. | `tick`; `entities` by index: an object with `class`, `serial`, `props` and, for classes that have it, `simulation_tick`; `null` for an entity selected by index that does not exist or is out of the PVS (culled). |
| `event` | A game event. | `tick`, `name`, `values` by key |
| `user_message` | A user message. | `tick`, then the members of [`tfdemo usermessages`](cli.md#tfdemo-usermessages) |
| `chat` | A chat line. | `tick`, `kind` (`chat`, `plain`, `notice`), `token` (the `TF_Chat_*` token of a `chat` line, such as `TF_Chat_All`, else empty), `client`, `sender`, `text` |
| `menu` | A menu. | `tick`, `text`, `keys` (the number keys that choose an item), `display_seconds` (-1: until chosen), `items` |
| `convars` | The server set cvars. | `tick`, `convars` by name |
| `print` | Console text. | `tick`, `text` |
| `stats` | The statistics. | `stats` |
| `command` | A command ran. | `command`; `entities` for `dump:` |
| `error` | A line of stdin is no command, or the connection refused a command. | `message` |
| `end` | The session ended. | `reason` (see [Exit codes](#exit-codes)), `message` when it failed, `stats` once connected |

A menu's `items` are the lines of its text that start with a key, as SourceMod's menus write them, in order:
each with its `key` (1 to 9, 0 for the tenth), its `text` after the key and whether it is `selectable` (its
key is one of `keys`).

`simulation_tick` is the server tick of the entity's `m_flSimulationTime`, decoded as the game's client does.
The raw property counts only the last 256 ticks. Property values are written as `tfdemo` writes them: numbers,
arrays of two or three floats for vectors, strings, arrays, and `null` for a property never sent. A float that
is not finite, of a property, an event value or the server info's `tick_interval`, is `null`.

The statistics count packets received and sent with their bytes, packets lost on the way (gaps in the
server's numbering), packets dropped (stale, corrupted or not of this connection), reliable message blocks,
entity frames, level changes, and the seconds since the connection.

With `--document` the output is one object, printed when the session ends: `reports`, the array of every line
but the last, and `end`, the last line.

## Exit codes

| Code | `end` reason | Meaning |
|---|---|---|
| 0 | `seconds` | `--seconds` ran out. |
| 1 | `error` | The connection failed or broke: no answer, refused, a wrong demo, data that cannot be read. `message` says why; stderr too. |
| 2 | | A usage error: an unknown option, a command that is none, no `--tables`, seconds out of range. |
| 3 | `quit` | The `quit` command. |
| 4 | `stdin` | stdin ended (`--stdin`) and its commands ran. |
| 5 | `disconnected` | The server disconnected the spectator. |
| 6 | `timeout` | The server went silent for `--timeout` seconds (300 at least during a signon). |
| 130 | `signal` | SIGINT or SIGTERM. |

tfsourcetv disconnects from the server before it ends, whatever the reason.

## Recipes

Follow an entity's position, for example one a plugin moves, and check it with jq:

```sh
tfsourcetv 192.168.1.10:27020 --tables server.dem --seconds 10 --entity 123 --prop m_vecOrigin \
  | jq -c 'select(.type == "frame") | [.tick, .entities["123"].props.m_vecOrigin]'
```

A player's position is not in `DT_BaseEntity.m_vecOrigin`, which players do not send: x and y are in
`DT_TFNonLocalPlayerExclusive.m_vecOrigin` (a spectator sees every player as another player; a player's own
entity has them in `DT_TFLocalPlayerExclusive.m_vecOrigin`, see [tfplayer.md](tfplayer.md)), and z is apart,
in `m_vecOrigin[2]` of the same table. Ask for them by their table, since the bare names are in both:

```sh
$ tfsourcetv 172.24.140.73:27320 --tables badlands.dem --seconds 3 --entity 2 \
    --prop DT_TFNonLocalPlayerExclusive.m_vecOrigin --prop 'DT_TFNonLocalPlayerExclusive.m_vecOrigin[2]' \
  | jq -c 'select(.type == "frame") | [.tick, .entities["2"].props]' | head -3
[5236,{"DT_TFNonLocalPlayerExclusive.m_vecOrigin":[-666.75,-1713],"DT_TFNonLocalPlayerExclusive.m_vecOrigin[2]":-28.75}]
[5248,{"DT_TFNonLocalPlayerExclusive.m_vecOrigin":[-643.875,-1661.25],"DT_TFNonLocalPlayerExclusive.m_vecOrigin[2]":-28.5}]
[5252,{"DT_TFNonLocalPlayerExclusive.m_vecOrigin":[-641.75,-1642.25],"DT_TFNonLocalPlayerExclusive.m_vecOrigin[2]":-28.625}]
```

Drive a session from a test: start it with `--stdin`, wait for the `in_game` line, then write commands as the
test needs them.

```python
import json, subprocess
spectator = subprocess.Popen(["tfsourcetv", "192.168.1.10:27020", "--tables", "server.dem", "--stdin", "--prints"],
	stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
for line in spectator.stdout:
	report = json.loads(line)
	if report["type"] == "in_game":
		spectator.stdin.write("raw:status\nwait:1000\nquit\n")
		spectator.stdin.flush()
	elif report["type"] == "print":
		print(report["text"], end="")
```

Count a match's kills by weapon:

```sh
tfsourcetv 192.168.1.10:27020 --tables server.dem --seconds 600 --event player_death \
  | jq -r 'select(.type == "event") | .values.weapon' | sort | uniq -c | sort -rn
```
