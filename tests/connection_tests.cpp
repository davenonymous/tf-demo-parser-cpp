// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// libtfnet's connections against a made-up server on 127.0.0.1
// (fake_server.hpp): the handshake and the signon, the LAN guard of players,
// the subscriptions, cvar queries, what the server sends that cannot be
// read, its disconnect, its silence and the client's, a player's controls;
// and the checks of options and subscriptions, which need no server. The
// connection's side of the exchange is fake_connection.hpp's.
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "check.hpp"
#include "fake_connection.hpp"
#include "fake_server.hpp"
#include "net/private_address.hpp"
#include "tfdemo/encoder.hpp"
#include "tfdemo/gameevent.hpp"
#include "tfdemo/usermessage.hpp"
#include "tfnet/connection.hpp"

using namespace tfdemo;
using namespace std::chrono_literals;
using fake::kFirstTick;
using fake::kServerCount;
using fake::menu_part;
using fake::server_info;
using fake::server_tables;
using fake::Traffic;

namespace {

using Clock = std::chrono::steady_clock;

template <typename Call>
bool fails_with(tfnet::ErrorKind kind, Call &&call) {
	try {
		call();
	} catch (const tfnet::Error &error) {
		return error.kind() == kind;
	}
	return false;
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

// ---------------------------------------------------------------- LAN guard

TEST(lan_guard_knows_the_private_addresses) {
	using tfnet::detail::is_private_ipv4;
	using tfnet::detail::is_private_ipv6;
	for (const std::array<std::uint8_t, 4> &address :
		std::vector<std::array<std::uint8_t, 4>>{{127, 0, 0, 1}, {10, 1, 0, 36}, {172, 16, 0, 1}, {172, 31, 255, 255},
			{192, 168, 1, 10}, {169, 254, 0, 1}, {100, 64, 0, 1}, {100, 127, 255, 255}}) {
		CHECK(is_private_ipv4(address));
	}
	for (const std::array<std::uint8_t, 4> &address : std::vector<std::array<std::uint8_t, 4>>{{8, 8, 8, 8},
			 {172, 15, 0, 1}, {172, 32, 0, 1}, {192, 169, 0, 1}, {100, 63, 0, 1}, {100, 128, 0, 1}, {192, 0, 2, 1}}) {
		CHECK(!is_private_ipv4(address));
	}
	const std::array<std::uint8_t, 16> loopback = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
	const std::array<std::uint8_t, 16> unique_local = {0xFD, 0x12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
	const std::array<std::uint8_t, 16> link_local = {0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
	const std::array<std::uint8_t, 16> mapped_private = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 10, 0, 0, 1};
	const std::array<std::uint8_t, 16> mapped_public = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 8, 8, 8, 8};
	const std::array<std::uint8_t, 16> global = {0x20, 0x01, 0x0D, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
	const std::array<std::uint8_t, 16> unspecified = {};
	CHECK(is_private_ipv6(loopback) && is_private_ipv6(unique_local) && is_private_ipv6(link_local) &&
		is_private_ipv6(mapped_private));
	CHECK(!is_private_ipv6(mapped_public) && !is_private_ipv6(global) && !is_private_ipv6(unspecified));
}

// Refused before anything is sent: nothing listens at the address.
TEST(player_is_refused_an_address_that_is_not_private) {
	tfnet::ConnectOptions options;
	options.kind = tfnet::ConnectionKind::Player;
	options.address = "192.0.2.1:27015";
	options.version = "1";
	options.send_tables = server_tables();
	options.connect_timeout = 200ms;
	try {
		tfnet::Connection connection(options);
		CHECK(false);
	} catch (const tfnet::Error &error) {
		CHECK(error.kind() == tfnet::ErrorKind::Rejected);
		CHECK(std::string(error.what()).find("no private address") != std::string::npos);
		CHECK(std::string(error.what()).find("sv_lan 1") != std::string::npos);
	}
	// A spectator is not guarded: it waits for an answer that never comes,
	// or finds no route to the address (a host without a network).
	options.kind = tfnet::ConnectionKind::Spectator;
	try {
		tfnet::Connection connection(options);
		CHECK(false);
	} catch (const tfnet::Error &error) {
		CHECK(error.kind() == tfnet::ErrorKind::Timeout || error.kind() == tfnet::ErrorKind::Network);
	}
}

TEST(player_is_refused_a_secure_server) {
	fake::Server server(AuthProtocol::Steam, fake::Security::Secure);
	server.accept();
	try {
		tfnet::Connection connection(player_options_for(server));
		CHECK(false);
	} catch (const tfnet::Error &error) {
		CHECK(error.kind() == tfnet::ErrorKind::Rejected);
		CHECK(std::string(error.what()).find("secure server") != std::string::npos);
		CHECK(std::string(error.what()).find("sv_lan 1") != std::string::npos);
	}
	server.stop();
	CHECK(!server.join());  // the connect was never sent
}

// The SteamID and the secure byte come together: without them the challenge
// does not tell, which counts as secure.
TEST(player_is_refused_a_server_whose_challenge_does_not_tell_whether_it_is_secure) {
	fake::Server server(AuthProtocol::Steam, fake::Security::Unknown);
	server.accept();
	try {
		tfnet::Connection connection(player_options_for(server));
		CHECK(false);
	} catch (const tfnet::Error &error) {
		CHECK(error.kind() == tfnet::ErrorKind::Rejected);
		CHECK(std::string(error.what()).find("does not tell whether the server is secure") != std::string::npos);
	}
	server.stop();
	CHECK(!server.join());  // the connect was never sent
}

TEST(player_joins_a_server_on_sv_lan_1_with_its_password) {
	fake::Server server(AuthProtocol::Steam);
	tfnet::ConnectOptions options = player_options_for(server);
	options.password = "secret";
	tfnet::Connection connection = connect(server, options);
	CHECK(server.connect_request().password == "secret");
	CHECK(server.connect_request().auth_protocol() == AuthProtocol::Steam);
	sign_on(connection, server);
	CHECK(connection.phase() == tfnet::Phase::InGame);
}

// --------------------------------------------------------------- cvar queries

namespace {

std::vector<const RespondCvarValueMessage *> responses_of(const Traffic &traffic) {
	return traffic.messages_of<RespondCvarValueMessage>();
}

// Queries the cvars, cookie 1 up, and exchanges until the answers to all but
// the unanswered ones arrived.
Traffic query_cvars(
	tfnet::Connection &connection, fake::Server &server, const std::vector<std::string> &names, std::size_t answered) {
	std::vector<Message> queries;
	for (std::size_t i = 0; i < names.size(); ++i) {
		queries.emplace_back(GetCvarValueMessage{static_cast<std::int32_t>(i + 1), names[i]});
	}
	const Traffic delivered = deliver(connection, server, queries);
	return exchange_until(
		connection, server, [&](const Traffic &traffic) { return responses_of(traffic).size() >= answered; },
		delivered);
}

}  // namespace

TEST(connection_answers_cvar_queries_from_its_answers_and_user_info) {
	fake::Server server;
	tfnet::ConnectOptions options = options_for(server);
	options.user_info["cl_interp"] = "0.1";
	options.cvar_answers["sv_cheats"] = std::string("0");
	options.cvar_answers["cl_interp"] = std::string("0.05");  // before user info
	options.cvar_answers["status"] = tfnet::CvarStatus::NotValid;
	options.cvar_answers["sv_password"] = tfnet::CvarStatus::Protected;
	options.cvar_answers["mat_dxlevel"] = tfnet::CvarStatus::Unanswered;
	tfnet::Connection connection = connect(server, options);
	sign_on(connection, server);
	connection.subscriptions().cvar_queries = true;
	const Traffic traffic = query_cvars(connection, server,
		{"sv_cheats", "cl_interp", "cl_updaterate", "status", "sv_password", "mat_dxlevel", "unknown"}, 6);
	const auto responses = responses_of(traffic);
	CHECK_EQUAL(responses.size(), 6u);
	const auto response = [&](const std::string &name) -> const RespondCvarValueMessage * {
		for (const RespondCvarValueMessage *found : responses) {
			if (found->name == name) {
				return found;
			}
		}
		return nullptr;
	};
	CHECK(response("sv_cheats") && response("sv_cheats")->status == CvarQueryStatus::ValueIntact &&
		response("sv_cheats")->value == "0" && response("sv_cheats")->cookie == 1);
	CHECK(response("cl_interp") && response("cl_interp")->value == "0.05");
	CHECK(response("cl_updaterate") && response("cl_updaterate")->status == CvarQueryStatus::ValueIntact &&
		response("cl_updaterate")->value == "66");
	CHECK(response("status") && response("status")->status == CvarQueryStatus::NotACvar);
	CHECK(response("sv_password") && response("sv_password")->status == CvarQueryStatus::CvarProtected);
	CHECK(response("unknown") && response("unknown")->status == CvarQueryStatus::CvarNotFound);
	CHECK(response("mat_dxlevel") == nullptr);
	// Every query is reported with its answer, also the unanswered one.
	const auto queries = traffic.events_of<tfnet::CvarQueryEvent>();
	CHECK_EQUAL(queries.size(), 7u);
	CHECK(queries.size() == 7 && queries[0]->name == "sv_cheats" && queries[0]->cookie == 1 &&
		queries[0]->answer == tfnet::CvarAnswer(std::string("0")));
	CHECK(queries.size() == 7 && queries[5]->name == "mat_dxlevel" &&
		queries[5]->answer == tfnet::CvarAnswer(tfnet::CvarStatus::Unanswered));
	CHECK(queries.size() == 7 && queries[6]->answer == tfnet::CvarAnswer(tfnet::CvarStatus::NotFound));
}

TEST(connection_changes_a_cvar_answer_while_connected) {
	fake::Server server;
	tfnet::Connection connection = connect(server, options_for(server));
	sign_on(connection, server);
	CHECK(fails_with(
		tfnet::ErrorKind::Argument, [&] { connection.set_cvar_answer("sv_cheats", std::string("a\0b", 3)); }));
	connection.set_cvar_answer("sv_cheats", std::string("1"));
	Traffic traffic = query_cvars(connection, server, {"sv_cheats"}, 1);
	CHECK(responses_of(traffic).size() == 1 && responses_of(traffic).front()->value == "1");
	CHECK(traffic.events_of<tfnet::CvarQueryEvent>().empty());  // not subscribed
	connection.set_cvar_answer("sv_cheats", tfnet::CvarStatus::Protected);
	traffic = query_cvars(connection, server, {"sv_cheats"}, 1);
	CHECK(responses_of(traffic).size() == 1 && responses_of(traffic).front()->status == CvarQueryStatus::CvarProtected);
}

// ------------------------------------------------------------ own entity

namespace {

// The indices of the entities of the frames reported.
std::vector<int> frame_indices(const Traffic &traffic) {
	std::vector<int> indices;
	for (const tfnet::EntityFrameEvent *frame : traffic.events_of<tfnet::EntityFrameEvent>()) {
		for (const tfnet::EntityReport &entity : frame->entities) {
			indices.push_back(entity.index);
		}
	}
	return indices;
}

}  // namespace

TEST(player_selects_its_own_entity_across_level_changes) {
	fake::Server server(AuthProtocol::Steam);
	tfnet::Connection connection = connect(server, player_options_for(server));
	connection.subscriptions().entities.insert(tfnet::EntitySelector::self());
	Traffic traffic = sign_on(connection, server, server_info(2));
	CHECK(frame_indices(traffic) == std::vector<int>({3}));
	// The level change: the signon again, with another slot.
	ServerInfoMessage next_map = server_info(4);
	next_map.server_count = kServerCount + 1;
	server.queue(SignonStateMessage{SignonState::ChangeLevel, kServerCount});
	server.queue(SignonStateMessage{SignonState::Connected, -1});
	server.queue(next_map);
	server.queue(SignonStateMessage{SignonState::New, kServerCount + 1});
	server.queue(SignonStateMessage{SignonState::PreSpawn, kServerCount + 1});
	server.queue(SignonStateMessage{SignonState::Spawn, kServerCount + 1});
	server.queue(NetTickMessage{kFirstTick + 10, 0.015f, 0.0f});
	PacketEntitiesContent full_update;
	full_update.max_entries = 1;
	server.queue(encode_packet_entities(*server_tables(), full_update));
	traffic = exchange_until(
		connection, server, [](const Traffic &sent) { return !sent.events_of<tfnet::InGameEvent>().empty(); });
	CHECK(!traffic.events_of<tfnet::LevelChangeEvent>().empty());
	CHECK(frame_indices(traffic) == std::vector<int>({5}));
}

TEST(spectator_has_no_entity_of_its_own) {
	fake::Server server;
	tfnet::Connection connection = connect(server, options_for(server));
	connection.subscriptions().entities.insert(tfnet::EntitySelector::self());
	CHECK(fails_with(tfnet::ErrorKind::State, [&] { connection.poll(0ms); }));
	CHECK(connection.phase() == tfnet::Phase::Signon);
}

// ----------------------------------------------------------------- menus

TEST(connection_reads_the_items_of_a_menu) {
	fake::Server server;
	tfnet::Connection connection = connect(server, options_for(server));
	sign_on(connection, server);
	connection.subscriptions().menus = true;
	const std::uint16_t keys = (1u << 0) | (1u << 9);  // keys 1 and 0
	const Traffic traffic = deliver(
		connection, server, {menu_part("Vote\n->1. Yes\n2. No\n \n", true), menu_part("->0. Exit\n", false, keys)});
	const auto menus = traffic.events_of<tfnet::MenuEvent>();
	CHECK(menus.size() == 1);
	if (menus.size() != 1) {
		return;
	}
	CHECK(menus.front()->text == "Vote\n->1. Yes\n2. No\n \n->0. Exit\n" && menus.front()->keys == keys);
	const std::vector<tfnet::MenuItem> &items = menus.front()->items;
	CHECK(items.size() == 3);
	if (items.size() != 3) {
		return;
	}
	CHECK(items[0].key == 1 && items[0].text == "Yes" && items[0].selectable);
	CHECK(items[1].key == 2 && items[1].text == "No" && !items[1].selectable);
	CHECK(items[2].key == 0 && items[2].text == "Exit" && items[2].selectable);
}

// --------------------------------------------------------------- silence

TEST(connection_sends_nothing_while_silent) {
	fake::Server server;
	tfnet::ConnectOptions options = options_for(server);
	options.timeout = 100ms;
	tfnet::Connection connection = connect(server, options);
	sign_on(connection, server);
	CHECK(fails_with(tfnet::ErrorKind::Argument, [&] { connection.silence(0ms); }));
	CHECK(fails_with(tfnet::ErrorKind::Argument, [&] { connection.silence(tfnet::kMaxDuration + 1ms); }));
	connection.silence(400ms);
	const Clock::time_point silent_since = Clock::now();
	server.receive(20ms);  // what was sent before
	// The server stays silent too, longer than the timeout: the client's own
	// silence does not count.
	std::vector<ClientMessage> sent;
	while (Clock::now() - silent_since < 350ms) {
		for (const tfnet::Event &event : connection.poll(10ms)) {
			CHECK(!std::holds_alternative<tfnet::DisconnectedEvent>(event));
		}
		for (ClientMessage &message : server.receive(0ms)) {
			sent.push_back(std::move(message));
		}
	}
	CHECK(sent.empty());
	CHECK(connection.phase() == tfnet::Phase::InGame);
	// Then it carries on.
	const Traffic traffic = exchange_until(
		connection, server, [](const Traffic &after) { return !after.messages_of<NetTickMessage>().empty(); });
	CHECK(!traffic.messages_of<NetTickMessage>().empty());
	CHECK(connection.phase() == tfnet::Phase::InGame);
}

// What the server sends during the silence is handled, its answer goes out
// once the silence ends, and the timeout counts from there.
TEST(connection_answers_after_its_silence_and_times_out_from_its_end) {
	fake::Server server;
	tfnet::ConnectOptions options = options_for(server);
	options.timeout = 100ms;
	tfnet::Connection connection = connect(server, options);
	sign_on(connection, server);
	connection.subscriptions().cvar_queries = true;
	connection.silence(300ms);
	const Clock::time_point silence_ends = Clock::now() + 300ms;
	server.receive(20ms);  // what was sent before
	server.queue(GetCvarValueMessage{1, "sv_cheats"});
	server.transmit();  // the server's last packet
	Traffic traffic;
	std::optional<Clock::time_point> answered_at;
	while (connection.phase() != tfnet::Phase::Disconnected && Clock::now() < silence_ends + 5s) {
		for (tfnet::Event &event : connection.poll(10ms)) {
			CHECK(!std::holds_alternative<tfnet::CvarQueryEvent>(event) || Clock::now() < silence_ends);
			traffic.events.push_back(std::move(event));
		}
		for (ClientMessage &message : server.receive(0ms)) {
			if (std::holds_alternative<RespondCvarValueMessage>(message) && !answered_at) {
				answered_at = Clock::now();
			}
			traffic.messages.push_back(std::move(message));
		}
	}
	const Clock::time_point ended_at = Clock::now();
	CHECK(traffic.events_of<tfnet::CvarQueryEvent>().size() == 1);
	CHECK(answered_at && *answered_at >= silence_ends);
	const auto ended = traffic.events_of<tfnet::DisconnectedEvent>();
	CHECK(ended.size() == 1 && ended.front()->cause == tfnet::DisconnectCause::Timeout);
	CHECK(ended_at >= silence_ends + 100ms);
}

TEST(connection_sends_no_disconnect_while_silent) {
	fake::Server server;
	tfnet::Connection connection = connect(server, options_for(server));
	sign_on(connection, server);
	connection.silence(1s);
	server.receive(20ms);  // what was sent before
	connection.disconnect();
	const std::vector<tfnet::Event> events = connection.poll(0ms);
	const auto *ended = events.empty() ? nullptr : std::get_if<tfnet::DisconnectedEvent>(&events.back());
	CHECK(ended != nullptr && ended->cause == tfnet::DisconnectCause::Local);
	CHECK(server.receive(100ms).empty());
	CHECK(fails_with(tfnet::ErrorKind::State, [&] { connection.silence(100ms); }));
}

// --------------------------------------------------------------- controls

TEST(player_keeps_a_pending_impulse_and_weapon_select_until_a_user_command_carries_them) {
	fake::Server server(AuthProtocol::Steam);
	tfnet::Connection connection = connect(server, player_options_for(server));
	sign_on(connection, server);
	server.receive(20ms);  // the user commands sent before
	tfnet::Controls select;
	select.impulse = 201;
	select.weapon_select = 7;
	connection.set_controls(select);
	tfnet::Controls attack;
	attack.buttons = Button::Attack;
	connection.set_controls(attack);
	const Traffic traffic =
		exchange_until(connection, server, [](const Traffic &sent) { return new_commands_of(sent).size() >= 2; });
	const std::vector<UserCommand> commands = new_commands_of(traffic);
	CHECK(commands.size() >= 2);
	if (commands.size() < 2) {
		return;
	}
	CHECK(commands[0].impulse == 201 && commands[0].weapon_select == 7 && commands[0].buttons == Button::Attack);
	CHECK(commands[1].impulse == 0 && commands[1].weapon_select == 0 && commands[1].buttons == Button::Attack);
}
