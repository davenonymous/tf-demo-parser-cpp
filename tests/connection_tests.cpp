// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// libtfnet's connections against a made-up server on 127.0.0.1
// (fake_server.hpp): the handshake and the signon, the subscriptions, what
// the server sends that cannot be read, its disconnect and its silence; and
// the checks of options and subscriptions, which need no server.
#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "check.hpp"
#include "fake_server.hpp"
#include "synthetic.hpp"
#include "tfdemo/encoder.hpp"
#include "tfdemo/gameevent.hpp"
#include "tfdemo/usermessage.hpp"
#include "tfnet/connection.hpp"

using namespace tfdemo;
using namespace std::chrono_literals;

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::int32_t kServerCount = 3;
constexpr ServerTick kFirstTick = 100;

template <typename Call>
bool fails_with(tfnet::ErrorKind kind, Call &&call) {
	try {
		call();
	} catch (const tfnet::Error &error) {
		return error.kind() == kind;
	}
	return false;
}

// The send tables of the made-up server: one class of one property.
std::shared_ptr<const SendTableRegistry> server_tables() {
	static const auto tables = std::make_shared<const SendTableRegistry>(
		synthetic::data_tables_of(synthetic::int_table("DT_Fake", {"m_iValue"}), "CFake").second);
	return tables;
}

tfnet::ConnectOptions options_for(const fake::Server &server) {
	tfnet::ConnectOptions options;
	options.address = server.address();
	options.version = "1";  // no server query
	options.send_tables = server_tables();
	options.connect_timeout = 5s;
	options.timeout = 5s;
	return options;
}

// A connection that went through the server's handshake.
tfnet::Connection connect(fake::Server &server, tfnet::ConnectOptions options) {
	server.accept();
	tfnet::Connection connection(std::move(options));
	CHECK(server.join());
	return connection;
}

// What the connection reported and the server received.
struct Traffic {
	std::vector<tfnet::Event> events;
	std::vector<ClientMessage> messages;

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
		for (const ClientMessage &message : messages) {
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
Traffic exchange_until(tfnet::Connection &connection, fake::Server &server, Done done, Traffic traffic = {}) {
	const Clock::time_point deadline = Clock::now() + 5s;
	while (!done(traffic) && traffic.events_of<tfnet::DisconnectedEvent>().empty() && Clock::now() < deadline) {
		server.transmit();
		for (tfnet::Event &event : connection.poll(5ms)) {
			traffic.events.push_back(std::move(event));
		}
		for (ClientMessage &message : server.receive(0ms)) {
			traffic.messages.push_back(std::move(message));
		}
	}
	return traffic;
}

// Sends `messages` reliably, then a print that tells they all arrived, and
// exchanges until it did (the connection subscribes to prints).
Traffic deliver(tfnet::Connection &connection, fake::Server &server, const std::vector<Message> &messages) {
	connection.subscriptions().prints = true;
	for (const Message &message : messages) {
		server.queue(message);
	}
	server.queue(PrintMessage{"delivered"});
	return exchange_until(connection, server, [](const Traffic &traffic) {
		for (const tfnet::PrintEvent *print : traffic.events_of<tfnet::PrintEvent>()) {
			if (print->text == "delivered") {
				return true;
			}
		}
		return false;
	});
}

ServerInfoMessage server_info() {
	ServerInfoMessage info;
	info.protocol = static_cast<std::int16_t>(kNetworkProtocol);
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
	return info;
}

// The signon as a server sends it, up to the first full frame.
Traffic sign_on(tfnet::Connection &connection, fake::Server &server) {
	server.queue(server_info());
	server.queue(SignonStateMessage{SignonState::New, kServerCount});
	server.queue(SignonStateMessage{SignonState::PreSpawn, kServerCount});
	server.queue(SignonStateMessage{SignonState::Spawn, kServerCount});
	server.queue(NetTickMessage{kFirstTick, 0.015f, 0.0f});
	PacketEntitiesContent full_update;
	full_update.max_entries = 1;
	server.queue(encode_packet_entities(*server_tables(), full_update));
	return exchange_until(
		connection, server, [](const Traffic &traffic) { return !traffic.events_of<tfnet::InGameEvent>().empty(); });
}

// The game event list of two events without keys, ids 1 and 2.
std::vector<GameEventDescriptor> two_events() {
	return {GameEventDescriptor{1, "first", {}}, GameEventDescriptor{2, "second", {}}};
}

GameEventListMessage list_of(const std::vector<GameEventDescriptor> &descriptors) {
	BitWriter data;
	for (const GameEventDescriptor &descriptor : descriptors) {
		data.write_bits(static_cast<std::uint32_t>(descriptor.id), 9);
		data.write_string(descriptor.name);
		data.write_bits(0, 3);  // the end of its keys
	}
	return GameEventListMessage{static_cast<int>(descriptors.size()), data.stream()};
}

GameEventMessage event_of(const GameEventDescriptor &descriptor) {
	BitWriter data;
	write_game_event(data, GameEvent{&descriptor, {}});
	return GameEventMessage{data.stream()};
}

std::vector<std::string> names_of(const Traffic &traffic) {
	std::vector<std::string> names;
	for (const tfnet::GameEventReport *report : traffic.events_of<tfnet::GameEventReport>()) {
		names.push_back(report->name);
	}
	return names;
}

// A ShowMenu part: valid keys, display time, more to come, text.
UserMessageData menu_part(const std::string &text, bool more) {
	BitWriter data;
	data.write_u16(0x3);
	data.write_u8(0xFF);  // -1: until chosen
	data.write_u8(more ? 1 : 0);
	data.write_string(text);
	return UserMessageData{UserMessageNames::team_fortress_2().find("ShowMenu"), data.stream()};
}

std::vector<std::string> menus_of(const Traffic &traffic) {
	std::vector<std::string> menus;
	for (const tfnet::MenuEvent *menu : traffic.events_of<tfnet::MenuEvent>()) {
		menus.push_back(menu->text);
	}
	return menus;
}

}  // namespace

// ----------------------------------------------------------- subscriptions

TEST(subscriptions_add_and_remove_event_names) {
	tfnet::Subscriptions subscriptions;
	subscriptions.subscribe_event("first", true);
	subscriptions.subscribe_event("second", true);
	CHECK(subscriptions.events == std::set<std::string>({"first", "second"}));
	subscriptions.subscribe_event("first", false);
	CHECK(subscriptions.events == std::set<std::string>({"second"}));
	// The last name gone is no subscription, not one to all events.
	subscriptions.subscribe_event("second", false);
	CHECK(!subscriptions.events.has_value());
}

TEST(subscriptions_refuse_unsubscribing_one_event_of_all) {
	tfnet::Subscriptions subscriptions;
	subscriptions.subscribe_all_events(true);
	subscriptions.subscribe_event("first", true);  // changes nothing
	CHECK(subscriptions.events == std::set<std::string>());
	CHECK(fails_with(tfnet::ErrorKind::Argument, [&] { subscriptions.subscribe_event("first", false); }));
	CHECK(subscriptions.events == std::set<std::string>());
	subscriptions.subscribe_all_events(false);
	CHECK(!subscriptions.events.has_value());
}

TEST(subscriptions_refuse_stats_intervals_out_of_range) {
	tfnet::Subscriptions subscriptions;
	CHECK(fails_with(tfnet::ErrorKind::Argument, [&] { subscriptions.subscribe_stats(0ms); }));
	CHECK(fails_with(tfnet::ErrorKind::Argument, [&] { subscriptions.subscribe_stats(-5ms); }));
	CHECK(fails_with(tfnet::ErrorKind::Argument, [&] { subscriptions.subscribe_stats(tfnet::kMaxDuration + 1ms); }));
	CHECK(!subscriptions.stats_interval.has_value());
	subscriptions.subscribe_stats(tfnet::kMaxDuration);
	CHECK(subscriptions.stats_interval == tfnet::kMaxDuration);
	subscriptions.subscribe_stats(std::nullopt);
	CHECK(!subscriptions.stats_interval.has_value());
}

// The options are checked before anything goes to the network.
TEST(connection_refuses_timeouts_out_of_range) {
	tfnet::ConnectOptions options;
	options.address = "127.0.0.1:1";
	options.send_tables = server_tables();
	for (const std::chrono::milliseconds wrong : {0ms, -1ms, tfnet::kMaxDuration + 1ms}) {
		tfnet::ConnectOptions silence = options;
		silence.timeout = wrong;
		CHECK(fails_with(tfnet::ErrorKind::Argument, [&] { tfnet::Connection connection(silence); }));
		tfnet::ConnectOptions handshake = options;
		handshake.connect_timeout = wrong;
		CHECK(fails_with(tfnet::ErrorKind::Argument, [&] { tfnet::Connection connection(handshake); }));
	}
}

// ------------------------------------------------------------- connections

TEST(connection_signs_on_and_reaches_the_game) {
	fake::Server server;
	tfnet::Connection connection = connect(server, options_for(server));
	CHECK(server.connect_request().name == "tfnet");
	CHECK(connection.phase() == tfnet::Phase::Signon);
	const Traffic traffic = sign_on(connection, server);
	const auto infos = traffic.events_of<tfnet::ServerInfoEvent>();
	CHECK(infos.size() == 1 && infos.front()->info.map_name == "cp_fake");
	const auto in_game = traffic.events_of<tfnet::InGameEvent>();
	CHECK(in_game.size() == 1 && in_game.front()->tick == kFirstTick);
	CHECK(connection.phase() == tfnet::Phase::InGame);
	// The client's answers, up to the last signon state it echoes: its send
	// tables' CRC at New, and every signon state.
	const Traffic answers = exchange_until(
		connection, server,
		[](const Traffic &sent) {
			const auto states = sent.messages_of<SignonStateMessage>();
			return !states.empty() && states.back()->state == SignonState::Full;
		},
		traffic);
	const auto client_info = answers.messages_of<ClientInfoMessage>();
	CHECK(client_info.size() == 1 && client_info.front()->send_table_crc == send_table_crc(*server_tables()) &&
		client_info.front()->server_count == kServerCount);
	std::vector<SignonState> echoed;
	for (const SignonStateMessage *state : answers.messages_of<SignonStateMessage>()) {
		echoed.push_back(state->state);
	}
	CHECK(echoed ==
		std::vector<SignonState>(
			{SignonState::Connected, SignonState::New, SignonState::PreSpawn, SignonState::Spawn, SignonState::Full}));
}

TEST(connection_reports_the_events_subscribed_to) {
	fake::Server server;
	tfnet::Connection connection = connect(server, options_for(server));
	sign_on(connection, server);
	const std::vector<GameEventDescriptor> events = two_events();
	connection.subscriptions().subscribe_event("second", true);
	Traffic traffic = deliver(connection, server, {list_of(events), event_of(events[0]), event_of(events[1])});
	CHECK(names_of(traffic) == std::vector<std::string>({"second"}));
	// All of them, which one name cannot be taken out of.
	connection.subscriptions().subscribe_all_events(true);
	CHECK(fails_with(tfnet::ErrorKind::Argument, [&] { connection.subscriptions().subscribe_event("second", false); }));
	traffic = deliver(connection, server, {event_of(events[0]), event_of(events[1])});
	CHECK(names_of(traffic) == std::vector<std::string>({"first", "second"}));
}

// A user message that does not fit its layout is passed over (ADR 0004):
// the menu it was part of is dropped, the connection goes on.
TEST(connection_passes_over_a_malformed_menu) {
	fake::Server server;
	tfnet::Connection connection = connect(server, options_for(server));
	sign_on(connection, server);
	connection.subscriptions().menus = true;
	BitWriter too_short;
	too_short.write_u8(1);
	const Traffic traffic = deliver(connection, server,
		{menu_part("dropped ", true),
			UserMessageData{UserMessageNames::team_fortress_2().find("ShowMenu"), too_short.stream()},
			menu_part("1. Yes", false)});
	CHECK(menus_of(traffic) == std::vector<std::string>({"1. Yes"}));
	CHECK(connection.phase() == tfnet::Phase::InGame);
}

TEST(connection_drops_a_menu_that_grows_too_long) {
	fake::Server server;
	tfnet::Connection connection = connect(server, options_for(server));
	sign_on(connection, server);
	connection.subscriptions().menus = true;
	// 21 parts of 200 bytes: more than the 4096 a menu may have.
	std::vector<Message> parts;
	parts.reserve(22);
	for (int i = 0; i < 20; ++i) {
		parts.emplace_back(menu_part(std::string(200, 'x'), true));
	}
	parts.emplace_back(menu_part(std::string(200, 'y'), false));
	parts.emplace_back(menu_part("short", false));
	const Traffic traffic = deliver(connection, server, parts);
	CHECK(menus_of(traffic) == std::vector<std::string>({"short"}));
}

TEST(connection_poll_refuses_a_stats_interval_out_of_range) {
	fake::Server server;
	tfnet::Connection connection = connect(server, options_for(server));
	connection.subscriptions().stats_interval = 0ms;
	CHECK(fails_with(tfnet::ErrorKind::Argument, [&] { connection.poll(0ms); }));
	CHECK(connection.phase() == tfnet::Phase::Signon);
}

TEST(connection_ends_with_the_servers_disconnect) {
	fake::Server server;
	tfnet::Connection connection = connect(server, options_for(server));
	sign_on(connection, server);
	server.queue(DisconnectMessage{"Kicked by Console"});
	const Traffic traffic = exchange_until(connection, server, [](const Traffic &) { return false; });
	const auto ended = traffic.events_of<tfnet::DisconnectedEvent>();
	CHECK(ended.size() == 1 && ended.front()->cause == tfnet::DisconnectCause::Server &&
		ended.front()->reason == "Kicked by Console");
	CHECK(connection.phase() == tfnet::Phase::Disconnected);
	CHECK(fails_with(tfnet::ErrorKind::State, [&] { connection.poll(0ms); }));
}

TEST(connection_times_out_when_the_server_goes_silent) {
	fake::Server server;
	tfnet::ConnectOptions options = options_for(server);
	options.timeout = 200ms;
	tfnet::Connection connection = connect(server, options);
	sign_on(connection, server);
	const Clock::time_point silent_since = Clock::now();
	std::vector<tfnet::Event> events;
	while (connection.phase() != tfnet::Phase::Disconnected && Clock::now() - silent_since < 5s) {
		events = connection.poll(20ms);
	}
	const auto *ended = events.empty() ? nullptr : std::get_if<tfnet::DisconnectedEvent>(&events.back());
	CHECK(ended != nullptr && ended->cause == tfnet::DisconnectCause::Timeout);
	CHECK(Clock::now() - silent_since >= 200ms);
}

// During a signon the server may stay silent for SIGNON_TIME_OUT, longer
// than the timeout.
TEST(connection_waits_longer_for_a_silent_server_during_signon) {
	fake::Server server;
	tfnet::ConnectOptions options = options_for(server);
	options.timeout = 50ms;
	tfnet::Connection connection = connect(server, options);
	const Clock::time_point silent_since = Clock::now();
	while (Clock::now() - silent_since < 300ms) {
		for (const tfnet::Event &event : connection.poll(20ms)) {
			CHECK(!std::holds_alternative<tfnet::DisconnectedEvent>(event));
		}
	}
	CHECK(connection.phase() == tfnet::Phase::Signon);
	sign_on(connection, server);
	CHECK(connection.phase() == tfnet::Phase::InGame);
}
