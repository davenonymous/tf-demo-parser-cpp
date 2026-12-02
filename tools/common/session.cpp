// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
#include "session.hpp"

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "tfdemo/version.hpp"

namespace tfdemo::cli {

using namespace tfnet;
using Clock = std::chrono::steady_clock;

namespace {

// Reads a stream's lines (stdin's) on a thread of its own, so that the
// session never waits for them. The thread shares its state, which outlives
// the reader object: it may still wait in getline when the session ends.
class CommandLines {
public:
	explicit CommandLines(std::istream &stream) : shared_(std::make_shared<Shared>()) {
		std::thread([shared = shared_, &stream] {
			std::string line;
			while (std::getline(stream, line)) {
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

// Runs the commands once in game, paused during a level change, until the
// session ends.
class Session {
public:
	Session(const Tool &tool, SessionExtension &extension, const Arguments &args, Output &out, Connection &connection,
		std::istream *command_lines)
		: tool_(tool), extension_(extension), args_(args), context_(connection, out),
		  commands_(args.commands.begin(), args.commands.end()) {
		for (const Subscribe &subscription : args.subscriptions) {
			apply_subscription(connection.subscriptions(), subscription);
		}
		if (command_lines) {
			lines_ = std::make_unique<CommandLines>(*command_lines);
		}
	}

	Ending run() {
		const Clock::time_point started = Clock::now();
		extension_.on_connected(context_);
		for (;;) {
			for (const Event &event : context_.connection().poll(std::chrono::milliseconds(20))) {
				if (!extension_.handle_event(context_, event)) {
					write_event(context_.output(), event);
				}
				extension_.on_event(context_, event);
				if (std::holds_alternative<InGameEvent>(event)) {
					in_game_ = true;
				} else if (std::holds_alternative<LevelChangeEvent>(event)) {
					in_game_ = false;
				} else if (const auto *disconnected = std::get_if<DisconnectedEvent>(&event)) {
					return ending_of(disconnected->cause);
				}
			}
			read_command_lines();
			extension_.on_poll(context_);
			if (in_game_ && run_commands()) {
				return Ending::Quit;
			}
			if (g_signalled) {
				return Ending::Signal;
			}
			if (args_.seconds && Clock::now() - started >= *args_.seconds) {
				return Ending::Seconds;
			}
			if (lines_ && lines_->ended() && commands_.empty() && context_.next_command_due()) {
				return Ending::Stdin;
			}
		}
	}

private:
	static Ending ending_of(DisconnectCause cause) {
		if (cause == DisconnectCause::Timeout) {
			return Ending::Timeout;
		}
		return cause == DisconnectCause::Error ? Ending::Error : Ending::Server;
	}

	void read_command_lines() {
		if (!lines_) {
			return;
		}
		for (const std::string &line : lines_->take()) {
			if (line.empty()) {
				continue;
			}
			ParsedCommand parsed = parse_command(tool_, extension_, line);
			if (!parsed.command) {
				context_.output().begin("error").key("message").value(parsed.error);
				context_.output().end();
				continue;
			}
			commands_.push_back(std::move(*parsed.command));
		}
	}

	// Runs the commands that are due; true for quit.
	bool run_commands() {
		while (!commands_.empty() && context_.next_command_due()) {
			Command command = std::move(commands_.front());
			commands_.pop_front();
			run(command);
			if (context_.quit_requested()) {
				return true;
			}
		}
		return false;
	}

	// Runs a command and reports it once it ran, as a command line or, when
	// the connection or the command refused it, an error line; the session
	// goes on. A command that quits gets no report.
	void run(const Command &command) {
		CommandMembers members;
		try {
			members = command.run(context_);
		} catch (const tfnet::Error &error) {
			report_refusal(command, error);
			return;
		} catch (const CommandError &error) {
			report_refusal(command, error);
			return;
		}
		if (context_.quit_requested()) {
			return;
		}
		Output &out = context_.output();
		JsonWriter &json = out.begin("command");
		json.key("command").value(command.text);
		if (members) {
			members(json);
		}
		out.end();
	}

	void report_refusal(const Command &command, const std::exception &error) {
		Output &out = context_.output();
		out.begin("error").key("message").value(command.text + ": " + error.what());
		out.end();
	}

	const Tool &tool_;
	SessionExtension &extension_;
	const Arguments &args_;
	SessionContext context_;
	std::deque<Command> commands_;
	std::unique_ptr<CommandLines> lines_;
	bool in_game_ = false;
};

ConnectOptions connect_options_of(const Tool &tool, const SessionExtension &extension, const Arguments &args) {
	ConnectOptions options;
	options.kind = tool.kind;
	options.address = args.address;
	options.name = args.name;
	options.version = args.version;
	options.send_tables = read_send_tables(args.tables);
	options.user_info = args.user_info;
	options.timeout = args.timeout;
	extension.configure(options);
	return options;
}

// Connects, runs the session and prints its end.
Ending connect_and_run(const Tool &tool, SessionExtension &extension, const Arguments &args) {
	// Failing to install them only leaves the default: the process ends.
	(void)std::signal(SIGINT, on_signal);
	(void)std::signal(SIGTERM, on_signal);
	Output out(args.document);
	Ending ending = Ending::Error;
	std::string message;
	std::optional<Connection> connection;
	try {
		connection.emplace(connect_options_of(tool, extension, args));
		JsonWriter &json = out.begin("connected");
		json.key("address").value(args.address);
		json.key("version").value(connection->version());
		out.end();
		ending = run_session(tool, extension, args, out, *connection, args.stdin_commands ? &std::cin : nullptr);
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
		std::cerr << tool.name << ": " << message << "\n";
	}
	return ending;
}

}  // namespace

const char *ending_name(Ending ending) noexcept {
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

int exit_code_of(Ending ending) noexcept {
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

std::string OptionCursor::value() {
	if (index_ + 1 >= argc_) {
		throw UsageError(word() + " needs a value");
	}
	return argv_[++index_];
}

std::variant<Arguments, InfoRequest> parse_arguments(
	const Tool &tool, SessionExtension &extension, int argc, char **argv) {
	Arguments args;
	args.name = tool.name;
	std::vector<std::string> positional;
	const auto subscribe = [&args, &tool](const std::string &source, const std::string &argument) {
		const std::string error = check_subscription(source, argument, true, tool.kind);
		if (!error.empty()) {
			throw UsageError(error);
		}
		args.subscriptions.push_back(Subscribe{true, source, argument});
	};
	const auto duration_option = [](OptionCursor &options) {
		const std::string option = options.word();
		const auto duration = duration_of(options.value());
		if (!duration) {
			throw UsageError(option + " needs " + kSecondsRange);
		}
		return *duration;
	};
	for (OptionCursor options(argc, argv); !options.at_end(); options.advance()) {
		const std::string word = options.word();
		if (extension.take_option(options)) {
			continue;
		}
		if (word == "-h" || word == "--help") {
			return InfoRequest{tool.usage};
		} else if (word == "--version-info") {
			return InfoRequest{tool.name + " " + TFDEMO_VERSION_STRING + "\n"};
		} else if (word == "--tables") {
			args.tables = options.value();
		} else if (word == "--seconds") {
			args.seconds = duration_option(options);
		} else if (word == "--stdin") {
			args.stdin_commands = true;
		} else if (word == "--document") {
			args.document = true;
		} else if (word == "--name") {
			args.name = options.value();
		} else if (word == "--version") {
			args.version = options.value();
		} else if (word == "--timeout") {
			args.timeout = duration_option(options);
		} else if (word == "--user-info") {
			const std::string pair = options.value();
			const std::size_t equals = pair.find('=');
			if (equals == std::string::npos || equals == 0) {
				throw UsageError("--user-info needs NAME=VALUE");
			}
			args.user_info[pair.substr(0, equals)] = pair.substr(equals + 1);
		} else if (word == "--entity" || word == "--prop" || word == "--event" || word == "--stats") {
			subscribe(word.substr(2), options.value());
		} else if (word == "--events" || word == "--user-messages" || word == "--chat" || word == "--menus" ||
			word == "--convars" || word == "--prints" ||
			(word == "--cvar-queries" && tool.kind == ConnectionKind::Player)) {
			subscribe(word.substr(2), "");
		} else if (word.rfind("--", 0) == 0) {
			throw UsageError("unknown option " + word);
		} else {
			positional.push_back(word);
		}
	}
	if (positional.empty()) {
		throw UsageError("a server address is needed");
	}
	if (args.tables.empty()) {
		throw UsageError("--tables is needed: a demo the server recorded");
	}
	args.address = positional.front();
	for (std::size_t i = 1; i < positional.size(); ++i) {
		ParsedCommand parsed = parse_command(tool, extension, positional[i]);
		if (!parsed.command) {
			throw UsageError(parsed.error);
		}
		args.commands.push_back(std::move(*parsed.command));
	}
	extension.check_arguments();
	return args;
}

ParsedCommand parse_command(const Tool &tool, const SessionExtension &extension, const std::string &text) {
	if (text.find('\0') != std::string::npos) {
		return {std::nullopt, "a command holds a NUL"};
	}
	if (std::optional<ParsedCommand> parsed = extension.parse_command(text)) {
		return std::move(*parsed);
	}
	if (std::optional<ParsedCommand> parsed = parse_shared_command(text, tool.kind)) {
		return std::move(*parsed);
	}
	const std::size_t colon = text.find(':');
	if (colon == std::string::npos) {
		return {std::nullopt, "not a command: \"" + text + "\" (" + tool.command_list + ")"};
	}
	return {std::nullopt, "unknown command \"" + text.substr(0, colon) + ":\""};
}

Ending run_session(const Tool &tool, SessionExtension &extension, const Arguments &arguments, Output &out,
	Connection &connection, std::istream *command_lines) {
	return Session(tool, extension, arguments, out, connection, command_lines).run();
}

int run_tool(const Tool &tool, SessionExtension &extension, int argc, char **argv) {
	Arguments arguments;
	try {
		auto parsed = parse_arguments(tool, extension, argc, argv);
		if (const auto *info = std::get_if<InfoRequest>(&parsed)) {
			std::cout << info->text;
			return 0;
		}
		arguments = std::move(std::get<Arguments>(parsed));
	} catch (const UsageError &error) {
		std::cerr << tool.name << ": " << error.what() << "\n\n" << tool.usage;
		return 2;
	}
	const Ending ending = connect_and_run(tool, extension, arguments);
	if (arguments.stdin_commands) {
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

}  // namespace tfdemo::cli
