// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// The player part of the end-to-end test: joins a server on sv_lan 1 as a
// player, picks a team and a class with console commands, holds Forward
// while it turns, and checks in its own frames that the server moved it.
// Prints one JSON object and exits 0 when the player moved, 1 otherwise.
//
// usage: tfnet_player_check <host:port> <demo.dem> [seconds]
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>

#include "tfnet/connection.hpp"

namespace {

using Clock = std::chrono::steady_clock;

// The player's own origin in a frame; players send x and y in m_vecOrigin
// and z in m_vecOrigin[2].
std::optional<tfdemo::VectorXY> origin_of(const tfnet::EntityFrameEvent &frame) {
	for (const tfnet::EntityReport &entity : frame.entities) {
		for (const tfnet::PropReport &prop : entity.props) {
			if (prop.name == "m_vecOrigin" && prop.value.is_vector_xy()) {
				return prop.value.as_vector_xy();
			}
		}
	}
	return std::nullopt;
}

int check(int argc, char **argv) {
	if (argc < 3) {
		std::cerr << "usage: tfnet_player_check <host:port> <demo.dem> [seconds]\n";
		return 2;
	}
	const double seconds = argc > 3 ? std::strtod(argv[3], nullptr) : 20.0;
	tfnet::ConnectOptions options;
	options.kind = tfnet::ConnectionKind::Player;
	options.address = argv[1];
	options.name = "tfnet-player-check";
	options.send_tables = tfnet::read_send_tables(argv[2]);
	tfnet::Connection connection(options);

	int own_index = 0;
	bool in_game = false;
	std::optional<Clock::time_point> joined_at;
	std::optional<tfdemo::VectorXY> start;
	double moved = 0.0;
	std::string disconnected;
	const Clock::time_point began = Clock::now();
	while (Clock::now() - began < std::chrono::duration<double>(seconds) && disconnected.empty()) {
		for (const tfnet::Event &event : connection.poll(std::chrono::milliseconds(20))) {
			if (const auto *info = std::get_if<tfnet::ServerInfoEvent>(&event)) {
				own_index = info->info.player_slot + 1;
			} else if (std::holds_alternative<tfnet::InGameEvent>(event) && !in_game) {
				in_game = true;
				connection.send_command("jointeam red");
				connection.send_command("joinclass soldier");
				connection.subscriptions().entities.insert(tfnet::EntitySelector::index(own_index));
				connection.subscriptions().props = {"m_vecOrigin"};
				joined_at = Clock::now();
			} else if (const auto *frame = std::get_if<tfnet::EntityFrameEvent>(&event)) {
				const auto origin = origin_of(*frame);
				// The spawn is where it stands before it walks.
				if (origin && joined_at && Clock::now() - *joined_at < std::chrono::seconds(4)) {
					start = origin;
				} else if (origin && start) {
					moved = std::max(moved, double(std::hypot(origin->x - start->x, origin->y - start->y)));
				}
			} else if (const auto *gone = std::get_if<tfnet::DisconnectedEvent>(&event)) {
				disconnected = gone->reason.empty() ? "disconnected" : gone->reason;
			}
		}
		// Standing for four seconds to spawn, then walking in a circle.
		if (joined_at && Clock::now() - *joined_at > std::chrono::seconds(4)) {
			tfnet::Controls controls;
			controls.buttons = tfdemo::Button::Forward;
			controls.view_angles.y =
				static_cast<float>(std::chrono::duration<double>(Clock::now() - *joined_at).count() * 40.0);
			connection.set_controls(controls);
		}
	}
	const bool passed = in_game && moved > 100.0;
	disconnected.erase(std::remove_if(disconnected.begin(), disconnected.end(),
						   [](char c) { return c == '"' || c == '\\' || static_cast<unsigned char>(c) < 0x20; }),
		disconnected.end());
	std::cout << "{\"in_game\":" << (in_game ? "true" : "false") << ",\"entity\":" << own_index
			  << ",\"moved\":" << moved << ",\"disconnected\":\"" << disconnected << "\"}\n";
	return passed ? 0 : 1;
}

}  // namespace

int main(int argc, char **argv) {
	try {
		return check(argc, argv);
	} catch (const std::exception &error) {
		std::cout << "{\"error\":\"failed\"}\n";
		std::cerr << "tfnet_player_check: " << error.what() << "\n";
		return 1;
	}
}
