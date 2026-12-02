// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// The server tools (tfsourcetv, tfplayer) without a server: sessions of
// tfplayer against the made-up server of fake_connection.hpp (its holds,
// weapon select, menu choice and the end of its command lines), the menu
// lines' subscription, its parsers, and the commands each tool names.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "check.hpp"
#include "fake_connection.hpp"
#include "fake_server.hpp"
#include "json.hpp"
#include "tfdemo/client_messages.hpp"
#include "tfnet/connection.hpp"
#include "tfplayer/player.hpp"
#include "tfplayer/tool.hpp"
#include "tfsourcetv/tool.hpp"

using namespace tfdemo;
using namespace std::chrono_literals;

namespace {

using Clock = std::chrono::steady_clock;

// What a session of tfplayer printed, and what the server received.
struct PlayerRun {
	cli::Ending ending = cli::Ending::Error;
	std::vector<cli::JsonValue> reports;
	std::vector<ClientMessage> received;

	// The type of each report, in order.
	std::vector<std::string> types() const {
		std::vector<std::string> types;
		types.reserve(reports.size());
		for (const cli::JsonValue &report : reports) {
			types.push_back(text_of(report, "type"));
		}
		return types;
	}
	// The buttons of each controls line, in order.
	std::vector<std::vector<std::string>> controls() const {
		std::vector<std::vector<std::string>> controls;
		for (const cli::JsonValue &report : reports) {
			if (text_of(report, "type") != "controls") {
				continue;
			}
			std::vector<std::string> buttons;
			for (const cli::JsonValue &button : *report.member("buttons")->array()) {
				buttons.push_back(std::get<std::string>(button.value));
			}
			controls.push_back(buttons);
		}
		return controls;
	}
	std::vector<UserCommand> user_commands() const { return fake::new_commands_of(fake::Traffic{{}, received}); }
	// The console commands the server received, in order.
	std::vector<std::string> console_commands() const {
		std::vector<std::string> commands;
		for (const ClientMessage &message : received) {
			if (const auto *command = std::get_if<StringCmdMessage>(&message)) {
				commands.push_back(command->command);
			}
		}
		return commands;
	}

	static std::string text_of(const cli::JsonValue &report, const std::string &name) {
		const cli::JsonValue *member = report.member(name);
		const auto *text = member ? std::get_if<std::string>(&member->value) : nullptr;
		return text ? *text : "";
	}
};

// Lets the server send and receive on a thread of its own while a session
// runs on the test's, until it is destroyed; then received() has what came.
class ServerPump {
public:
	explicit ServerPump(fake::Server &server)
		: thread_([this, &server] {
			  while (!stopped_) {
				  server.transmit();
				  for (ClientMessage &message : server.receive(5ms)) {
					  received_.push_back(std::move(message));
				  }
			  }
		  }) {}
	~ServerPump() { stop(); }
	ServerPump(const ServerPump &) = delete;
	ServerPump &operator=(const ServerPump &) = delete;

	// Stops the thread; what the server received.
	std::vector<ClientMessage> received() {
		stop();
		return received_;
	}

private:
	void stop() {
		stopped_ = true;
		if (thread_.joinable()) {
			thread_.join();
		}
	}

	std::atomic<bool> stopped_{false};
	std::vector<ClientMessage> received_;
	std::thread thread_;
};

// Runs a tfplayer session of `commands` (and `command_lines`, as if on
// stdin) on a player that the server signs on, then sends `first`; the
// server goes on exchanging packets with the player until the session
// ended.
PlayerRun run_player(const std::vector<std::string> &commands, const std::vector<Message> &first = {},
	std::istream *command_lines = nullptr, const std::map<std::string, std::string> &user_info = {}) {
	const cli::Tool tool = cli::player_tool();
	cli::PlayerState state;
	cli::PlayerExtension player(state);
	cli::Arguments arguments;
	arguments.seconds = 5s;  // the most a run may take
	for (const std::string &text : commands) {
		cli::ParsedCommand parsed = cli::parse_command(tool, player, text);
		CHECK(parsed.command.has_value());
		if (parsed.command) {
			arguments.commands.push_back(std::move(*parsed.command));
		}
	}
	fake::Server server(AuthProtocol::Steam);
	tfnet::ConnectOptions options = fake::player_options_for(server);
	options.user_info = user_info;
	tfnet::Connection connection = fake::connect(server, options);
	fake::queue_sign_on(server);
	for (const Message &message : first) {
		server.queue(message);
	}
	std::ostringstream output;
	cli::Output out(false, output);
	PlayerRun run;
	ServerPump pump(server);
	run.ending = cli::run_session(tool, player, arguments, out, connection, command_lines);
	run.received = pump.received();
	std::istringstream lines(output.str());
	for (std::string line; std::getline(lines, line);) {
		run.reports.push_back(cli::parse_json(line));
	}
	return run;
}

template <typename Call>
bool refuses(Call &&call) {
	try {
		call();
	} catch (const cli::BadValue &) {
		return true;
	}
	return false;
}

// The commands of a tool's command list ("say:, raw:, ..., quit").
std::vector<std::string> names_in(const std::string &command_list) {
	std::vector<std::string> names;
	std::istringstream list(command_list);
	for (std::string name; std::getline(list, name, ',');) {
		names.push_back(name.substr(name.find_first_not_of(' ')));
	}
	return names;
}

// Whether the tool knows the command `name`, with or without a valid
// argument: anything but "not a command" and "unknown command".
bool knows_command(const cli::Tool &tool, const cli::SessionExtension &extension, const std::string &name) {
	const cli::ParsedCommand parsed = cli::parse_command(tool, extension, name);
	return parsed.command ||
		(parsed.error.rfind("not a command", 0) != 0 && parsed.error.rfind("unknown command", 0) != 0);
}

}  // namespace

// ------------------------------------------------------------ sessions

TEST(player_hold_releases_only_its_own_buttons) {
	const PlayerRun run = run_player({"buttons:forward", "hold:forward+jump:100", "wait:100", "quit"});
	CHECK(run.ending == cli::Ending::Quit);
	const std::vector<std::vector<std::string>> expected = {{"forward"}, {"jump", "forward"}, {"forward"}};
	CHECK(run.controls() == expected);
	const std::vector<UserCommand> commands = run.user_commands();
	bool held_both = false;
	for (const UserCommand &command : commands) {
		held_both = held_both || command.buttons == (Button::Forward | Button::Jump);
	}
	CHECK(held_both);
	CHECK(!commands.empty() && commands.back().buttons == Button::Forward);
}

// A user command every 500 milliseconds: the hold ends before one went out.
TEST(player_weapon_select_survives_the_controls_changes_after_it) {
	const PlayerRun run =
		run_player({"weapon:7", "hold:jump:30", "wait:600", "quit"}, {}, nullptr, {{"cl_cmdrate", "2"}});
	CHECK(run.ending == cli::Ending::Quit);
	int selects = 0;
	for (const UserCommand &command : run.user_commands()) {
		selects += command.weapon_select == 7 ? 1 : 0;
	}
	CHECK_EQUAL(selects, 1);
}

TEST(player_menu_chooses_the_first_item_that_can_be_chosen) {
	// Item 1 contains "Exit" but cannot be chosen; the tenth item's key is 0.
	const std::uint16_t keys = (1u << 1) | (1u << 9);  // keys 2 and 0
	const PlayerRun run = run_player({"wait:100", "menu:Nothing", "menu:Exit", "menu:Exit", "wait:100", "quit"},
		{fake::menu_part("Vote\n1. Exit now\n->2. Stay\n \n->0. Exit\n", false, keys)});
	CHECK(run.ending == cli::Ending::Quit);
	const std::vector<std::string> expected = {"menuselect 10"};
	CHECK(run.console_commands() == expected);
	std::vector<std::string> errors;
	for (const cli::JsonValue &report : run.reports) {
		if (PlayerRun::text_of(report, "type") == "error") {
			errors.push_back(PlayerRun::text_of(report, "message"));
		}
	}
	const std::vector<std::string> expected_errors = {
		"menu:Nothing: no item of the last menu that can be chosen contains \"Nothing\"",
		"menu:Exit: no menu to choose from"};
	CHECK(errors == expected_errors);
	// No menu line: menus are not reported without --menus.
	for (const std::string &type : run.types()) {
		CHECK(type != "menu");
	}
}

TEST(session_waits_for_the_last_delay_when_its_command_lines_end) {
	std::istringstream command_lines("hold:forward:300\n");
	const Clock::time_point started = Clock::now();
	const PlayerRun run = run_player({}, {}, &command_lines);
	CHECK(run.ending == cli::Ending::Stdin);
	CHECK(Clock::now() - started >= 300ms);
	const std::vector<std::vector<std::string>> expected = {{"forward"}, {}};
	CHECK(run.controls() == expected);
	bool walked = false;
	for (const UserCommand &command : run.user_commands()) {
		walked = walked || command.buttons == Button::Forward;
	}
	CHECK(walked);
}

// ------------------------------------------------------------ commands

TEST(player_reports_menus_only_while_subscribed_to_them) {
	fake::Server server(AuthProtocol::Steam);
	tfnet::Connection connection = fake::connect(server, fake::player_options_for(server));
	std::ostringstream output;
	cli::Output out(false, output);
	cli::SessionContext context(connection, out);
	const cli::Tool tool = cli::player_tool();
	cli::PlayerState state;
	cli::PlayerExtension player(state);
	const tfnet::Event menu = tfnet::MenuEvent{};
	// handle_event is true for a menu it leaves unreported.
	CHECK(player.handle_event(context, menu));
	for (const std::string text : {"subscribe:menus", "unsubscribe:menus ", "subscribe:menus "}) {
		const cli::ParsedCommand parsed = cli::parse_command(tool, player, text);
		CHECK(parsed.command.has_value());
		if (!parsed.command) {
			return;
		}
		parsed.command->run(context);
		const bool on = text.rfind("subscribe:", 0) == 0;
		CHECK(player.handle_event(context, menu) == !on);
		CHECK(parsed.command->text == (on ? "subscribe:menus" : "unsubscribe:menus"));
	}
	CHECK(!cli::parse_command(tool, player, "subscribe:menus x").command);
}

TEST(server_tools_know_every_command_they_list) {
	const cli::Tool sourcetv = cli::sourcetv_tool();
	cli::SessionExtension shared_only;
	for (const std::string &name : names_in(sourcetv.command_list)) {
		CHECK(knows_command(sourcetv, shared_only, name));
	}
	CHECK(!knows_command(sourcetv, shared_only, "buttons:"));
	const cli::Tool player_tool = cli::player_tool();
	cli::PlayerState state;
	const cli::PlayerExtension player(state);
	for (const std::string &name : names_in(player_tool.command_list)) {
		CHECK(knows_command(player_tool, player, name));
	}
}

// ------------------------------------------------------------ parsers

TEST(player_parses_buttons) {
	CHECK_EQUAL(cli::buttons_of("forward+jump"), Button::Forward | Button::Jump);
	CHECK_EQUAL(cli::buttons_of("attack3"), Button::Attack3);
	const std::vector<std::string> names = {"jump", "forward"};
	CHECK(cli::button_names_of(Button::Forward | Button::Jump) == names);
	CHECK(cli::button_names_of(0).empty());
	for (const std::string refused : {"", "fly", "forward+", "Forward"}) {
		CHECK(refuses([&] { cli::buttons_of(refused); }));
	}
}

TEST(player_parses_cvar_answers) {
	const auto value = cli::cvar_answer_of("cl_language=english");
	CHECK(value.first == "cl_language" && value.second == tfnet::CvarAnswer(std::string("english")));
	// The first of '=' and ':' separates.
	const auto with_colon = cli::cvar_answer_of("name=a:b");
	CHECK(with_colon.first == "name" && with_colon.second == tfnet::CvarAnswer(std::string("a:b")));
	const auto unanswered = cli::cvar_answer_of("sv_cheats:unanswered");
	CHECK(unanswered.first == "sv_cheats" && unanswered.second == tfnet::CvarAnswer(tfnet::CvarStatus::Unanswered));
	for (const std::string refused : {"cl_language", "=english", "cl_language:missing"}) {
		CHECK(refuses([&] { cli::cvar_answer_of(refused); }));
	}
}

TEST(player_parses_steam_ids) {
	CHECK_EQUAL(cli::steam_id_of("76561197960265729"), 76561197960265729ull);
	// A game server's (account type 4), account 0, universe 0, not decimal.
	for (const std::string refused :
		{"90071992547409921", "76561197960265728", "4503599627370497", "0x110000100000001", "76561197960265729 ", ""}) {
		CHECK(refuses([&] { cli::steam_id_of(refused); }));
	}
}
