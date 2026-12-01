# Live connections

libtfdemo reads what a server sends; the same messages also arrive live. This page covers both layers that
deal with live traffic: the protocol encoding in libtfdemo, for reading captured traffic or building your own
client or server, and **libtfnet**, a client that connects to a Team Fortress 2 server as a SourceTV spectator
or as a player and keeps the same `ParserState` a demo parser keeps.

## Contents

- [The layers](#the-layers)
- [Connecting with libtfnet](#connecting-with-libtfnet)
- [Events and subscriptions](#events-and-subscriptions)
- [The state](#the-state)
- [Players](#players)
- [Errors and the end of a connection](#errors-and-the-end-of-a-connection)
- [The protocol encoding](#the-protocol-encoding)
- [Messages from anywhere: MessageProcessor](#messages-from-anywhere-messageprocessor)

## The layers

| Layer | Headers | What it does |
|---|---|---|
| Datagrams | `tfdemo/netchan.hpp` | What a UDP payload is; split and compressed datagrams; netchan packets with their header, checksum and reliable data; `NetchanReceiver` keeps one direction's receive state. |
| The handshake | `tfdemo/connectionless.hpp` | The server query (A2S_INFO) and the connectionless packets of connecting. |
| Client messages | `tfdemo/client_messages.hpp` | Every message a client sends, and user commands. |
| State | `tfdemo/parser.hpp` | `MessageProcessor`: the state a client keeps, from messages of any source. |
| Connections | `tfnet/connection.hpp`, `tfnet/channel.hpp` | libtfnet: sockets, the netchan's sending side, the handshake, the signon, level changes, subscriptions. |

The first four are part of libtfdemo and do no I/O. libtfnet is a library of its own, `tfdemo::tfnet`, built
with the CMake option `TFDEMO_BUILD_NET` (on by default; see [installation.md](../installation.md)). Its tool is
[tfsourcetv](../tfsourcetv.md).

## Connecting with libtfnet

A connection needs the server's send tables. Neither SourceTV nor a game server sends tables a client can
use, and both refuse a client whose tables differ from their own, so libtfnet takes them from a demo the
server recorded (any SourceTV demo of the same server build):

```cpp
#include <iostream>
#include <tfnet/connection.hpp>

int main() {
	tfnet::ConnectOptions options;
	options.kind = tfnet::ConnectionKind::Spectator;
	options.address = "192.168.1.10:27020";  // SourceTV's port; never 127.0.0.1
	options.send_tables = tfnet::read_send_tables("server.dem");
	tfnet::Connection connection(options);  // the handshake; throws tfnet::Error

	connection.subscriptions().subscribe_event("player_death", true);
	for (;;) {
		for (const tfnet::Event &event : connection.poll(std::chrono::milliseconds(100))) {
			if (const auto *death = std::get_if<tfnet::GameEventReport>(&event)) {
				std::cout << "tick " << death->tick << ": " << death->name << "\n";
			} else if (const auto *gone = std::get_if<tfnet::DisconnectedEvent>(&event)) {
				std::cout << "disconnected: " << gone->reason << "\n";
				return 0;
			}
		}
	}
}
```

```cmake
find_package(tfdemo 1 CONFIG REQUIRED COMPONENTS net)
target_link_libraries(my_app PRIVATE tfdemo::tfnet)
```

The constructor connects as the game's client does: it asks the server's version with A2S_INFO (unless
`ConnectOptions::version` gives it), gets a challenge and sends the connect, each sent again until answered,
for at most `connect_timeout`. A server ignores packets from 127.0.0.1; use the machine's own address. A
host name's IPv4 addresses are tried first, since game servers and SourceTV listen on IPv4 only.

`connect_timeout` and `timeout` (how long the server may stay silent) must be above 0 and at most
`tfnet::kMaxDuration` (24 hours), or the constructor throws an `Error` of kind `Argument`. During a signon,
also after a level change, the server may stay silent for `tfnet::kSignonTimeout` (300 seconds,
`SIGNON_TIME_OUT`) at least, as the game's client allows: the signon data and a new map take their time.

`poll()` does everything else: it receives, answers the server (the signon states, `clc_ClientInfo` with the
send table CRC, baseline acknowledgements, cvar queries, a denied file request), sends a packet every
`1 / cl_cmdrate` seconds with `NET_Tick` and the confirmations of what arrived, and resends reliable data the
server did not confirm. It takes every datagram that is waiting, also with a timeout of 0, and returns the
events of the time it waited, early once events are ready, so a loop with a short timeout keeps the connection
healthy. A datagram the engine would drop (a broken split part, compression that does not decompress, a
packet too short for its header) is dropped and counted; only what the server sends inside a valid packet can
end the connection. The `ConnectOptions::user_info` cvars go to the server at
every signon and answer its cvar queries.

## Events and subscriptions

Events of the connection's steps come always:

| Event | When |
|---|---|
| `ServerInfoEvent` | A signon starts; it carries the server info with the map. |
| `InGameEvent` | The signon is complete: frames arrive. |
| `LevelChangeEvent` | The server changes the level. The signon runs again on the same connection, and the state starts over at its server info, keeping the send tables. |
| `DisconnectedEvent` | The connection ended (`DisconnectCause`: the server, a timeout, unreadable data, or `disconnect()`). |

The others come only for what `subscriptions()` asks for, and the subscriptions may change between polls:

| Subscription | Event |
|---|---|
| `entities` (`EntitySelector::index(n)` or `EntitySelector::of_class("CTFPlayer")`), with `props` | `EntityFrameEvent`: after each frame, the selected entities with the properties named in `props` (by name or `table.name`; `default_entity_props()` when empty), and their `simulation_tick`. An entity selected by index that is missing or out of the PVS is reported with `present` false. |
| `events` (all when the set is empty), changed with `subscribe_event(name, on)` and `subscribe_all_events(on)` | `GameEventReport`, its values by key |
| `user_messages` | `UserMessageEvent`, decoded where libtfdemo knows the message |
| `chat` | `ChatEvent`, a `tfdemo::ChatLine` |
| `menus` | `MenuEvent`, a ShowMenu menu once all its parts arrived |
| `convars` | `ConVarsEvent`, cvars the server sets on the client |
| `prints` | `PrintEvent`, the server's console text |
| `stats_interval`, set with `subscribe_stats(interval)` | `StatsEvent` |

`subscribe_event` adds a name to those subscribed and takes one out. While all events are subscribed, adding
one changes nothing, and taking one out throws an `Error` of kind `Argument`: "all but these" cannot be
subscribed to, so end all of them and subscribe the wanted ones. `subscribe_stats` takes an interval above 0
and at most 24 hours; `poll()` refuses another one set on `stats_interval` directly with an `Error` of kind
`Argument` before it does anything.

A menu comes in parts; one whose text grows beyond 4096 bytes is dropped with its remaining parts, and a part
that does not fit ShowMenu's layout drops the menu it belongs to without ending the connection, as libtfdemo
passes over user messages it cannot decode. A level change or unsubscribing from menus drops a menu not yet
complete.

Events own their data and stay valid after the next poll. `simulation_tick()` decodes a property encoded
against the tick count (`m_flSimulationTime`, `m_flAnimTime`) as the game's client does, for values read from
the state yourself.

## The state

`state()` is a `tfdemo::ParserState` like a demo parser's: entities, string tables, the game event list, the
server info, players. It is up to date after every poll and valid until the next one, so everything that
reads a parser state works on it, such as `read_game_state`:

```cpp
const tfdemo::GameState game = tfdemo::read_game_state(connection.state());
```

`stats()` counts packets and bytes both ways, packets lost on the way and dropped on arrival, reliable
transfers, entity frames and level changes.

## Players

A player connects to the game port with a made-up Steam ticket, which only a server on `sv_lan 1` accepts. It
joins as the game's client does; console commands make it do what a player types:

```cpp
options.kind = tfnet::ConnectionKind::Player;
options.address = "192.168.1.10:27015";
tfnet::Connection player(options);
// ... once InGameEvent arrived:
player.send_command("jointeam red");
player.send_command("joinclass soldier");
tfnet::Controls controls;
controls.buttons = tfdemo::Button::Forward | tfdemo::Button::Attack;
controls.view_angles = tfdemo::Vector{0.0f, 90.0f, 0.0f};
player.set_controls(controls);  // held from the next user command on
```

The controls are held: every packet carries a user command with them (`clc_Move`, the new command and two
backups, as `cl_cmdbackup` sends them). The movement follows the movement buttons at 450 units unless
`Controls::movement` sets it. An impulse and a weapon select go once. A player listens to every game event of
the server's list, as the game's client asks for those its code listens to.

## Errors and the end of a connection

The constructor and the calls that fail throw `tfnet::Error` with an `ErrorKind`: `Network` (the address does
not resolve, the port is closed), `Timeout` (no answer), `Rejected` (the server refused, with its reason),
`State` (such as controls of a spectator) or `Argument`. Once connected, a failure ends the connection
instead: `poll()` does not throw while connected (but for a `stats_interval` out of range), it returns a
`DisconnectedEvent` (unreadable messages from the server, a socket that fails or memory that runs out are
`DisconnectCause::Error` with the failure's message), and the poll after it throws an `Error` of kind `State`.
Once disconnected, `send_command()` throws too; `state()`, `stats()`, `subscriptions()` and the other getters
still answer.
`disconnect()` tells the server and reports the end with the next poll.

## The protocol encoding

These functions read and write the bytes of live traffic; none of them opens a socket. They are what
libtfnet is built on, and what a capture decoder needs.

A UDP payload is one of four kinds (`datagram_kind`): connectionless (`read_connectionless`), a part of a
split datagram (`read_split_part`, joined by a `SplitReassembler` as the engine joins them), a compressed
datagram (`decompress_datagram`) or a netchan packet. A `NetchanReceiver` per direction takes netchan packets:
it drops what the engine drops (`DroppedPacket`: corrupted, of another challenge, stale), keeps the reliable
state, joins reliable fragments into transfers and hands out each packet's messages:

```cpp
tfdemo::NetchanReceiver from_server;  // without a challenge: any connection's packets, as a capture decoder
tfdemo::MessageProcessor client(header);
for (const std::vector<std::uint8_t> &payload : captured_server_payloads) {
	if (tfdemo::datagram_kind(payload.data(), payload.size()) != tfdemo::DatagramKind::Netchan) {
		continue;  // split parts and compressed datagrams first go through their readers
	}
	const auto result = from_server.receive(tfdemo::Bytes::copy(payload.data(), payload.size()));
	if (const auto *packet = std::get_if<tfdemo::ReceivedPacket>(&result)) {
		for (const tfdemo::ReliableTransfer &transfer : packet->transfers) {
			client.process_messages(handler, tfdemo::BitStream(transfer.data));
		}
		client.process_messages(handler, packet->messages);
	}
}
```

`drop_reason(header, datagram)` tells, without taking the packet, whether and why `receive` would drop it;
`tfnet::Channel` asks it before its own check of the sending side (`DropReason::InvalidReliableState`), so that
both apply the same rules. A packet that is cut short or contradicts the format throws a `ParseError` and leaves
the receiver as it was. A split part, also one built by hand, must have a split size the engine takes, a
number below its count and no more data than its split size, or `read_split_part` and
`SplitReassembler::add` throw a `ParseError` of kind `Malformed`. Reliable data is kept as it arrives and joined
once every fragment of a transfer is there, so a start that only claims a large transfer allocates nothing for
it.

The writing side: `write_netchan_packet` writes a packet as `CNetChan::SendDatagram` does (padding, the pad
bits in the flags, the checksum), `split_datagram` cuts a datagram as `NET_SendLong` does, and
`write_connectionless` writes the handshake's packets. `tfnet::Channel` adds the state of the sending side:
it cuts reliable data into fragments over eight subchannels and sends them again until confirmed.

Client messages have ids that overlap the server's from 8 up, so they have their own enum,
`ClientMessageType`, with `read_client_message` and `write_client_message`; the net messages they share with
the server (ids 0 to 6) use the structs of `tfdemo/messages.hpp`. User commands are deltas of the one before:
`make_move_message` and `read_move_commands` build and read a `clc_Move`, `write_user_command` and
`read_user_command` one command.

`send_table_crc` computes the CRC a client sends in `clc_ClientInfo` from a registry of send tables, as the
engine's `SendTable_ComputeCRC` does over the server's tables.

## Messages from anywhere: MessageProcessor

`MessageProcessor` is the part of `DemoParser` that keeps the state from net messages, for messages that come
from elsewhere: a live connection, a capture, your own server. It calls the same `DemoHandler` callbacks a
demo parse does (`on_message` before a message is applied, then the state's callbacks), except those of
frames (`on_header`, `on_packet`, `on_end`).

| Function | Takes |
|---|---|
| `process_messages(handler, stream)` | Every message of a stream, as `CNetChan::ProcessMessages` reads them. |
| `process_message(handler, message)` | One message read elsewhere. |
| `process_data_tables(handler, data)` | A DataTables frame's send tables. |
| `process_string_tables_snapshot(handler, data)` | A dem_stringtables frame's string tables. |
| `use_send_tables(handler, registry)` | Send tables from elsewhere, such as `tfnet::read_send_tables`. |

Where its server classes come from is the third argument of its constructor, a `ClassSource`:

| `ClassSource` | Classes from | Used by |
|---|---|---|
| `Messages` (the default) | A DataTables frame, `use_send_tables`, and the svc_SendTable messages a game server sends with `sv_sendtables 1`: the svc_ClassInfo after them lists their classes and replaces the classes with them. At most 1024 svc_SendTable messages (`MAX_DATATABLES`) may wait for their svc_ClassInfo; one more is a `ParseError` of kind `Malformed`. | libtfnet's connections |
| `DataTables` | A DataTables frame or `use_send_tables` only: svc_SendTable messages stay unread and svc_ClassInfo leaves the classes as they are, since a demo's classes come from its DataTables frame. | `DemoParser` |

When a second server info arrives (a level change on a live connection) it forgets the old map's string
tables, events and entities and keeps the send tables, with either source.

A failure leaves the state half applied, so the processor stops there, as a demo parser does: after a
`ParseError` or an exception of the handler, every further call of the functions above throws a `ParseError`
of kind `State` whose message ends in the first failure's (`the message processing failed before: ...`). The
state stays readable.
