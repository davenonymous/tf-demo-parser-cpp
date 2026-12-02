// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// A libtfnet connection to the made-up server of fake_server.hpp, for the
// tests of connections and of the server tools: the options, the
// handshake, the signon, a menu, and both ends exchanging packets while the
// test collects what the connection reported and the server received.
#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "check.hpp"
#include "fake_server.hpp"
#include "synthetic.hpp"
#include "tfdemo/encoder.hpp"
#include "tfdemo/usermessage.hpp"
#include "tfnet/connection.hpp"

namespace fake {

inline constexpr std::int32_t kServerCount = 3;
inline constexpr tfdemo::ServerTick kFirstTick = 100;

// The send tables of the made-up server: one class of one property.
inline std::shared_ptr<const tfdemo::SendTableRegistry> server_tables() {
	static const auto tables = std::make_shared<const tfdemo::SendTableRegistry>(
		synthetic::data_tables_of(synthetic::int_table("DT_Fake", {"m_iValue"}), "CFake").second);
	return tables;
}

inline tfnet::ConnectOptions options_for(const Server &server) {
	tfnet::ConnectOptions options;
	options.address = server.address();
	options.version = "1";  // no server query
	options.send_tables = server_tables();
	options.connect_timeout = std::chrono::seconds(5);
	options.timeout = std::chrono::seconds(5);
	return options;
}

inline tfnet::ConnectOptions player_options_for(const Server &server) {
	tfnet::ConnectOptions options = options_for(server);
	options.kind = tfnet::ConnectionKind::Player;
	return options;
}

// A connection that went through the server's handshake.
inline tfnet::Connection connect(Server &server, tfnet::ConnectOptions options) {
	server.accept();
	tfnet::Connection connection(std::move(options));
	CHECK(server.join());
	return connection;
}

// What the connection reported and the server received.
struct Traffic {
	std::vector<tfnet::Event> events;
	std::vector<tfdemo::ClientMessage> messages;

	template <typename T>
	std::vector<const T *> events_of() const {
		std::vector<const T *> found;
		for (const tfnet::Event &event : events) {
			if (const auto *typed = std::get_if<T>(&event)) {
				found.push_back(typed);
			}
		}
		return found;
	}
	template <typename T>
	std::vector<const T *> messages_of() const {
		std::vector<const T *> found;
		for (const tfdemo::ClientMessage &message : messages) {
			if (const auto *typed = std::get_if<T>(&message)) {
				found.push_back(typed);
			}
		}
		return found;
	}
};

// Lets both ends send and receive until `done` says so of what came (after
// `traffic`), the connection ended, or 5 seconds passed.
template <typename Done>
Traffic exchange_until(tfnet::Connection &connection, Server &server, Done done, Traffic traffic = {}) {
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (!done(traffic) && traffic.events_of<tfnet::DisconnectedEvent>().empty() &&
		std::chrono::steady_clock::now() < deadline) {
		server.transmit();
		for (tfnet::Event &event : connection.poll(std::chrono::milliseconds(5))) {
			traffic.events.push_back(std::move(event));
		}
		for (tfdemo::ClientMessage &message : server.receive(std::chrono::milliseconds(0))) {
			traffic.messages.push_back(std::move(message));
		}
	}
	return traffic;
}

// Sends `messages` reliably, then a print that tells they all arrived, and
// exchanges until it did (the connection subscribes to prints).
inline Traffic deliver(tfnet::Connection &connection, Server &server, const std::vector<tfdemo::Message> &messages) {
	connection.subscriptions().prints = true;
	for (const tfdemo::Message &message : messages) {
		server.queue(message);
	}
	server.queue(tfdemo::PrintMessage{"delivered"});
	return exchange_until(connection, server, [](const Traffic &traffic) {
		for (const tfnet::PrintEvent *print : traffic.events_of<tfnet::PrintEvent>()) {
			if (print->text == "delivered") {
				return true;
			}
		}
		return false;
	});
}

inline tfdemo::ServerInfoMessage server_info(std::uint8_t player_slot = 0) {
	tfdemo::ServerInfoMessage info;
	info.protocol = static_cast<std::int16_t>(tfdemo::kNetworkProtocol);
	info.server_count = kServerCount;
	info.is_hltv = true;
	info.is_dedicated = true;
	info.max_classes = 1;
	info.max_clients = 24;
	info.tick_interval = 0.015f;
	info.os = 'l';
	info.game_dir = "tf";
	info.map_name = "cp_fake";
	info.host_name = "fake server";
	info.player_slot = player_slot;
	return info;
}

// Queues the signon as a server sends it, up to the first full frame.
inline void queue_sign_on(Server &server, const tfdemo::ServerInfoMessage &info = server_info()) {
	server.queue(info);
	server.queue(tfdemo::SignonStateMessage{tfdemo::SignonState::New, kServerCount});
	server.queue(tfdemo::SignonStateMessage{tfdemo::SignonState::PreSpawn, kServerCount});
	server.queue(tfdemo::SignonStateMessage{tfdemo::SignonState::Spawn, kServerCount});
	server.queue(tfdemo::NetTickMessage{kFirstTick, 0.015f, 0.0f});
	tfdemo::PacketEntitiesContent full_update;
	full_update.max_entries = 1;
	server.queue(tfdemo::encode_packet_entities(*server_tables(), full_update));
}

// The signon, exchanged until the connection is in game.
inline Traffic sign_on(
	tfnet::Connection &connection, Server &server, const tfdemo::ServerInfoMessage &info = server_info()) {
	queue_sign_on(server, info);
	return exchange_until(
		connection, server, [](const Traffic &traffic) { return !traffic.events_of<tfnet::InGameEvent>().empty(); });
}

// A ShowMenu part: valid keys, display time, more to come, text.
inline tfdemo::UserMessageData menu_part(const std::string &text, bool more, std::uint16_t keys = 0x3) {
	tfdemo::BitWriter data;
	data.write_u16(keys);
	data.write_u8(0xFF);  // -1: until chosen
	data.write_u8(more ? 1 : 0);
	data.write_string(text);
	return tfdemo::UserMessageData{tfdemo::UserMessageNames::team_fortress_2().find("ShowMenu"), data.stream()};
}

// The new user commands of the clc_Moves the server received, oldest first.
inline std::vector<tfdemo::UserCommand> new_commands_of(const Traffic &traffic) {
	std::vector<tfdemo::UserCommand> commands;
	for (const tfdemo::MoveMessage *move : traffic.messages_of<tfdemo::MoveMessage>()) {
		const std::vector<tfdemo::UserCommand> sent = tfdemo::read_move_commands(*move);
		commands.insert(commands.end(), sent.end() - move->new_commands, sent.end());
	}
	return commands;
}

}  // namespace fake
