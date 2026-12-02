# Live connections with C

`tfnet.h` is the C API of [libtfnet](../cpp/network.md): connections to Team Fortress 2 servers as a SourceTV
spectator or as a player. It is part of the C library `libtfdemo` when that is built with `TFDEMO_BUILD_NET`
(the default), and follows the conventions of `tfdemo.h` ([overview.md](overview.md)): functions that can fail
return a `tfdemo_status`, `tfdemo_last_error()` has the message, out pointers are cleared first.

## Contents

- [Connecting](#connecting)
- [Polling and events](#polling-and-events)
- [Subscriptions](#subscriptions)
- [The state](#the-state)
- [Players](#players)
- [Statuses](#statuses)

## Connecting

Options are built with functions, so that new ones can come without changing a struct:

```c
#include <stdio.h>
#include <tfnet.h>

int main(void) {
	tfnet_options *options = tfnet_options_new(TFNET_SPECTATOR, "192.168.1.10:27020");
	tfnet_connection *connection = NULL;
	if (tfnet_options_set_tables(options, "server.dem") != TFDEMO_OK ||
		tfnet_connect(options, &connection) != TFDEMO_OK) {
		fprintf(stderr, "%s\n", tfdemo_last_error());
		tfnet_options_free(options);
		return 1;
	}
	tfnet_options_free(options);
	tfnet_subscribe_entity_class(connection, "CTFPlayer", 1);
	tfnet_subscribe_prop(connection, "m_iHealth", 1);
	for (int frames = 0; frames < 20;) {
		size_t count = 0;
		if (tfnet_poll(connection, 50, &count) != TFDEMO_OK) {
			fprintf(stderr, "%s\n", tfdemo_last_error());
			break;
		}
		for (size_t event = 0; event < count; ++event) {
			if (tfnet_event_type_of(connection, event) == TFNET_EVENT_ENTITY_FRAME && ++frames == 20) {
				tfnet_frame_entity entity;
				const char *name = NULL;
				tfdemo_prop_value value;
				tfnet_frame_entity_at(connection, event, 0, &entity);
				tfnet_frame_entity_prop(connection, event, 0, 0, &name, &value);
				printf("tick %d: %zu players, #%d %s %s=%lld\n", tfnet_event_tick(connection, event),
					tfnet_frame_entity_count(connection, event), entity.index, entity.class_name, name,
					(long long)value.int_value);
			}
		}
	}
	tfnet_free(connection);
	return 0;
}
```

```
tick 804: 7 players, #1 CTFPlayer m_iHealth=1
```

(Entity 1 is the SourceTV bot, a player entity that never spawns.)

| Function | Sets |
|---|---|
| `tfnet_options_new(kind, address)` | A spectator (`TFNET_SPECTATOR`, SourceTV's port) or a player (`TFNET_PLAYER`, the game port), and `"host:port"`; a host name's IPv4 addresses are tried first. Never 127.0.0.1: a server ignores it. |
| `tfnet_options_set_tables(options, demo)` | The send tables of a demo of the same server build; required. |
| `tfnet_options_set_name`, `_set_version`, `_set_steam_id` | The name, the game version (asked of the server when not set), a player's SteamID64. |
| `tfnet_options_set_password(options, password)` | The server's password (`sv_password`, or `tv_password` for SourceTV), sent in the connect; `""` for none. |
| `tfnet_options_set_user_info(options, name, value)` | A client cvar sent to the server at every signon; a cvar query without an answer of its own is answered with its value. |
| `tfnet_options_set_cvar_answer(options, name, status, value)` | The answer to the server's queries of a cvar ([Cvar queries](#cvar-queries)). |
| `tfnet_options_set_timeouts(options, connect, silence)` | Milliseconds for the handshake and for a silent server (10000 and 30000), each above 0 and at most 86400000 (24 hours). During a signon the server may stay silent for 300 seconds at least, as the game's client allows. |
| `tfnet_options_set_parse(options, parse)` | What the state decodes, as `tfdemo_options`. |

`tfnet_connect` waits for the handshake. `tfnet_free` disconnects a connection that is still connected and
frees it.

## Polling and events

`tfnet_poll(connection, timeout_milliseconds, &count)` receives, answers the server, sends what is due and
sets the number of events since the last poll; it returns early once events are ready. Call it in a loop with
a short timeout. The events are read by index until the next poll:

| Event type | Read with |
|---|---|
| `TFNET_EVENT_SERVER_INFO` | `tfdemo_get_server_info(tfnet_state(connection))` |
| `TFNET_EVENT_IN_GAME` | `tfnet_event_tick` |
| `TFNET_EVENT_LEVEL_CHANGE` | Nothing: it has no data (`tfnet_event_tick` gives 0); `TFNET_EVENT_SERVER_INFO` of the new map follows. |
| `TFNET_EVENT_DISCONNECTED` | `tfnet_event_disconnected`: the cause and the reason |
| `TFNET_EVENT_ENTITY_FRAME` | `tfnet_frame_entity_count`, `tfnet_frame_entity_at`, `tfnet_frame_entity_prop` |
| `TFNET_EVENT_GAME_EVENT` | `tfnet_game_event_name`, `tfnet_game_event_key_count`, `tfnet_game_event_key` |
| `TFNET_EVENT_USER_MESSAGE` | `tfnet_user_message`, then tfdemo.h's `tfdemo_user_message_*` |
| `TFNET_EVENT_CHAT` | `tfnet_chat`, a `tfdemo_chat` |
| `TFNET_EVENT_MENU` | `tfnet_menu_of`; its items with `tfnet_menu_item_count`, `tfnet_menu_item_at` |
| `TFNET_EVENT_CONVARS` | `tfnet_convar_count`, `tfnet_convar` |
| `TFNET_EVENT_PRINT` | `tfnet_print_text` |
| `TFNET_EVENT_STATS` | `tfnet_event_stats` |
| `TFNET_EVENT_CVAR_QUERY` | `tfnet_cvar_query_of`: the cvar's name, the query's cookie, the status and value answered |

A menu's items (`tfnet_menu_item`) are the lines of its text that start with a key, as SourceMod's radio
menus write them (`->1. text`, or `1. text` for an item that cannot be chosen): `key` 1 to 9 (0 for the
tenth), `text` after the `N. `, and `selectable` from the menu's `keys` bit mask. `tfnet_send_command(connection,
"menuselect 1")` chooses one.

`tfnet_event_type_of` gives -1 for an index out of range. A reader of the wrong type returns
`TFDEMO_ERROR_STATE` (or NULL, 0). After the disconnection was reported, `tfnet_poll` returns
`TFDEMO_ERROR_STATE`.

## Subscriptions

Nothing is reported unless subscribed to; each takes `on` 1 to subscribe, 0 to end it, and may change between
polls.

| Function | Reports |
|---|---|
| `tfnet_subscribe_entity_index(connection, index, on)`, `tfnet_subscribe_entity_class(connection, name, on)` | Entities in every frame. |
| `tfnet_subscribe_entity_self(connection, on)` | A player's own entity in every frame (its player slot + 1, following it across level changes), like one by index; `TFDEMO_ERROR_STATE` for a spectator. |
| `tfnet_subscribe_prop(connection, name, on)` | Their properties (`m_vecOrigin`, `m_angRotation` and `m_flSimulationTime` while none is subscribed). |
| `tfnet_subscribe_events(connection, on)`, `tfnet_subscribe_event(connection, name, on)` | All game events, or those of a name. |
| `tfnet_subscribe(connection, source, on)` | `TFNET_SOURCE_USER_MESSAGES`, `_CHAT`, `_MENUS`, `_CONVARS`, `_PRINTS`, `_CVAR_QUERIES`. |
| `tfnet_subscribe_stats(connection, milliseconds)` | Statistics this often, at most 86400000 (24 hours); 0 ends it. |

While all events are subscribed (`tfnet_subscribe_events`), subscribing one name changes nothing, and ending
one name's subscription returns `TFDEMO_ERROR_ARGUMENT`: end all of them and subscribe the wanted ones.

## The state

`tfnet_state(connection)` is a `const tfdemo_parser *` for tfdemo.h's state functions: entities
(`tfdemo_get_entity`), classes, string tables, players (`tfdemo_player_by_entity`), the server info, the game
state (`tfdemo_read_game_state`), `tfdemo_state_copy`. It lives as long as the connection; its contents change
with every poll. `tfdemo_step` and `tfdemo_run` refuse it with `TFDEMO_ERROR_STATE`.

`tfnet_get_phase`, `tfnet_get_version` and `tfnet_get_stats` tell the connection's step, its game version and
its statistics. `tfnet_simulation_tick` decodes a tick-encoded property as the game's client does.

## Cvar queries

The connection answers every cvar query of the server. `tfnet_options_set_cvar_answer` sets the answer for a
cvar name, and `tfnet_set_cvar_answer` (same arguments, on a connection) changes it from the next query on:

| `tfnet_cvar_status` | The server gets |
|---|---|
| `TFNET_CVAR_VALUE` | `value`, which is required. |
| `TFNET_CVAR_NOT_FOUND` | No cvar of that name. |
| `TFNET_CVAR_NOT_VALID` | A console command of that name, no cvar. |
| `TFNET_CVAR_PROTECTED` | A cvar the server may not query. |
| `TFNET_CVAR_UNANSWERED` | Nothing at all. |

A cvar without an answer of its own is answered with its user info value (`tfnet_options_set_user_info`), and
one that has neither with `TFNET_CVAR_NOT_FOUND`. An empty name, a missing value or an unknown status is
`TFDEMO_ERROR_ARGUMENT`. Subscribed to `TFNET_SOURCE_CVAR_QUERIES`, every query is reported as a
`TFNET_EVENT_CVAR_QUERY`.

## Players

A player (`TFNET_PLAYER`) needs a server on `sv_lan 1`, since its Steam ticket is made up. `tfnet_connect`
returns `TFDEMO_ERROR_REJECTED`, with a message that names the failed condition, when the address resolves to
no private address (IPv4 loopback, 10/8, 172.16/12, 192.168/16, 169.254/16, 100.64/10; IPv6 ::1, fc00::/7,
fe80::/10), before anything is sent, and when the server's challenge does not say it is not secure (not VAC
secured), before the connect is sent. A server on `sv_lan 0` that says it is not secure (`-insecure`, or before
its Steam logon) passes and then rejects the ticket. This LAN guard is always on
([cpp/network.md](../cpp/network.md#the-lan-guard)). `tfnet_send_command` runs console commands as the
player (`"jointeam red"`, `"joinclass soldier"`), and `tfnet_set_controls` sets what it holds from its next
user command on: the buttons (the game's `IN_*` bits), the view angles, the movement (from the movement buttons
unless `has_movement`), an impulse and a weapon select, which go once. Each stays pending until a user
command carried it: a later call with `impulse` or `weapon_select` 0 keeps the pending one. A spectator's controls are
`TFDEMO_ERROR_STATE`, as is `tfnet_subscribe_entity_self` for a spectator. `tfnet_disconnect` ends the connection with a reason the server gets.

`tfnet_silence(connection, milliseconds)` sends nothing at all for that long (above 0, at most 86400000): no
packet, so no `NET_Tick`, no user commands and not even a disconnect's last packet. Polling goes on receiving,
and what it queues goes out once the silence ends. The server's silence counts only from the end of it, so the
connection's own silence does not time it out. Once disconnected, `TFDEMO_ERROR_STATE`.

## Statuses

Besides tfdemo.h's statuses, a connection fails with `TFDEMO_ERROR_NETWORK` (the address does not resolve,
the port is closed), `TFDEMO_ERROR_TIMEOUT` (no answer) and `TFDEMO_ERROR_REJECTED` (the server refused;
`tfdemo_last_error()` has its reason).
