# The tfplayer tool

`tfplayer` joins a Team Fortress 2 server as a headless player and prints what it is sent, as JSON lines: the
steps of the connection, the sources you subscribe to, and the controls it holds. It picks a team and a class,
holds buttons, looks around, moves, selects weapons, chooses menu items, runs console commands, answers the
server's cvar queries as you tell it and can fall silent. It is made for tests of servers and plugins that need
a real player: whether a plugin's menu offers the right items, what happens to a player who walks into a
trigger, how a plugin treats a client that stops answering.

It is built on [libtfnet](cpp/network.md), shares its options, subscriptions, output and exit codes with
[tfsourcetv](tfsourcetv.md), and comes with every release archive and source build next to `tfdemo` (see
[installation.md](installation.md)). It only joins servers on `sv_lan 1`: its Steam ticket is made up.

## Contents

- [Synopsis](#synopsis)
- [What the server must allow](#what-the-server-must-allow)
- [Options](#options)
- [Commands](#commands)
- [Output](#output)
- [Exit codes](#exit-codes)
- Recipes: [get the send tables](#get-the-send-tables), [drive a player from a test](#drive-a-player-from-a-test),
  [read what the server answers in chat](#read-what-the-server-answers-in-chat),
  [become a SourceMod admin without plugins](#become-a-sourcemod-admin-without-plugins),
  [follow a player's position](#follow-a-players-position),
  [make the server time the player out](#make-the-server-time-the-player-out)

## Synopsis

```
tfplayer <host:port> --tables <demo.dem> [options] [command...]
```

The address is the game port (27015 by default). The demo gives the send tables: a client sends their CRC, and
a server whose tables differ refuses it, so the demo must come from the same server build. Any SourceTV demo
the server recorded works (`tv_record`). Without `--seconds` the session runs until `quit`, the end of stdin
(with `--stdin`), the server or a signal ends it.

```sh
$ tfplayer 172.24.140.73:27315 --tables badlands.dem --team red --class soldier --entity self \
    --prop DT_TFLocalPlayerExclusive.m_vecOrigin --prop m_iHealth wait:5000 hold:forward:1000 quit
{"type":"connected","address":"172.24.140.73:27315","version":"11278981"}
{"type":"server_info","map":"cp_badlands","host_name":"tfplayer docs","server_count":1,"max_clients":25,"tick_interval":0.0149999997,"os":"l"}
{"type":"in_game","tick":1750}
{"type":"command","command":"raw:jointeam red"}
{"type":"command","command":"raw:joinclass soldier"}
{"type":"frame","tick":1750,"entities":{"8":{"class":"CTFPlayer","serial":721,"props":{"DT_TFLocalPlayerExclusive.m_vecOrigin":[365.570007,-641.398987],"m_iHealth":1},"simulation_tick":1750}}}
{"type":"command","command":"wait:5000"}
...
{"type":"frame","tick":1777,"entities":{"8":{"class":"CTFPlayer","serial":721,"props":{"DT_TFLocalPlayerExclusive.m_vecOrigin":[672,4512],"m_iHealth":200},"simulation_tick":1777}}}
...
{"type":"controls","buttons":["forward"],"button_bits":8,"pitch":0,"yaw":0,"movement":null}
{"type":"command","command":"hold:forward:1000"}
...
{"type":"frame","tick":2152,"entities":{"8":{"class":"CTFPlayer","serial":721,"props":{"DT_TFLocalPlayerExclusive.m_vecOrigin":[879.236267,4512],"m_iHealth":200},"simulation_tick":2154}}}
...
{"type":"controls","buttons":[],"button_bits":0,"pitch":0,"yaw":0,"movement":null}
{"type":"end","reason":"quit","stats":{"packets_received":555,"bytes_received":205080,"packets_sent":552,"bytes_sent":20206,"packets_lost":0,"packets_dropped":0,"reliable_transfers":8,"entity_frames":397,"level_changes":0,"seconds":8.371}}
```

## What the server must allow

- **`sv_lan 1`, on a private address.** tfplayer's connect carries a made-up Steam ticket, which only a server
  on `sv_lan 1` accepts. The LAN guard of libtfnet, which cannot be turned off, checks what it can: the server's
  address must be private (loopback, RFC 1918, link-local, CGNAT, IPv6 unique local or link-local), and its
  challenge must say it is not secure, as a server on `sv_lan 1` always says (one on `sv_lan 0` says so too with
  `-insecure` or before its Steam logon, and then rejects the ticket). Otherwise the session ends with exit
  code 1 before the connect is sent (see [cpp/network.md](cpp/network.md#the-lan-guard)).
- **Not loopback.** Although 127.0.0.1 passes the guard, a server ignores packets from it. Use the machine's
  own address, such as the WSL interface address (`ip -4 addr show eth0`) or the host's LAN address.
- **A demo of the same build.** Record one on the server with `tv_record` (SourceTV on, `tv_enable 1`) and give
  it to `--tables`. A game server's own send tables (`sv_sendtables`) cannot be read: TF2 sends them cut short.
- **A free player slot**, and `--password` when the server has `sv_password`.
- **A running round, to move.** A player stands frozen while the round has not started. On an empty server
  the first player who joins waits for players for 30 seconds (`m_bInWaitingForPlayers` of
  `CTFGameRulesProxy`), then the round starts with its pre-round, in which every player is frozen for a few
  more seconds (`m_iRoundState` 3; it runs at 4). Buttons and movement do nothing until then. On a test
  server, end the waiting at once with `mp_waitingforplayers_cancel 1` over RCON, or keep a round running
  with bots (`tf_bot_quota` and `tf_bot_join_after_player 0`), so that the server does not fall back to
  waiting every time the last player leaves.
- **`mp_idledealmethod 0` for long idle runs.** A player who does nothing for `mp_idlemaxtime` minutes is
  moved to spectator or kicked, as `mp_idledealmethod` says; `mp_idledealmethod 0` turns that off.

The version tfplayer connects with is the one the server tells in its server query (A2S_INFO); `--version`
gives it when the server does not answer queries.

## Options

| Option | Meaning |
|---|---|
| `--tables DEMO` | The send tables of the server's build, from a demo it recorded. Required. |
| `--seconds N` | End after N seconds (fractions allowed). Without it, the session runs until `quit`, the end of stdin, the server or a signal ends it. |
| `--stdin` | Also read commands from stdin, one per line. The end of stdin ends the session once every command read ran and the delay of the last one ran out, so a trailing `wait:`, `hold:` or `silence:` runs to its end. |
| `--document` | Print one JSON document when the session ends instead of JSON lines (see [Output](#output)). |
| `--name NAME` | The player's name, `tfplayer` by default. |
| `--version VERSION` | The game version to connect with; asked of the server by default. |
| `--timeout N` | Seconds the server may stay silent before the session ends, 30 by default. During a signon, also after a level change, the server may stay silent for 300 seconds at least, as the game's client allows. |
| `--user-info NAME=VALUE` | A client cvar sent to the server, such as `cl_interp=0.1` (repeatable). The defaults are `rate 1048576`, `cl_updaterate 66`, `cl_cmdrate 66`, `cl_interp_ratio 2` and `cl_interp 0`. |
| `--password PASS` | The server's password (`sv_password`). |
| `--steam-id ID64` | The SteamID the server sees, as a SteamID64 of an individual account (universe 1 to 4, account type 1, an account number above 0), `76561197960265729` by default. |
| `--cvar NAME=VALUE` | Answers the server's queries of cvar NAME with VALUE (repeatable). |
| `--cvar NAME:STATUS` | Answers them with a status instead: `not_found`, `not_valid` (a command of that name, no cvar), `protected`, or `unanswered` for no answer at all (repeatable). |
| `--team TEAM` | Joins `red`, `blue`, `spectator` or `auto` after every signon. |
| `--class CLASS` | Then picks `scout`, `soldier`, `pyro`, `demoman`, `heavy`, `engineer`, `medic`, `sniper`, `spy` or `random`. Not with `--team spectator`. |

A cvar the server queries is answered with its `--cvar` answer, else with its `--user-info` value (or default),
else as not found. The team and the class are sent once the player is in game, as `jointeam TEAM` and
`joinclass CLASS` (`heavyweapons` for `heavy`), before the next command runs; after a level change they are
sent again. Each is reported as a `command` line (`raw:jointeam red`).

Seconds (`--seconds`, `--timeout`, `--stats` and `stats N`) are numbers from 0.001 (one millisecond) to
86400 (24 hours); anything else, such as `0`, `inf` or `nan`, is a usage error.

Subscriptions choose what is reported. Nothing is reported unless subscribed to; each can also be changed
during the session with `subscribe:` and `unsubscribe:` (see [Commands](#commands)).

| Option | Reports |
|---|---|
| `--entity E` | Entity E in every frame (`frame`): an entity index, `self` for the player's own entity (also after a level change), or a class name for every entity of that class (repeatable). |
| `--prop P` | The properties reported of each entity, by name (`m_iHealth`) or table and name (`DT_TFLocalPlayerExclusive.m_vecOrigin`), repeatable. `m_vecOrigin`, `m_angRotation` and `m_flSimulationTime` when none is given. |
| `--events` | Every game event (`event`). |
| `--event NAME` | The game events of this name (repeatable). |
| `--user-messages` | Every user message (`user_message`). |
| `--chat` | The chat lines (`chat`). |
| `--menus` | Menus (`menu`), once all their parts arrived. `menu:` chooses from the menus received also without it. |
| `--convars` | Cvars the server sets on the client (`convars`). |
| `--prints` | The server's console text (`print`): the answers to `raw:` commands. |
| `--cvar-queries` | The server's cvar queries and how they were answered (`cvar_query`). |
| `--stats N` | The connection's statistics every N seconds (`stats`). |

## Commands

Commands are given as arguments after the options, and with `--stdin` as lines on stdin. They run in order
once the player is in game, one right after the other unless one delays the next (`wait:`, `hold:`,
`silence:`), each reported as a `command` line once it ran. During a level change the commands wait for the
next `in_game`.

A line on stdin that is no command (also one with a NUL) is reported as an `error` line and skipped, and so is
a command that cannot run: a `menu:` without a menu or a matching item, or `unsubscribe:event NAME` while
subscribed to every event. The session goes on either way.

| Command | Effect |
|---|---|
| `say:TEXT` | Says TEXT in the chat. |
| `raw:COMMAND` | Runs a console command on the server as this client, such as `raw:kill`. |
| `wait:MS` | Runs the next command MS milliseconds later. |
| `dump:FILE` | Writes every entity to FILE as [`tfdemo entities`](cli.md#tfdemo-entities) prints them; `tick` and `server_tick` are both the server tick. The `command` line tells how many entities were written, -1 when the file could not be written. |
| `subscribe:SOURCE` | Subscribes to a source: `entity E`, `prop P`, `events`, `event NAME`, `user-messages`, `chat`, `menus`, `convars`, `prints`, `cvar-queries`, `stats N`. |
| `unsubscribe:SOURCE` | Ends a subscription, named as for `subscribe:` (`stats` without its number). |
| `buttons:B+B` | Holds these buttons, and only these, until a later `buttons:` or `release`. |
| `release` | Releases the held buttons. An explicit movement (`move:`) and the view stay. |
| `hold:B+B:MS` | Holds these buttons on top of the held ones for MS milliseconds, then releases those of them that were not held before. The next command runs after that. |
| `look:PITCH:YAW` | Looks there, in degrees: pitch from -90 (up) to 90 (down), yaw from -360 to 360. |
| `move:F:S:U` | Moves forward, sideways (right) and up at these speeds (each from -10000 to 10000; the server caps them at the class's speed), whatever the buttons, until a bare `move:`. |
| `move:` | Moves as the movement buttons say again: 450 forward for `forward`, back for `back`, sideways for `moveleft` and `moveright`. |
| `weapon:N` | Selects the weapon whose entity index is N (1 to 2047), once. |
| `menu:TEXT` | Chooses an item of the last menu received, reported or not: the first that can be chosen and whose text contains TEXT, case-sensitive, by sending `menuselect N`. The menu is then forgotten until the next arrives. |
| `cvar:NAME=VALUE` | Answers the server's queries of cvar NAME with VALUE from now on. |
| `cvar:NAME:STATUS` | Answers them with a status from now on, as `--cvar` does. |
| `silence:MS` | Sends nothing at all for MS milliseconds: no user commands, no acknowledgements. The server's silence counts only from its end. The next command runs after that. |
| `quit` | Ends the session. |

Milliseconds are whole numbers up to 86400000 (24 hours): from 1 for `hold:` and `silence:`, from 0 for
`wait:`.

Buttons are named as `tfdemo::Button` names them, in lower case, joined with `+`: `attack`, `jump`, `duck`,
`forward`, `back`, `use`, `cancel`, `left`, `right`, `moveleft`, `moveright`, `attack2`, `run`, `reload`,
`alt1`, `alt2`, `score`, `speed`, `walk`, `zoom`, `weapon1`, `weapon2`, `bullrush`, `grenade1`, `grenade2`,
`attack3`. `left` and `right` turn; `moveleft` and `moveright` strafe. An unknown name is a usage error, or an
`error` line on stdin.

## Output

Every line is one JSON object with a `type`. Ticks are server ticks. The last line is always `end`, also when
the connection failed. [docs/schema/tfplayer.schema.json](schema/tfplayer.schema.json) describes every line,
and the document of `--document`.

The lines are those of [tfsourcetv](tfsourcetv.md#output), with the same members, and two more:

| `type` | When | Members |
|---|---|---|
| `connected` | The handshake is done. | `address`, `version` |
| `server_info` | A signon starts, also after a level change. | `map`, `host_name`, `server_count`, `max_clients`, `tick_interval`, `os` |
| `in_game` | The signon is complete; frames arrive. | `tick` |
| `level_change` | The server changes the level. The signon runs again on the same connection and ends with another `in_game`. | |
| `disconnected` | The connection ended. | `cause` (`server`, `timeout`, `error`, `local`), `reason` |
| `frame` | A frame was applied, with entities subscribed. | `tick`; `entities` by index: an object with `class`, `serial`, `props` and, for classes that have it, `simulation_tick`; `null` for an entity selected by index that does not exist or is out of the PVS (culled). The player's own entity (`self`) is reported under its index. |
| `event` | A game event. | `tick`, `name`, `values` by key |
| `user_message` | A user message. | `tick`, then the members of [`tfdemo usermessages`](cli.md#tfdemo-usermessages) |
| `chat` | A chat line. | `tick`, `kind` (`chat`, `plain`, `notice`), `token`, `client`, `sender`, `text` |
| `menu` | A menu. | `tick`, `text`, `keys` (the number keys that choose an item), `display_seconds` (-1: until chosen), `items` (each with `key`, `text`, `selectable`) |
| `convars` | The server set cvars. | `tick`, `convars` by name |
| `print` | Console text. | `tick`, `text` |
| `stats` | The statistics. | `stats` |
| `cvar_query` | The server queried a cvar. | `tick`, `name`, `cookie`, `answer` (`value`, `not_found`, `not_valid`, `protected` or `unanswered`), `value` (the value answered, `null` unless `answer` is `value`) |
| `controls` | The held controls changed. | `buttons` (the held buttons' names, in the order of their bits), `button_bits` (the same as the user command's bits), `pitch`, `yaw`, `movement` (`[forward, side, up]` set by `move:`, `null` while it follows the buttons) |
| `command` | A command ran, also the `jointeam` and `joinclass` of `--team` and `--class`. | `command`; `entities` for `dump:` |
| `error` | A line of stdin is no command, or a command could not run. | `message` |
| `end` | The session ended. | `reason` (see [Exit codes](#exit-codes)), `message` when it failed, `stats` once connected |

A `controls` line comes whenever the held controls change: before the `command` line of the command that
changed them, and when a `hold:` ends and releases buttons that were not held before it. The controls go out
with every user command (`cl_cmdrate` a second); a weapon select goes out once, with the next user command,
also when the controls change before it went out.

With `--document` the output is one object, printed when the session ends: `reports`, the array of every line
but the last, and `end`, the last line.

What the members mean:

- Property values are written as `tfdemo` writes them: numbers, arrays of two or three floats for vectors,
  strings, arrays, and `null` for a property never sent. A float that is not finite, of a property, an event
  value or the server info's `tick_interval`, is `null`.
- `simulation_tick` is the server tick of the entity's `m_flSimulationTime`, decoded as the game's client does.
  The raw property counts only the last 256 ticks.
- The player's own entity is the one at its player slot plus one. No line names it; subscribe to `self` and
  take the key of the `frame` lines' `entities`. It can change after a level change, and `self` follows it.
- `stats` counts packets received and sent with their bytes, packets lost on the way (gaps in the server's
  numbering), packets dropped (stale, corrupted or not of this connection), reliable message blocks, entity
  frames, level changes, and the seconds since the connection.

Errors go to standard error as well, prefixed with `tfplayer:`, and the `end` line carries them as `message`:

```sh
$ tfplayer 192.0.2.1:27015 --tables server.dem
{"type":"end","reason":"error","message":"192.0.2.1:27015 is no private address (loopback, RFC 1918, link-local, CGNAT, IPv6 unique local or link-local): tfnet players only join servers on sv_lan 1"}
tfplayer: 192.0.2.1:27015 is no private address (loopback, RFC 1918, link-local, CGNAT, IPv6 unique local or link-local): tfnet players only join servers on sv_lan 1
```

The lines keep their members within a major version (see [CHANGELOG.md](../CHANGELOG.md)). A session that
fails half way has already printed the lines before its failure: read the `end` line or the exit code before
you trust them.

## Exit codes

| Code | `end` reason | Meaning |
|---|---|---|
| 0 | `seconds` | `--seconds` ran out. |
| 1 | `error` | The connection failed or broke: no answer, refused (also by the LAN guard), a wrong demo, data that cannot be read. `message` says why; stderr too. |
| 2 | | A usage error: an unknown option, a command that is none, no `--tables`, a value out of range. |
| 3 | `quit` | The `quit` command. |
| 4 | `stdin` | stdin ended (`--stdin`) and its commands ran. |
| 5 | `disconnected` | The server disconnected the player: kicked, banned, timed out by the server. |
| 6 | `timeout` | The server went silent for `--timeout` seconds (300 at least during a signon). |
| 130 | `signal` | SIGINT or SIGTERM. |

tfplayer disconnects from the server before it ends, whatever the reason, unless it is silent then.

## Recipes

### Get the send tables

Every session needs a demo of the server's build for `--tables`. Record a few seconds of SourceTV on the server
itself, over RCON (SourceTV must be on, `tv_enable 1`, before the map loaded):

```
tv_record demos/tables
tv_stoprecord
```

The server answers:

```
Recording SourceTV demo to demos/tables.dem...
Completed SourceTV demo "demos/tables.dem", recording time 5.2
```

The demo lands in the server's `tf/demos/`. It stays good until the server's build changes, and does not depend
on the map.

### Drive a player from a test

A test that reacts to what it sees starts tfplayer with `--stdin`, reads its lines, and writes commands when it
is ready for them. This one waits until the class was picked, gives the player three seconds to spawn, walks
it forward for two seconds and measures the way from its own position (the round must be running, see
[What the server must allow](#what-the-server-must-allow)):

```python
import json, math, subprocess

player = subprocess.Popen(
	["tfplayer", "172.24.140.73:27315", "--tables", "server.dem", "--stdin", "--team", "red", "--class", "scout",
	 "--entity", "self", "--prop", "DT_TFLocalPlayerExclusive.m_vecOrigin"],
	stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
origin = start = None
for line in player.stdout:
	report = json.loads(line)
	if report["type"] == "command" and report["command"] == "raw:joinclass scout":
		player.stdin.write("wait:3000\nhold:forward:2000\nquit\n")
		player.stdin.flush()
	elif report["type"] == "command" and report["command"].startswith("hold:"):
		start = origin
	elif report["type"] == "frame":
		for entity in report["entities"].values():
			origin = entity["props"]["DT_TFLocalPlayerExclusive.m_vecOrigin"]
print("walked", round(math.dist(start, origin)), "units, exit code", player.wait())
```

It prints:

```
walked 772 units, exit code 3
```

The `command` line of `hold:` comes when the hold starts, so the position then is the start; the `quit` after
it runs once the hold ended. Exit code 3 is `quit`.

### Read what the server answers in chat

Chat commands of plugins answer in the chat. SourceMod's own triggers do too, so they make a quick check that
the player is heard:

```sh
$ tfplayer 172.24.140.73:27315 --tables server.dem --chat say:nextmap wait:2000 quit \
    | jq -r 'select(.type == "chat" and .kind == "notice") | .text'
[SM] Next Map: cp_badlands
```

A `notice` is a line the server or a plugin sent (`TextMsg`); the player's own line comes as a `chat` line
with its name as `sender`.

### Become a SourceMod admin without plugins

SourceMod gives admin rights to a player by name and password: a line in
`addons/sourcemod/configs/admins_simple.ini` names the player, its immunity and flags (`99:z` is root) and the
password, which the player sends as a client cvar.

```
"tfplayer-admin" "99:z" "SECRET"
```

The cvar is `PassInfoVar` of `addons/sourcemod/configs/core.cfg`. Its default, `_password`, does not work:
SourceMod ignores that value and then checks no passwords at all, so a player with the reserved name is kicked
("Your name is reserved by SourceMod; set your password to use it."). Set another name in `core.cfg`, or at
runtime with `sm config PassInfoVar _sm_password` over RCON:

```
	"PassInfoVar"			"_sm_password"
```

Then the player sends the password with `--user-info`, under its name, and SourceMod's admin menu is its to
choose from:

```sh
$ tfplayer 172.24.140.73:27315 --tables badlands.dem --name tfplayer-admin --user-info _sm_password=SECRET \
    --menus raw:sm_admin wait:2000 "menu:Server Commands" wait:2000 quit
{"type":"connected","address":"172.24.140.73:27315","version":"11278981"}
{"type":"server_info","map":"cp_badlands","host_name":"tfplayer docs","server_count":1,"max_clients":25,"tick_interval":0.0149999997,"os":"l"}
{"type":"in_game","tick":3279}
{"type":"command","command":"raw:sm_admin"}
{"type":"command","command":"wait:2000"}
{"type":"menu","tick":3290,"text":"Admin Menu:\n->1. Player Commands\n->2. Server Commands\n->3. Voting Commands\n \n->0. Exit\n","keys":[1,2,3,0],"display_seconds":-1,"items":[{"key":1,"text":"Player Commands","selectable":true},{"key":2,"text":"Server Commands","selectable":true},{"key":3,"text":"Voting Commands","selectable":true},{"key":0,"text":"Exit","selectable":true}]}
{"type":"command","command":"menu:Server Commands"}
{"type":"command","command":"wait:2000"}
{"type":"menu","tick":3422,"text":"Server Commands:\n->1. Choose Map\n->2. Exec CFG\n->3. Reload admins\n \n \n \n \n \n->8. Back\n \n->0. Exit\n","keys":[1,2,3,8,0],"display_seconds":-1,"items":[{"key":1,"text":"Choose Map","selectable":true},{"key":2,"text":"Exec CFG","selectable":true},{"key":3,"text":"Reload admins","selectable":true},{"key":8,"text":"Back","selectable":true},{"key":0,"text":"Exit","selectable":true}]}
{"type":"end","reason":"quit","stats":{"packets_received":422,"bytes_received":199165,"packets_sent":422,"bytes_sent":14147,"packets_lost":0,"packets_dropped":0,"reliable_transfers":19,"entity_frames":264,"level_changes":0,"seconds":6.393}}
```

A menu comes a moment after the command that opens it, so a `wait:` goes between them. SourceMod sends an open
menu again every few seconds, and each comes as another `menu` line.

### Follow a player's position

A player's position is not in `DT_BaseEntity.m_vecOrigin`, which players do not send. x and y are in
`DT_TFLocalPlayerExclusive.m_vecOrigin` for the player's own entity (`--entity self`) and in
`DT_TFNonLocalPlayerExclusive.m_vecOrigin` for every other player; z is apart, in `m_vecOrigin[2]` of the same
table. Ask for them by their table, since the bare names are in both:

```sh
$ tfplayer 172.24.140.73:27315 --tables badlands.dem --team blue --class scout --entity self \
    --prop DT_TFLocalPlayerExclusive.m_vecOrigin --prop 'DT_TFLocalPlayerExclusive.m_vecOrigin[2]' \
    wait:5000 hold:forward+jump:600 quit | jq -c 'select(.type == "frame") | [.tick, (.entities[] | .props)]' | tail -3
[6660,{"DT_TFLocalPlayerExclusive.m_vecOrigin":[-158.450119,-2784],"DT_TFLocalPlayerExclusive.m_vecOrigin[2]":220.696228}]
[6661,{"DT_TFLocalPlayerExclusive.m_vecOrigin":[-158.000122,-2784],"DT_TFLocalPlayerExclusive.m_vecOrigin[2]":217.831223}]
[6662,{"DT_TFLocalPlayerExclusive.m_vecOrigin":[-157.550125,-2784],"DT_TFLocalPlayerExclusive.m_vecOrigin[2]":214.78624}]
```

### Make the server time the player out

`silence:` stops every packet, as from a client whose network went down. With the server's `sv_timeout` below
the silence (here `sv_timeout 5`, set over RCON), the server drops the player, and the session ends with exit
code 5 (`disconnected`). tfplayer's own `--timeout` counts only from the end of the silence, so it does not
give up on the server meanwhile.

```sh
$ tfplayer 172.24.140.73:27315 --tables badlands.dem wait:2000 silence:20000
{"type":"connected","address":"172.24.140.73:27315","version":"11278981"}
{"type":"server_info","map":"cp_badlands","host_name":"tfplayer docs","server_count":1,"max_clients":25,"tick_interval":0.0149999997,"os":"l"}
{"type":"in_game","tick":8223}
{"type":"command","command":"wait:2000"}
{"type":"command","command":"silence:20000"}
{"type":"disconnected","cause":"server","reason":"tfplayer timed out"}
{"type":"end","reason":"disconnected","stats":{"packets_received":624,"bytes_received":216298,"packets_sent":291,"bytes_sent":8433,"packets_lost":0,"packets_dropped":0,"reliable_transfers":12,"entity_frames":261,"level_changes":0,"seconds":9.42}}
```
