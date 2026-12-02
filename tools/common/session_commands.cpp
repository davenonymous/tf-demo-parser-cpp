// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
#include "session_commands.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <locale>
#include <sstream>
#include <vector>

#include "values.hpp"

namespace tfdemo::cli {

using namespace tfnet;
using Clock = std::chrono::steady_clock;

namespace {

// The seconds the options and commands take: from 0.001 (one millisecond) up
// to 24 hours.
constexpr double kMinSeconds = 0.001;
const double kMaxSeconds = std::chrono::duration<double>(kMaxDuration).count();

const std::vector<std::string> kSourcesWithArgument = {"entity", "prop", "event", "stats"};
const std::vector<std::string> kSourcesWithout = {"events", "user-messages", "chat", "menus", "convars", "prints"};
// The sources only a player has.
const std::vector<std::string> kPlayerSourcesWithout = {"cvar-queries"};
// The entity selector of a player's own entity.
const std::string kSelf = "self";

bool contains(const std::vector<std::string> &names, const std::string &name) {
	return std::find(names.begin(), names.end(), name) != names.end();
}

EntitySelector selector_of(const std::string &text) {
	if (text == kSelf) {
		return EntitySelector::self();
	}
	if (const auto index = integer_of(text); index && *index >= 0) {
		return EntitySelector::index(*index);
	}
	return EntitySelector::of_class(text);
}

// The entities as `tfdemo entities` prints them; -1 when the file cannot be
// written.
std::int64_t write_dump(const ParserState &state, const std::string &file) {
	std::ofstream stream(file, std::ios::binary);
	if (!stream) {
		return -1;
	}
	JsonWriter json(stream);
	write_entities_document(json, state, state.server_tick(), {});
	json.end_line();
	return stream ? static_cast<std::int64_t>(state.entities().size()) : -1;
}

Command say_command(const std::string &text) {
	return {"say:" + text, [text](SessionContext &context) {
				context.connection().send_command("say \"" + text + "\"");
				return CommandMembers();
			}};
}

Command raw_command(const std::string &command) {
	return {"raw:" + command, [command](SessionContext &context) {
				context.connection().send_command(command);
				return CommandMembers();
			}};
}

Command wait_command(std::chrono::milliseconds duration) {
	return {"wait:" + std::to_string(duration.count()), [duration](SessionContext &context) {
				context.delay_next_command(duration);
				return CommandMembers();
			}};
}

Command dump_command(const std::string &file) {
	return {"dump:" + file, [file](SessionContext &context) {
				const std::int64_t entities = write_dump(context.connection().state(), file);
				return CommandMembers([entities](JsonWriter &json) { json.key("entities").value(entities); });
			}};
}

Command subscribe_command(const Subscribe &subscription) {
	return {command_text_of(subscription), [subscription](SessionContext &context) {
				apply_subscription(context.connection().subscriptions(), subscription);
				return CommandMembers();
			}};
}

Command quit_command() {
	return {"quit", [](SessionContext &context) {
				context.quit();
				return CommandMembers();
			}};
}

}  // namespace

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

std::optional<std::chrono::milliseconds> duration_of(const std::string &text) {
	const std::optional<double> seconds = number_of(text);
	if (!seconds || !std::isfinite(*seconds) || *seconds < kMinSeconds || *seconds > kMaxSeconds) {
		return std::nullopt;
	}
	return std::chrono::milliseconds(std::llround(*seconds * 1000.0));
}

std::optional<int> integer_of(const std::string &text) {
	int value = 0;
	const char *end = text.data() + text.size();
	const auto result = std::from_chars(text.data(), end, value);
	if (result.ec != std::errc() || result.ptr != end) {
		return std::nullopt;
	}
	return value;
}

std::optional<std::chrono::milliseconds> milliseconds_of(const std::string &text, int minimum) {
	const std::optional<int> milliseconds = integer_of(text);
	if (!milliseconds || *milliseconds < minimum || *milliseconds > kMaxMilliseconds) {
		return std::nullopt;
	}
	return std::chrono::milliseconds(*milliseconds);
}

std::optional<Subscribe> subscription_of(const std::string &text) {
	const std::size_t colon = text.find(':');
	if (colon == std::string::npos) {
		return std::nullopt;
	}
	const std::string prefix = text.substr(0, colon);
	if (prefix != "subscribe" && prefix != "unsubscribe") {
		return std::nullopt;
	}
	const std::string rest = text.substr(colon + 1);
	const std::size_t space = rest.find(' ');
	return Subscribe{
		prefix == "subscribe", rest.substr(0, space), space == std::string::npos ? "" : rest.substr(space + 1)};
}

std::string command_text_of(const Subscribe &subscription) {
	return (subscription.on ? "subscribe:" : "unsubscribe:") + subscription.source +
		(subscription.argument.empty() ? "" : " " + subscription.argument);
}

std::string check_subscription(const std::string &source, const std::string &argument, bool on, ConnectionKind kind) {
	const bool player_source = kind == ConnectionKind::Player && contains(kPlayerSourcesWithout, source);
	if (player_source || contains(kSourcesWithout, source)) {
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
	if (source == "entity" && argument == kSelf && kind != ConnectionKind::Player) {
		return "entity self is a player's own entity: a spectator has none";
	}
	return "";
}

void apply_subscription(Subscriptions &subscriptions, const Subscribe &subscription) {
	const std::string &argument = subscription.argument;
	const bool on = subscription.on;
	if (subscription.source == "entity") {
		on ? (void)subscriptions.entities.insert(selector_of(argument))
		   : (void)subscriptions.entities.erase(selector_of(argument));
	} else if (subscription.source == "prop") {
		auto &props = subscriptions.props;
		props.erase(std::remove(props.begin(), props.end(), argument), props.end());
		if (on) {
			props.push_back(argument);
		}
	} else if (subscription.source == "events") {
		subscriptions.subscribe_all_events(on);
	} else if (subscription.source == "event") {
		subscriptions.subscribe_event(argument, on);
	} else if (subscription.source == "user-messages") {
		subscriptions.user_messages = on;
	} else if (subscription.source == "chat") {
		subscriptions.chat = on;
	} else if (subscription.source == "menus") {
		subscriptions.menus = on;
	} else if (subscription.source == "convars") {
		subscriptions.convars = on;
	} else if (subscription.source == "prints") {
		subscriptions.prints = on;
	} else if (subscription.source == "cvar-queries") {
		subscriptions.cvar_queries = on;
	} else if (subscription.source == "stats") {
		// A checked subscription: on, its argument is a duration.
		subscriptions.subscribe_stats(on ? duration_of(argument) : std::nullopt);
	}
}

void SessionContext::delay_next_command(std::chrono::milliseconds delay) { next_command_ = Clock::now() + delay; }

bool SessionContext::next_command_due() const { return Clock::now() >= next_command_; }

std::optional<ParsedCommand> parse_shared_command(const std::string &text, ConnectionKind kind) {
	if (text == "quit") {
		return ParsedCommand{quit_command(), ""};
	}
	const std::size_t colon = text.find(':');
	if (colon == std::string::npos) {
		return std::nullopt;
	}
	const std::string prefix = text.substr(0, colon);
	const std::string rest = text.substr(colon + 1);
	if (prefix == "say") {
		return ParsedCommand{say_command(rest), ""};
	}
	if (prefix == "raw") {
		if (rest.empty()) {
			return ParsedCommand{std::nullopt, "raw: needs a command"};
		}
		return ParsedCommand{raw_command(rest), ""};
	}
	if (prefix == "wait") {
		const auto milliseconds = milliseconds_of(rest, 0);
		if (!milliseconds) {
			return ParsedCommand{std::nullopt,
				"wait: needs milliseconds from 0 to " + std::to_string(kMaxMilliseconds) + ", not \"" + rest + "\""};
		}
		return ParsedCommand{wait_command(*milliseconds), ""};
	}
	if (prefix == "dump") {
		if (rest.empty()) {
			return ParsedCommand{std::nullopt, "dump: needs a file"};
		}
		return ParsedCommand{dump_command(rest), ""};
	}
	if (const std::optional<Subscribe> subscription = subscription_of(text)) {
		const std::string error =
			check_subscription(subscription->source, subscription->argument, subscription->on, kind);
		if (!error.empty()) {
			return ParsedCommand{std::nullopt, prefix + ": " + error};
		}
		return ParsedCommand{subscribe_command(*subscription), ""};
	}
	return std::nullopt;
}

}  // namespace tfdemo::cli
