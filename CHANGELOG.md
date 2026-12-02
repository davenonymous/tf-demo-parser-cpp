# Changelog

Every release of tf-demo-parser-cpp, newest first, in the format of [Keep a Changelog](https://keepachangelog.com/)
and with [Semantic Versioning](https://semver.org/): the C++ API, the C API and the tool's JSON keep compatibility
within a major version. A release's section is its release notes.

## [Unreleased]

## [1.3.0] - 2026-12-02

### Added

- libtfnet: a server password, `ConnectOptions::password` (C: `tfnet_options_set_password`), sent with the
  connect.
- libtfnet: answers to the server's cvar queries apart from the user info. `ConnectOptions::cvar_answers` gives
  each cvar a value or a status (not found, not valid, protected, or no answer at all), and
  `Connection::set_cvar_answer` changes it while connected. Cvars without an answer are answered with their user
  info value, others as not found, as before. The new `cvar_queries` subscription reports every query with its
  answer (`CvarQueryEvent`). C: `tfnet_options_set_cvar_answer`, `tfnet_set_cvar_answer`,
  `TFNET_SOURCE_CVAR_QUERIES`, `TFNET_EVENT_CVAR_QUERY` and `tfnet_cvar_query_of`.
- libtfnet: `EntitySelector::self()` reports a player's own entity in every frame, also after a level change
  (C: `tfnet_subscribe_entity_self`).
- libtfnet: `Connection::silence(duration)` makes a connection send nothing for a while, then carry on; the
  server's silence counts only from its end (C: `tfnet_silence`).
- libtfnet: `MenuEvent::items`, the items of a menu with their key, text and whether they can be chosen, read
  from SourceMod's radio menu lines (C: `tfnet_menu_item_count`, `tfnet_menu_item_at`).
- **The `tfplayer` tool.** Joins a server on `sv_lan 1` as a headless player for tests: it picks a team and a
  class after every signon, holds buttons, looks, moves, selects weapons, chooses menu items, answers the
  server's cvar queries as told and can fall silent, and prints what it is sent as JSON lines, as `tfsourcetv`
  does, with its own entity as `--entity self`. The end of stdin lets a running `hold:`, `silence:` or `wait:`
  run out before the session ends. See [docs/tfplayer.md](docs/tfplayer.md).
- tfsourcetv: the `menu` line has the menu's `items`, each with its `key`, `text` and whether it is
  `selectable`.

### Changed

- libtfnet: the LAN guard keeps players to LAN servers. A player connection is refused (`ErrorKind::Rejected`,
  `TFDEMO_ERROR_REJECTED`) when the server's address resolves to no private address, before anything is sent
  (a private one is chosen when the name has one), or when the server's challenge does not say it is not
  secure, before the connect is sent. A server on `sv_lan 1` always says it is not secure; one on `sv_lan 0`
  says so with `-insecure` or before its Steam logon, and then rejects the made-up ticket. Spectators are not
  affected.
- libtfnet: an impulse and a weapon select (`Controls::impulse` and `Controls::weapon_select`,
  `tfnet_controls.impulse` and `tfnet_controls.weapon_select`) stay pending until a user command carried them.
  `set_controls` with an impulse or a weapon select of 0 now keeps the pending one instead of cancelling it;
  another value replaces it.
- tfsourcetv: `--entity self`, `subscribe:entity self` and `unsubscribe:entity self` are refused (a usage
  error, or an `error` line on stdin): a spectator has no entity of its own. Before, `self` was taken as a
  class name.
- tfsourcetv: the end of stdin (`--stdin`) ends the session only once every command read ran and the delay of
  the last `wait:` ran out, as `wait:` promises. Before, a trailing `wait:` was cut short.
- tfsourcetv: `wait:` takes at most 86400000 milliseconds (24 hours), as every other duration of the tools;
  more is a usage error, or an `error` line on stdin.

## [1.2.0] - 2026-12-01

### Added

- **Live server connections.** The new library libtfnet (`tfdemo::tfnet`) connects to a running Team Fortress 2
  server and follows the game as it happens, either as a SourceTV spectator or as a player on a LAN server
  (`sv_lan 1`). It builds the same game state a demo does and stays connected through map changes. You choose
  what you want to hear about: entities and their properties, game events, chat, menus, cvars, console output
  or connection statistics. See [docs/cpp/network.md](docs/cpp/network.md).
- **The `tfsourcetv` tool.** Watches a server's SourceTV from the command line and prints what happens as JSON,
  one line per update or as a single document. It takes commands as arguments or on stdin, dumps entities in
  the same format as `tfdemo entities`, and its exit code tells why the session ended. See
  [docs/tfsourcetv.md](docs/tfsourcetv.md).
- libtfnet is built by default (CMake option `TFDEMO_BUILD_NET`). Packages offer it as the `net` component of
  `find_package(tfdemo)`, as `tfnet-cpp.pc`, as the vcpkg feature `net` and as the Conan option `net`.

### Changed

- When a demo contains a map change, `DemoParser` now starts over for the new map, as the game does. The
  string tables, game events and entities of the previous map are dropped; the send tables are kept.

### Fixed

- A broken compressed string table that claims to be larger than its message is now rejected right away,
  instead of after decompressing up to 64 MiB.

## [1.1.0] - 2026-11-27

### Added

- C API: the frame the last step handled, `tfdemo_last_frame_type` and `tfdemo_last_frame_tick`, with the
  `tfdemo_frame_type` enum and `tfdemo_frame_type_name`.
- C API: a net message callback, `tfdemo_set_on_message`, with each message's type and bit span, and
  `tfdemo_message_type_name`.
- C API: the server info and the diagnostics by value, `tfdemo_get_server_info` and `tfdemo_get_diagnostics`.
- C API: the rest of the match summary: chat lines, deaths, rounds and pauses by count and index
  (`tfdemo_summary_chat`, `tfdemo_summary_death`, `tfdemo_summary_round`, `tfdemo_summary_pause`),
  `tfdemo_summary_start_tick` and the users' spawns per class, `tfdemo_summary_user_spawns`.
- C API: game event values by key index, `tfdemo_event_int_at`, `tfdemo_event_float_at` and
  `tfdemo_event_string_at`, for events that repeat a key name.
- C API: the elements of a temp entity's array property, `tfdemo_temp_entity_prop_element`, as
  `tfdemo_entity_prop_element` gives those of an entity.
- C API: the map bounds of a game state, `tfdemo_game_state_world`, and `TFDEMO_MAX_ENTITIES` to iterate
  `tfdemo_get_entity`.

### Changed

- `tfdemo_summary_user` and `tfdemo_direct_hit` clear `tfdemo_last_error()` when they succeed, as the other
  functions that return a status do.

## [1.0.0] - 2026-11-27

Initial release. libtfdemo is a C++17 library without dependencies that reads and writes Team Fortress 2 demos,
with a C API (`libtfdemo`) and the `tfdemo` JSON tool. It is a port of tf-demo-parser 0.7.2 (Rust), corrected
against the engine.

[Unreleased]: https://github.com/davenonymous/tf-demo-parser-cpp/compare/v1.3.0...HEAD
[1.3.0]: https://github.com/davenonymous/tf-demo-parser-cpp/releases/tag/v1.3.0
[1.2.0]: https://github.com/davenonymous/tf-demo-parser-cpp/releases/tag/v1.2.0
[1.1.0]: https://github.com/davenonymous/tf-demo-parser-cpp/releases/tag/v1.1.0
[1.0.0]: https://github.com/davenonymous/tf-demo-parser-cpp/releases/tag/v1.0.0
