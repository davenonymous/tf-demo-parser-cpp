// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// The session machinery of the tools that connect to a server (tfsourcetv,
// tfplayer): the shared options, the command runner, commands on stdin, the
// end line, signals and exit codes. A tool describes itself in a Tool and
// adds its options, commands, reports and hooks with a SessionExtension;
// run_tool does the rest.
#pragma once

#include <chrono>
#include <istream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "session_commands.hpp"
#include "session_output.hpp"
#include "tfnet/connection.hpp"

namespace tfdemo::cli {

// What a tool is.
struct Tool {
	// The program's name: the prefix of its error messages, the name
	// --version-info prints and the default of --name.
	std::string name;
	// Printed with --help, and after a usage error.
	std::string usage;
	// The commands named when a text is none: "say:, raw:, ..., quit",
	// each a command of the tool (tests/server_tools_tests.cpp checks it).
	std::string command_list;
	tfnet::ConnectionKind kind = tfnet::ConnectionKind::Spectator;
};

// How a session ended; its end line's reason and the exit code.
enum class Ending { Seconds, Quit, Stdin, Server, Timeout, Error, Signal };

const char *ending_name(Ending ending) noexcept;
int exit_code_of(Ending ending) noexcept;

// A usage error: run_tool prints it with the usage and exits with 2.
class UsageError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

// The shared options, the server's address and the commands to run.
struct Arguments {
	std::string address;
	std::string tables;
	std::optional<std::chrono::milliseconds> seconds;
	bool stdin_commands = false;
	bool document = false;
	std::string name;
	std::optional<std::string> version;
	std::chrono::milliseconds timeout{30000};
	std::map<std::string, std::string> user_info;
	std::vector<Subscribe> subscriptions;
	std::vector<Command> commands;
};

// The words of the command line after the program, one at a time.
class OptionCursor {
public:
	OptionCursor(int argc, char **argv) : argc_(argc), argv_(argv) {}

	bool at_end() const noexcept { return index_ >= argc_; }
	// The option (or positional word) at hand.
	std::string word() const { return argv_[index_]; }
	// The word after it, taken: a UsageError "<option> needs a value" when
	// there is none.
	std::string value();
	// On to the next word.
	void advance() noexcept { ++index_; }

private:
	int argc_;
	char **argv_;
	int index_ = 1;
};

// What a tool adds to the shared session. Every hook does nothing by default.
class SessionExtension {
public:
	SessionExtension() = default;
	SessionExtension(const SessionExtension &) = delete;
	SessionExtension &operator=(const SessionExtension &) = delete;
	virtual ~SessionExtension() = default;

	// An option of the tool, or a shared one it takes over (to refuse it or
	// to read it otherwise), asked before the shared ones: true when it took
	// options.word(), with options.value() for its value. A UsageError for
	// a value it refuses.
	virtual bool take_option(OptionCursor &options) {
		(void)options;
		return false;
	}
	// After every option, the address and the commands: a UsageError for
	// what the tool refuses of its options together.
	virtual void check_arguments() {}
	// A command of the tool, or a shared one it takes over, asked before the
	// shared ones (text without NUL): std::nullopt for text that is none of
	// its commands. A command that delays the next one calls
	// SessionContext::delay_next_command when it runs.
	virtual std::optional<ParsedCommand> parse_command(const std::string &text) const {
		(void)text;
		return std::nullopt;
	}
	// The connection's options beyond the shared ones (kind, address, name,
	// version, send tables, user info, timeout), which it may change.
	virtual void configure(tfnet::ConnectOptions &options) const { (void)options; }
	// Once, when the session starts on its connection: after the shared
	// subscriptions, before the first poll. The connection's subscriptions
	// last for the whole connection, also across level changes.
	virtual void on_connected(SessionContext &context) { (void)context; }
	// An event, asked before the shared report (write_event): true when the
	// tool took care of it, by writing a report of its own (starting with
	// context.output().begin(type)) or by leaving it unreported; false for
	// the shared report.
	virtual bool handle_event(SessionContext &context, const tfnet::Event &event) {
		(void)context;
		(void)event;
		return false;
	}
	// After the event's report, before the session acts on it: after an
	// in_game it runs before the next command.
	virtual void on_event(SessionContext &context, const tfnet::Event &event) {
		(void)context;
		(void)event;
	}
	// Once per round of the session (about every 20 milliseconds), after the
	// events and stdin, before the commands that are due.
	virtual void on_poll(SessionContext &context) { (void)context; }
};

// The text of --help or --version-info, printed instead of a session.
struct InfoRequest {
	std::string text;
};

// Parses the command line: the arguments of a session, or what to print
// instead. A UsageError for one the tool refuses.
std::variant<Arguments, InfoRequest> parse_arguments(
	const Tool &tool, SessionExtension &extension, int argc, char **argv);
// A command of the tool or a shared one, or why the text is none.
ParsedCommand parse_command(const Tool &tool, const SessionExtension &extension, const std::string &text);

// Runs a session on a connection that has not been polled yet: the
// commands of `arguments` and of `command_lines` (one per line; nullptr for
// none) once in game, paused during a level change, with every event
// reported to `out`, until it ends. With command lines, the session ends
// when they ended, every command read ran and the delay of the last one
// (wait:, or a tool's command that delays the next) ran out. The stream is
// read on a thread of its own, which may still wait for a line after the
// session ended: it must outlive that thread (std::cin), or have ended
// before the session did. A tfnet::Error when the connection fails.
Ending run_session(const Tool &tool, SessionExtension &extension, const Arguments &arguments, Output &out,
	tfnet::Connection &connection, std::istream *command_lines);

// The whole program: parses the command line, connects, runs the session
// and prints its end. The exit code: 2 for a usage error, 0 for --help and
// --version-info, else exit_code_of the ending.
int run_tool(const Tool &tool, SessionExtension &extension, int argc, char **argv);

}  // namespace tfdemo::cli
