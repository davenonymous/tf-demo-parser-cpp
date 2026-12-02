// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// tfplayer: joins a server on sv_lan 1 as a headless player, runs commands
// (console commands, buttons, looking, moving, menus, cvar answers) and
// prints what it is sent, as JSON lines (or one JSON document), for tests.
#include "player.hpp"
#include "tool.hpp"

int main(int argc, char **argv) {
	tfdemo::cli::PlayerState state;
	tfdemo::cli::PlayerExtension player(state);
	return tfdemo::cli::run_tool(tfdemo::cli::player_tool(), player, argc, argv);
}
