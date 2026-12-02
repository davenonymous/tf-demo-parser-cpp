// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// The commands of a session tool (tfsourcetv, tfplayer): what a command is, what it
// may do while it runs, the shared commands (say:, raw:, wait:, dump:,
// subscribe:, unsubscribe:, quit) and the numbers and subscriptions that
// options and commands take.
#pragma once

#include <chrono>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>

#include "json.hpp"
#include "session_output.hpp"
#include "tfnet/connection.hpp"

namespace tfdemo::cli {

// ---------------------------------------------------------------- numbers

// A number as written, in the classic locale: no leading whitespace, no '+'
// and no text after it.
std::optional<double> number_of(const std::string &text);
// Seconds from 0.001 (one millisecond) up to 24 hours, as milliseconds.
std::optional<std::chrono::milliseconds> duration_of(const std::string &text);
// What duration_of takes, for usage errors: "--seconds needs " + kSecondsRange.
inline const std::string kSecondsRange = "seconds from 0.001 to 86400";
// A whole decimal number that fits an int, nothing before or after it.
std::optional<int> integer_of(const std::string &text);
// The most milliseconds a command takes: 24 hours, tfnet::kMaxDuration.
inline const int kMaxMilliseconds = static_cast<int>(tfnet::kMaxDuration.count());
// Milliseconds as a whole decimal number (integer_of) from `minimum` up to
// kMaxMilliseconds.
std::optional<std::chrono::milliseconds> milliseconds_of(const std::string &text, int minimum);

// ---------------------------------------------------------- subscriptions

// A subscription to a source (entity, prop, events, event, user-messages,
// chat, menus, convars, prints, stats; a player's cvar-queries too) or its
// end, as an option or a subscribe: / unsubscribe: command names it. The
// entity "self" is a player's own entity.
struct Subscribe {
	bool on = true;
	std::string source;
	std::string argument;
};

// The subscription a subscribe: or unsubscribe: command names: its source
// up to the first space, its argument after it (empty without a space, or
// with nothing after it). std::nullopt for text that is neither command.
std::optional<Subscribe> subscription_of(const std::string &text);
// The text of the command that names the subscription: "subscribe:" or
// "unsubscribe:", the source and, if any, a space and the argument.
std::string command_text_of(const Subscribe &subscription);
// Why the subscription is none for a connection of this kind (a spectator
// has neither cvar-queries nor an entity self), or empty when it is one.
std::string check_subscription(
	const std::string &source, const std::string &argument, bool on, tfnet::ConnectionKind kind);
// Applies a checked subscription. An Error of kind Argument for one event
// unsubscribed while subscribed to all.
void apply_subscription(tfnet::Subscriptions &subscriptions, const Subscribe &subscription);

// --------------------------------------------------------------- commands

// What a command, or a tool's hook, may do while the session runs.
class SessionContext {
public:
	SessionContext(tfnet::Connection &connection, Output &out) : connection_(connection), out_(out) {}

	tfnet::Connection &connection() const noexcept { return connection_; }
	// Where a tool writes its own reports.
	Output &output() const noexcept { return out_; }

	// The next command runs no earlier than `delay` from now (wait:).
	void delay_next_command(std::chrono::milliseconds delay);
	bool next_command_due() const;
	// Ends the session with Ending::Quit once the running command returns.
	void quit() noexcept { quit_ = true; }
	bool quit_requested() const noexcept { return quit_; }

private:
	tfnet::Connection &connection_;
	Output &out_;
	std::chrono::steady_clock::time_point next_command_ = std::chrono::steady_clock::now();
	bool quit_ = false;
};

// The members a command's report gets after "command" (a dump's
// "entities"); empty for none.
using CommandMembers = std::function<void(JsonWriter &)>;

// A command that cannot run for a reason of the tool's own, not the
// connection's (menu: without a menu): the session reports it as an error
// line, as it does a tfnet::Error.
class CommandError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

// A parsed command, run in order once in game. Its report is a command line
// with its text, or an error line when running it throws a tfnet::Error or
// a CommandError. A command that quits gets no report.
struct Command {
	// The command as its command line prints it: as written, but with the
	// numbers of wait:, hold:, silence: and weapon: as whole numbers
	// ("wait:0100" is "wait:100"), and subscribe: and unsubscribe: without
	// a trailing space ("subscribe:menus " is "subscribe:menus").
	std::string text;
	std::function<CommandMembers(SessionContext &)> run;
};

// A command, or why the text is none.
struct ParsedCommand {
	std::optional<Command> command;
	std::string error;
};

// The shared commands: say:, raw:, wait:, dump:, subscribe:, unsubscribe:
// and quit, for a connection of this kind. std::nullopt for text that is
// none of them (no NUL in it).
std::optional<ParsedCommand> parse_shared_command(const std::string &text, tfnet::ConnectionKind kind);

}  // namespace tfdemo::cli
