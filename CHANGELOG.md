# Changelog

Every release of tf-demo-parser-cpp, newest first, in the format of [Keep a Changelog](https://keepachangelog.com/)
and with [Semantic Versioning](https://semver.org/): the C++ API, the C API and the tool's JSON keep compatibility
within a major version. A release's section is its release notes.

## [Unreleased]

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

[Unreleased]: https://github.com/davenonymous/tf-demo-parser-cpp/compare/v1.2.0...HEAD
[1.2.0]: https://github.com/davenonymous/tf-demo-parser-cpp/releases/tag/v1.2.0
[1.1.0]: https://github.com/davenonymous/tf-demo-parser-cpp/releases/tag/v1.1.0
[1.0.0]: https://github.com/davenonymous/tf-demo-parser-cpp/releases/tag/v1.0.0
