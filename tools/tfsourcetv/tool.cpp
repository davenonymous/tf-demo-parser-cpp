// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
#include "tool.hpp"

namespace tfdemo::cli {

namespace {

constexpr const char *kUsage = R"(usage: tfsourcetv <host:port> --tables <demo.dem> [options] [command...]

Connects to a server's SourceTV (its tv_port) as a spectator and prints what
it is sent as JSON lines: the connection's steps, and the sources subscribed
to. The demo is one the server recorded (tv_record): SourceTV sends no send
tables, and refuses a client whose tables differ from its own.

options:
  --tables DEMO        the send tables of the server's build (required)
  --seconds N          end after N seconds (fractions allowed)
  --stdin              also read commands from stdin, one per line; its end ends the session
                       once every command read ran and the last one's wait ran out
  --document           print one JSON document at the end instead of JSON lines
  --name NAME          the spectator's name (default tfsourcetv)
  --version VERSION    the game version to connect with (default: asked of the server)
  --timeout N          seconds the server may stay silent (default 30; during a signon
                       at least 300)
  --user-info N=V      a client cvar sent to the server, such as cl_interp=0.1 (repeatable)

subscriptions (also as commands, see below):
  --entity E           report entity E in every frame: an index, or a class name for every
                       entity of that class (repeatable)
  --prop P             the properties reported of each entity, by name or table.name
                       (repeatable; default m_vecOrigin, m_angRotation, m_flSimulationTime)
  --events             every game event
  --event NAME         the game events of this name (repeatable)
  --user-messages      every user message
  --chat               the chat lines
  --menus              menus (ShowMenu)
  --convars            cvars the server sets
  --prints             the server's console text (answers to raw: commands)
  --stats N            the connection's statistics every N seconds

Seconds (N) are numbers from 0.001 to 86400 (24 hours), fractions allowed.
Milliseconds (MS) are whole numbers from 0 to 86400000 (24 hours).

commands (arguments after the options, and lines on stdin; run in order once in game):
  say:TEXT             says TEXT in the chat
  raw:COMMAND          runs a console command as this client
  wait:MS              runs the next command MS milliseconds later
  dump:FILE            writes every entity to FILE, as `tfdemo entities` prints them
  subscribe:SOURCE     subscribes to a source: entity E, prop P, events, event NAME,
                       user-messages, chat, menus, convars, prints, stats N
  unsubscribe:SOURCE   ends a subscription, named as for subscribe
  quit                 ends the session

exit codes: 0 --seconds ran out, 1 the connection failed, 2 usage error, 3 quit,
            4 stdin ended, 5 the server disconnected, 6 the server went silent,
            130 interrupted (SIGINT, SIGTERM)
)";

}  // namespace

Tool sourcetv_tool() {
	return Tool{"tfsourcetv", kUsage, "say:, raw:, wait:, dump:, subscribe:, unsubscribe:, quit",
		tfnet::ConnectionKind::Spectator};
}

}  // namespace tfdemo::cli
