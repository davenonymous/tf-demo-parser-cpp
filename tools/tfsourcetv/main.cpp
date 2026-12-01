// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// tfsourcetv: watches a server's SourceTV as a spectator and prints what it
// is sent, as JSON lines (or one JSON document), for tests and scripts.
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iostream>
#include <locale>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "json.hpp"
#include "tfdemo/version.hpp"
#include "tfnet/connection.hpp"
#include "values.hpp"

namespace {

using namespace tfnet;
using tfdemo::cli::JsonWriter;
using Clock = std::chrono::steady_clock;

constexpr const char *kUsage = R"(usage: tfsourcetv <host:port> --tables <demo.dem> [options] [command...]

Connects to a server's SourceTV (its tv_port) as a spectator and prints what
it is sent as JSON lines: the connection's steps, and the sources subscribed
to. The demo is one the server recorded (tv_record): SourceTV sends no send
tables, and refuses a client whose tables differ from its own.

options:
  --tables DEMO        the send tables of the server's build (required)
  --seconds N          end after N seconds (fractions allowed)
  --stdin              also read commands from stdin, one per line; its end ends the session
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

enum class Ending { Seconds, Quit, Stdin, Server, Timeout, Error, Signal };

const char *ending_name(Ending ending) {
	switch (ending) {
	case Ending::Seconds: return "seconds";
	case Ending::Quit: return "quit";
	case Ending::Stdin: return "stdin";
	case Ending::Server: return "disconnected";
	case Ending::Timeout: return "timeout";
	case Ending::Error: return "error";
	case Ending::Signal: return "signal";
	}
	return "error";
}

int exit_code_of(Ending ending) {
	switch (ending) {
	case Ending::Seconds: return 0;
	case Ending::Quit: return 3;
	case Ending::Stdin: return 4;
	case Ending::Server: return 5;
	case Ending::Timeout: return 6;
	case Ending::Error: return 1;
	case Ending::Signal: return 130;
	}
	return 1;
}

// --------------------------------------------------------------- commands

struct Say {
	std::string text;
};
struct Raw {
	std::string command;
};
struct Wait {
	std::chrono::milliseconds duration;
};
struct Dump {
	std::string file;
};
struct Subscribe {
	bool on = true;
	std::string source;
	std::string argument;
};
struct Quit {};

using Command = std::variant<Say, Raw, Wait, Dump, Subscribe, Quit>;

// A command, or why the text is none.
struct ParsedCommand {
	std::optional<Command> command;
	std::string error;
};

// Apple's libc++ has no std::from_chars for double, so a stream in the classic
// locale reads the number. As from_chars does, it takes no leading whitespace,
// no '+' and no text after the number.
std::optional<double> number_of(const std::string &text) {
	if (text.empty() || text.front() == '+') {
		return std::nullopt;
	}
	std::istringstream stream(text);
	stream.imbue(std::locale::classic());
	double value = 0;
	stream >> std::noskipws >> value;
	if (stream.fail() || stream.peek() != std::istringstream::traits_type::eof()) {
		return std::nullopt;
	}
	return value;
}

// The seconds the options and commands take: from 0.001 (one millisecond) up
// to 24 hours.
constexpr double kMinSeconds = 0.001;
const double kMaxSeconds = std::chrono::duration<double>(kMaxDuration).count();

std::optional<std::chrono::milliseconds> duration_of(const std::string &text) {
	const std::optional<double> seconds = number_of(text);
	if (!seconds || !std::isfinite(*seconds) || *seconds < kMinSeconds || *seconds > kMaxSeconds) {
		return std::nullopt;
	}
	return std::chrono::milliseconds(std::llround(*seconds * 1000.0));
}

const std::string kSecondsRange = "seconds from 0.001 to 86400";

std::optional<int> integer_of(const std::string &text) {
	int value = 0;
	const char *end = text.data() + text.size();
	const auto result = std::from_chars(text.data(), end, value);
	if (result.ec != std::errc() || result.ptr != end) {
		return std::nullopt;
	}
	return value;
}

const std::vector<std::string> kSourcesWithArgument = {"entity", "prop", "event", "stats"};
const std::vector<std::string> kSourcesWithout = {"events", "user-messages", "chat", "menus", "convars", "prints"};

bool contains(const std::vector<std::string> &names, const std::string &name) {
	return std::find(names.begin(), names.end(), name) != names.end();
}

std::string check_subscription(const std::string &source, const std::string &argument, bool on) {
	if (contains(kSourcesWithout, source)) {
		return argument.empty() ? "" : source + " takes no argument";
	}
	if (!contains(kSourcesWithArgument, source)) {
		return "unknown source \"" + source + "\"";
	}
	if (argument.empty() && !(source == "stats" && !on)) {
		return source + " needs an argument";
	}
	if (source == "stats" && on && !duration_of(argument)) {
		return "stats needs " + kSecondsRange;
	}
	return "";
}

ParsedCommand parse_command(const std::string &text) {
	if (text.find('\0') != std::string::npos) {
		return {std::nullopt, "a command holds a NUL"};
	}
	if (text == "quit") {
		return {Quit{}, ""};
	}
	const std::size_t colon = text.find(':');
	if (colon == std::string::npos) {
		return {
			std::nullopt, "not a command: \"" + text + "\" (say:, raw:, wait:, dump:, subscribe:, unsubscribe:, quit)"};
	}
	const std::string prefix = text.substr(0, colon);
	const std::string rest = text.substr(colon + 1);
	if (prefix == "say") {
		return {Say{rest}, ""};
	}
	if (prefix == "raw") {
		if (rest.empty()) {
			return {std::nullopt, "raw: needs a command"};
		}
		return {Raw{rest}, ""};
	}
	if (prefix == "wait") {
		const auto milliseconds = integer_of(rest);
		if (!milliseconds || *milliseconds < 0) {
			return {std::nullopt, "wait: needs milliseconds, not \"" + rest + "\""};
		}
		return {Wait{std::chrono::milliseconds(*milliseconds)}, ""};
	}
	if (prefix == "dump") {
		if (rest.empty()) {
			return {std::nullopt, "dump: needs a file"};
		}
		return {Dump{rest}, ""};
	}
	if (prefix == "subscribe" || prefix == "unsubscribe") {
		const std::size_t space = rest.find(' ');
		Subscribe subscribe{
			prefix == "subscribe", rest.substr(0, space), space == std::string::npos ? "" : rest.substr(space + 1)};
		const std::string error = check_subscription(subscribe.source, subscribe.argument, subscribe.on);
		if (!error.empty()) {
			return {std::nullopt, prefix + ": " + error};
		}
		return {subscribe, ""};
	}
	return {std::nullopt, "unknown command \"" + prefix + ":\""};
}

// A command as it is written.
std::string text_of(const Command &command) {
	if (const auto *say = std::get_if<Say>(&command)) {
		return "say:" + say->text;
	}
	if (const auto *raw = std::get_if<Raw>(&command)) {
		return "raw:" + raw->command;
	}
	if (const auto *wait = std::get_if<Wait>(&command)) {
		return "wait:" + std::to_string(wait->duration.count());
	}
	if (const auto *dump = std::get_if<Dump>(&command)) {
		return "dump:" + dump->file;
	}
	if (const auto *subscribe = std::get_if<Subscribe>(&command)) {
		return (subscribe->on ? "subscribe:" : "unsubscribe:") + subscribe->source +
			(subscribe->argument.empty() ? "" : " " + subscribe->argument);
	}
	return "quit";
}

EntitySelector selector_of(const std::string &text) {
	if (const auto index = integer_of(text); index && *index >= 0) {
		return EntitySelector::index(*index);
	}
	return EntitySelector::of_class(text);
}

// Applies a checked subscription. An Error of kind Argument for one event
// unsubscribed while subscribed to all.
void apply(Subscriptions &subscriptions, const Subscribe &command) {
	const std::string &argument = command.argument;
	if (command.source == "entity") {
		command.on ? (void)subscriptions.entities.insert(selector_of(argument))
				   : (void)subscriptions.entities.erase(selector_of(argument));
	} else if (command.source == "prop") {
		auto &props = subscriptions.props;
		props.erase(std::remove(props.begin(), props.end(), argument), props.end());
		if (command.on) {
			props.push_back(argument);
		}
	} else if (command.source == "events") {
		subscriptions.subscribe_all_events(command.on);
	} else if (command.source == "event") {
		subscriptions.subscribe_event(argument, command.on);
	} else if (command.source == "user-messages") {
		subscriptions.user_messages = command.on;
	} else if (command.source == "chat") {
		subscriptions.chat = command.on;
	} else if (command.source == "menus") {
		subscriptions.menus = command.on;
	} else if (command.source == "convars") {
		subscriptions.convars = command.on;
	} else if (command.source == "prints") {
		subscriptions.prints = command.on;
	} else if (command.source == "stats") {
		// A checked subscription: on, its argument is a duration.
		subscriptions.subscribe_stats(command.on ? duration_of(argument) : std::nullopt);
	}
}

// -------------------------------------------------------------- arguments

struct Arguments {
	std::string address;
	std::string tables;
	std::optional<std::chrono::milliseconds> seconds;
	bool stdin_commands = false;
	bool document = false;
	std::string name = "tfsourcetv";
	std::optional<std::string> version;
	std::chrono::milliseconds timeout{30000};
	std::map<std::string, std::string> user_info;
	std::vector<Subscribe> subscriptions;
	std::vector<Command> commands;
};

[[noreturn]] void usage_error(const std::string &message) {
	std::cerr << "tfsourcetv: " << message << "\n\n" << kUsage;
	std::exit(2);
}

Arguments parse_arguments(int argc, char **argv) {
	Arguments args;
	std::vector<std::string> positional;
	const auto value_of = [&](int &i, const std::string &option) -> std::string {
		if (i + 1 >= argc) {
			usage_error(option + " needs a value");
		}
		return argv[++i];
	};
	const auto subscribe = [&](const std::string &source, const std::string &argument) {
		const std::string error = check_subscription(source, argument, true);
		if (!error.empty()) {
			usage_error(error);
		}
		args.subscriptions.push_back(Subscribe{true, source, argument});
	};
	for (int i = 1; i < argc; ++i) {
		const std::string word = argv[i];
		if (word == "-h" || word == "--help") {
			std::cout << kUsage;
			std::exit(0);
		} else if (word == "--version-info") {
			std::cout << "tfsourcetv " << TFDEMO_VERSION_STRING << "\n";
			std::exit(0);
		} else if (word == "--tables") {
			args.tables = value_of(i, word);
		} else if (word == "--seconds") {
			args.seconds = duration_of(value_of(i, word));
			if (!args.seconds) {
				usage_error("--seconds needs " + kSecondsRange);
			}
		} else if (word == "--stdin") {
			args.stdin_commands = true;
		} else if (word == "--document") {
			args.document = true;
		} else if (word == "--name") {
			args.name = value_of(i, word);
		} else if (word == "--version") {
			args.version = value_of(i, word);
		} else if (word == "--timeout") {
			const auto timeout = duration_of(value_of(i, word));
			if (!timeout) {
				usage_error("--timeout needs " + kSecondsRange);
			}
			args.timeout = *timeout;
		} else if (word == "--user-info") {
			const std::string pair = value_of(i, word);
			const std::size_t equals = pair.find('=');
			if (equals == std::string::npos || equals == 0) {
				usage_error("--user-info needs NAME=VALUE");
			}
			args.user_info[pair.substr(0, equals)] = pair.substr(equals + 1);
		} else if (word == "--entity") {
			subscribe("entity", value_of(i, word));
		} else if (word == "--prop") {
			subscribe("prop", value_of(i, word));
		} else if (word == "--events") {
			subscribe("events", "");
		} else if (word == "--event") {
			subscribe("event", value_of(i, word));
		} else if (word == "--user-messages" || word == "--chat" || word == "--menus" || word == "--convars" ||
			word == "--prints") {
			subscribe(word.substr(2), "");
		} else if (word == "--stats") {
			subscribe("stats", value_of(i, word));
		} else if (word.rfind("--", 0) == 0) {
			usage_error("unknown option " + word);
		} else {
			positional.push_back(word);
		}
	}
	if (positional.empty()) {
		usage_error("a server address is needed");
	}
	if (args.tables.empty()) {
		usage_error("--tables is needed: a demo the server recorded");
	}
	args.address = positional.front();
	for (std::size_t i = 1; i < positional.size(); ++i) {
		ParsedCommand parsed = parse_command(positional[i]);
		if (!parsed.command) {
			usage_error(parsed.error);
		}
		args.commands.push_back(std::move(*parsed.command));
	}
	return args;
}

// ---------------------------------------------------------------- output

// Writes reports as JSON lines, or collects them for one document.
class Output {
public:
	explicit Output(bool document) : document_(document), json_(document ? buffer_ : std::cout) {
		if (document_) {
			json_.begin_object();
			json_.key("reports").begin_array();
		}
	}

	JsonWriter &begin(const char *type) {
		json_.begin_object();
		json_.key("type").value(type);
		return json_;
	}

	void end() {
		json_.end_object();
		if (!document_) {
			json_.end_line();
			std::cout.flush();
		}
	}

	// The last report: for a document, the document's end member.
	JsonWriter &begin_end() {
		if (document_) {
			json_.end_array();
			json_.key("end");
		}
		return begin("end");
	}

	void finish() {
		end();
		if (document_) {
			json_.end_object();
			json_.end_line();
			std::cout << buffer_.str();
			std::cout.flush();
		}
	}

private:
	bool document_;
	std::ostringstream buffer_;
	JsonWriter json_;
};

void write_stats(JsonWriter &json, const Stats &stats) {
	json.begin_object();
	json.key("packets_received").value(static_cast<std::int64_t>(stats.packets_received));
	json.key("bytes_received").value(static_cast<std::int64_t>(stats.bytes_received));
	json.key("packets_sent").value(static_cast<std::int64_t>(stats.packets_sent));
	json.key("bytes_sent").value(static_cast<std::int64_t>(stats.bytes_sent));
	json.key("packets_lost").value(static_cast<std::int64_t>(stats.packets_lost));
	json.key("packets_dropped").value(static_cast<std::int64_t>(stats.packets_dropped));
	json.key("reliable_transfers").value(static_cast<std::int64_t>(stats.reliable_transfers));
	json.key("entity_frames").value(static_cast<std::int64_t>(stats.entity_frames));
	json.key("level_changes").value(static_cast<std::int64_t>(stats.level_changes));
	json.key("seconds").value(static_cast<double>(stats.connected_for.count()) / 1000.0);
	json.end_object();
}

void write_event(Output &out, const Event &event) {
	struct Writer {
		Output &out;
		void operator()(const ServerInfoEvent &e) const {
			JsonWriter &json = out.begin("server_info");
			json.key("map").value(e.info.map_name);
			json.key("host_name").value(e.info.host_name);
			json.key("server_count").value(e.info.server_count);
			json.key("max_clients").value(static_cast<int>(e.info.max_clients));
			json.key("tick_interval").value(e.info.tick_interval);
			json.key("os").value(std::string(1, e.info.os));
			out.end();
		}
		void operator()(const InGameEvent &e) const {
			out.begin("in_game").key("tick").value(e.tick);
			out.end();
		}
		void operator()(const LevelChangeEvent &) const {
			out.begin("level_change");
			out.end();
		}
		void operator()(const DisconnectedEvent &e) const {
			JsonWriter &json = out.begin("disconnected");
			json.key("cause").value(to_string(e.cause));
			json.key("reason").value(e.reason);
			out.end();
		}
		void operator()(const EntityFrameEvent &e) const {
			JsonWriter &json = out.begin("frame");
			json.key("tick").value(e.tick);
			json.key("entities").begin_object();
			for (const EntityReport &entity : e.entities) {
				json.key(std::to_string(entity.index));
				if (!entity.present) {
					json.null();
					continue;
				}
				json.begin_object();
				json.key("class").value(entity.class_name);
				json.key("serial").value(entity.serial);
				json.key("props").begin_object();
				for (const PropReport &prop : entity.props) {
					json.key(prop.name);
					tfdemo::cli::write_prop_value(json, prop.value);
				}
				json.end_object();
				if (const auto tick = entity.simulation_tick; tick.has_value()) {
					json.key("simulation_tick").value(*tick);
				}
				json.end_object();
			}
			json.end_object();
			out.end();
		}
		void operator()(const GameEventReport &e) const {
			JsonWriter &json = out.begin("event");
			json.key("tick").value(e.tick);
			json.key("name").value(e.name);
			json.key("values");
			tfdemo::cli::write_game_event_values(json, e.values);
			out.end();
		}
		void operator()(const UserMessageEvent &e) const {
			JsonWriter &json = out.begin("user_message");
			json.key("tick").value(e.tick);
			tfdemo::cli::write_user_message_members(json, e.message);
			out.end();
		}
		void operator()(const ChatEvent &e) const {
			JsonWriter &json = out.begin("chat");
			json.key("tick").value(e.tick);
			json.key("kind").value(tfdemo::cli::chat_kind_name(e.line.kind));
			json.key("token").value(e.line.token);
			json.key("client").value(e.line.client);
			json.key("sender").value(e.line.sender);
			json.key("text").value(e.line.text);
			out.end();
		}
		void operator()(const MenuEvent &e) const {
			JsonWriter &json = out.begin("menu");
			json.key("tick").value(e.tick);
			json.key("text").value(e.text);
			json.key("keys").begin_array();
			for (int key = 1; key <= 10; ++key) {
				if (e.keys & (1u << (key - 1))) {
					json.value(key % 10);
				}
			}
			json.end_array();
			json.key("display_seconds").value(e.display_seconds);
			out.end();
		}
		void operator()(const ConVarsEvent &e) const {
			JsonWriter &json = out.begin("convars");
			json.key("tick").value(e.tick);
			json.key("convars").begin_object();
			for (const auto &convar : e.convars) {
				json.key(convar.name).value(convar.value);
			}
			json.end_object();
			out.end();
		}
		void operator()(const PrintEvent &e) const {
			JsonWriter &json = out.begin("print");
			json.key("tick").value(e.tick);
			json.key("text").value(e.text);
			out.end();
		}
		void operator()(const StatsEvent &e) const {
			JsonWriter &json = out.begin("stats");
			json.key("stats");
			write_stats(json, e.stats);
			out.end();
		}
	};
	std::visit(Writer{out}, event);
}

// ------------------------------------------------------------------ stdin

// Reads stdin's lines on a thread of its own, so that the session never
// waits for them. The thread shares its state, which outlives the reader
// object: it may still wait in getline when the session ends.
class StdinLines {
public:
	StdinLines() : shared_(std::make_shared<Shared>()) {
		std::thread([shared = shared_] {
			std::string line;
			while (std::getline(std::cin, line)) {
				if (!line.empty() && line.back() == '\r') {
					line.pop_back();
				}
				const std::lock_guard<std::mutex> lock(shared->mutex);
				shared->lines.push_back(line);
			}
			const std::lock_guard<std::mutex> lock(shared->mutex);
			shared->ended = true;
		}).detach();
	}

	std::deque<std::string> take() {
		const std::lock_guard<std::mutex> lock(shared_->mutex);
		return std::exchange(shared_->lines, {});
	}

	bool ended() {
		const std::lock_guard<std::mutex> lock(shared_->mutex);
		return shared_->ended && shared_->lines.empty();
	}

private:
	struct Shared {
		std::mutex mutex;
		std::deque<std::string> lines;
		bool ended = false;
	};
	std::shared_ptr<Shared> shared_;
};

std::atomic<bool> g_signalled{false};

extern "C" void on_signal(int) { g_signalled = true; }

// --------------------------------------------------------------- session

class Session {
public:
	Session(const Arguments &args, Output &out, Connection &connection)
		: args_(args), out_(out), connection_(connection), commands_(args.commands.begin(), args.commands.end()) {
		for (const Subscribe &subscribe : args.subscriptions) {
			apply(connection_.subscriptions(), subscribe);
		}
		if (args.stdin_commands) {
			stdin_ = std::make_unique<StdinLines>();
		}
	}

	Ending run() {
		const Clock::time_point started = Clock::now();
		for (;;) {
			for (const Event &event : connection_.poll(std::chrono::milliseconds(20))) {
				write_event(out_, event);
				if (std::holds_alternative<InGameEvent>(event)) {
					in_game_ = true;
				} else if (std::holds_alternative<LevelChangeEvent>(event)) {
					in_game_ = false;
				} else if (const auto *disconnected = std::get_if<DisconnectedEvent>(&event)) {
					return disconnected->cause == DisconnectCause::Timeout ? Ending::Timeout
						: disconnected->cause == DisconnectCause::Error    ? Ending::Error
																		   : Ending::Server;
				}
			}
			read_stdin();
			if (in_game_ && run_commands()) {
				return Ending::Quit;
			}
			if (g_signalled) {
				return Ending::Signal;
			}
			if (args_.seconds && Clock::now() - started >= *args_.seconds) {
				return Ending::Seconds;
			}
			if (stdin_ && stdin_->ended() && commands_.empty()) {
				return Ending::Stdin;
			}
		}
	}

private:
	void read_stdin() {
		if (!stdin_) {
			return;
		}
		for (const std::string &line : stdin_->take()) {
			if (line.empty()) {
				continue;
			}
			ParsedCommand parsed = parse_command(line);
			if (!parsed.command) {
				out_.begin("error").key("message").value(parsed.error);
				out_.end();
				continue;
			}
			commands_.push_back(std::move(*parsed.command));
		}
	}

	// Runs the commands that are due; true for quit.
	bool run_commands() {
		while (!commands_.empty() && Clock::now() >= next_command_) {
			Command command = std::move(commands_.front());
			commands_.pop_front();
			if (std::holds_alternative<Quit>(command)) {
				return true;
			}
			run(command);
		}
		return false;
	}

	// Runs a command and reports it once it ran, as a command line or, when
	// the connection refused it, an error line; the session goes on.
	void run(const Command &command) {
		const std::string text = text_of(command);
		std::optional<std::int64_t> entities;
		try {
			entities = perform(command);
		} catch (const tfnet::Error &error) {
			out_.begin("error").key("message").value(text + ": " + error.what());
			out_.end();
			return;
		}
		JsonWriter &json = out_.begin("command");
		json.key("command").value(text);
		if (entities) {
			json.key("entities").value(*entities);
		}
		out_.end();
	}

	// What a command does; the entities a dump wrote. A tfnet::Error when
	// the connection refuses it.
	std::optional<std::int64_t> perform(const Command &command) {
		if (const auto *say = std::get_if<Say>(&command)) {
			connection_.send_command("say \"" + say->text + "\"");
		} else if (const auto *raw = std::get_if<Raw>(&command)) {
			connection_.send_command(raw->command);
		} else if (const auto *wait = std::get_if<Wait>(&command)) {
			next_command_ = Clock::now() + wait->duration;
		} else if (const auto *dump = std::get_if<Dump>(&command)) {
			return write_dump(dump->file);
		} else if (const auto *subscribe = std::get_if<Subscribe>(&command)) {
			apply(connection_.subscriptions(), *subscribe);
		}
		return std::nullopt;
	}

	// The entities as `tfdemo entities` prints them; -1 when the file cannot
	// be written.
	std::int64_t write_dump(const std::string &file) {
		std::ofstream stream(file, std::ios::binary);
		if (!stream) {
			return -1;
		}
		const tfdemo::ParserState &state = connection_.state();
		JsonWriter json(stream);
		tfdemo::cli::write_entities_document(json, state, state.server_tick(), {});
		json.end_line();
		return stream ? static_cast<std::int64_t>(state.entities().size()) : -1;
	}

	const Arguments &args_;
	Output &out_;
	Connection &connection_;
	std::deque<Command> commands_;
	std::unique_ptr<StdinLines> stdin_;
	Clock::time_point next_command_ = Clock::now();
	bool in_game_ = false;
};

ConnectOptions connect_options_of(const Arguments &args) {
	ConnectOptions options;
	options.kind = ConnectionKind::Spectator;
	options.address = args.address;
	options.name = args.name;
	options.version = args.version;
	options.send_tables = read_send_tables(args.tables);
	options.user_info = args.user_info;
	options.timeout = args.timeout;
	return options;
}

}  // namespace

int main(int argc, char **argv) {
	const Arguments args = parse_arguments(argc, argv);
	// Failing to install them only leaves the default: the process ends.
	(void)std::signal(SIGINT, on_signal);
	(void)std::signal(SIGTERM, on_signal);
	Output out(args.document);
	Ending ending = Ending::Error;
	std::string message;
	std::optional<Connection> connection;
	try {
		connection.emplace(connect_options_of(args));
		JsonWriter &json = out.begin("connected");
		json.key("address").value(args.address);
		json.key("version").value(connection->version());
		out.end();
		ending = Session(args, out, *connection).run();
	} catch (const std::exception &error) {
		ending = Ending::Error;
		message = error.what();
	}
	if (connection && connection->phase() != Phase::Disconnected) {
		connection->disconnect(ending == Ending::Signal ? "Interrupted." : "Disconnect by user.");
	}
	JsonWriter &json = out.begin_end();
	json.key("reason").value(ending_name(ending));
	if (!message.empty()) {
		json.key("message").value(message);
	}
	if (connection) {
		json.key("stats");
		write_stats(json, connection->stats());
	}
	out.finish();
	if (!message.empty()) {
		std::cerr << "tfsourcetv: " << message << "\n";
	}
	if (args.stdin_commands) {
		// The stdin reader may still wait in getline, holding stdin's lock,
		// which the normal exit would wait for. Everything is written and the
		// server told, so the process ends right here.
		std::cout.flush();
		std::cerr.flush();
		(void)std::fflush(stdout);
		(void)std::fflush(stderr);
		std::_Exit(exit_code_of(ending));
	}
	return exit_code_of(ending);
}
