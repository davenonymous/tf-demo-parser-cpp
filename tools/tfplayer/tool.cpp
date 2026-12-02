// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
#include "tool.hpp"

namespace tfdemo::cli {

namespace {

constexpr const char *kUsage = R"(usage: tfplayer <host:port> --tables <demo.dem> [options] [command...]

Joins a server on sv_lan 1 as a player and prints what it is sent as JSON
lines: the connection's steps, the sources subscribed to, and the controls it
holds. Only a server on a private address whose challenge says it is not
secure (not VAC secured, as one on sv_lan 1 always says) is joined. The demo
is one the server recorded (tv_record): a client sends the CRC of its send
tables, and the server refuses others.

options:
  --tables DEMO        the send tables of the server's build (required)
  --seconds N          end after N seconds (fractions allowed)
  --stdin              also read commands from stdin, one per line; its end ends the session
                       once every command read ran and the last one's wait, hold or
                       silence ran out
  --document           print one JSON document at the end instead of JSON lines
  --name NAME          the player's name (default tfplayer)
  --version VERSION    the game version to connect with (default: asked of the server)
  --timeout N          seconds the server may stay silent (default 30; during a signon
                       at least 300)
  --user-info N=V      a client cvar sent to the server, such as cl_interp=0.1 (repeatable)
  --password PASS      the server's password (sv_password)
  --steam-id ID64      the SteamID the server sees, an individual account's SteamID64
                       (default 76561197960265729)
  --cvar NAME=VALUE    answers the server's queries of cvar NAME with VALUE (repeatable)
  --cvar NAME:STATUS   answers them with a status: not_found, not_valid, protected, or
                       unanswered for no answer at all (repeatable)
  --team TEAM          joins red, blue, spectator or auto after every signon
  --class CLASS        then picks scout, soldier, pyro, demoman, heavy, engineer, medic,
                       sniper, spy or random (not with --team spectator)

subscriptions (also as commands, see below):
  --entity E           report entity E in every frame: an index, self for the player's own
                       entity, or a class name for every entity of that class (repeatable)
  --prop P             the properties reported of each entity, by name or table.name
                       (repeatable; default m_vecOrigin, m_angRotation, m_flSimulationTime)
  --events             every game event
  --event NAME         the game events of this name (repeatable)
  --user-messages      every user message
  --chat               the chat lines
  --menus              menus (ShowMenu); menu: chooses from menus also without it
  --convars            cvars the server sets
  --prints             the server's console text (answers to raw: commands)
  --cvar-queries       the server's cvar queries and their answers
  --stats N            the connection's statistics every N seconds

Seconds (N) are numbers from 0.001 to 86400 (24 hours), fractions allowed.
Milliseconds (MS) are whole numbers from 1 to 86400000 (24 hours); wait: also takes 0.

commands (arguments after the options, and lines on stdin; run in order once in game):
  say:TEXT             says TEXT in the chat
  raw:COMMAND          runs a console command as this client
  wait:MS              runs the next command MS milliseconds later
  dump:FILE            writes every entity to FILE, as `tfdemo entities` prints them
  subscribe:SOURCE     subscribes to a source: entity E, prop P, events, event NAME,
                       user-messages, chat, menus, convars, prints, cvar-queries, stats N
  unsubscribe:SOURCE   ends a subscription, named as for subscribe
  buttons:B+B          holds these buttons (and only these) until changed
  release              releases the held buttons
  hold:B+B:MS          holds these buttons on top of the held ones for MS milliseconds;
                       the next command runs after that
  look:PITCH:YAW       looks there, in degrees (pitch -90 to 90, yaw -360 to 360)
  move:F:S:U           moves forward, sideways and up at these speeds (-10000 to 10000),
                       whatever the buttons
  move:                moves as the movement buttons say again
  weapon:N             selects the weapon of entity index N
  menu:TEXT            chooses the first item of the last menu that can be chosen and
                       whose text contains TEXT (case-sensitive)
  cvar:NAME=VALUE      answers the queries of cvar NAME with VALUE from now on
  cvar:NAME:STATUS     answers them with a status from now on
  silence:MS           sends nothing for MS milliseconds; the next command runs after that
  quit                 ends the session

buttons: attack, jump, duck, forward, back, use, cancel, left, right, moveleft, moveright,
         attack2, run, reload, alt1, alt2, score, speed, walk, zoom, weapon1, weapon2,
         bullrush, grenade1, grenade2, attack3

exit codes: 0 --seconds ran out, 1 the connection failed, 2 usage error, 3 quit,
            4 stdin ended, 5 the server disconnected, 6 the server went silent,
            130 interrupted (SIGINT, SIGTERM)
)";

}  // namespace

Tool player_tool() {
	return Tool{"tfplayer", kUsage,
		"say:, raw:, wait:, dump:, subscribe:, unsubscribe:, buttons:, release, hold:, look:, move:, weapon:, menu:, "
		"cvar:, silence:, quit",
		tfnet::ConnectionKind::Player};
}

}  // namespace tfdemo::cli
