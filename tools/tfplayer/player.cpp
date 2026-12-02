// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
#include "player.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>

#include "tfdemo/client_messages.hpp"

namespace tfdemo::cli {

using namespace tfnet;
using Clock = std::chrono::steady_clock;

namespace {

struct ButtonName {
	const char *name;
	std::uint32_t bit;
};

// tfdemo::Button's names in lower case, in the order of their bits.
constexpr std::array<ButtonName, 26> kButtonNames = {{
	{"attack", Button::Attack},
	{"jump", Button::Jump},
	{"duck", Button::Duck},
	{"forward", Button::Forward},
	{"back", Button::Back},
	{"use", Button::Use},
	{"cancel", Button::Cancel},
	{"left", Button::Left},
	{"right", Button::Right},
	{"moveleft", Button::MoveLeft},
	{"moveright", Button::MoveRight},
	{"attack2", Button::Attack2},
	{"run", Button::Run},
	{"reload", Button::Reload},
	{"alt1", Button::Alt1},
	{"alt2", Button::Alt2},
	{"score", Button::Score},
	{"speed", Button::Speed},
	{"walk", Button::Walk},
	{"zoom", Button::Zoom},
	{"weapon1", Button::Weapon1},
	{"weapon2", Button::Weapon2},
	{"bullrush", Button::BullRush},
	{"grenade1", Button::Grenade1},
	{"grenade2", Button::Grenade2},
	{"attack3", Button::Attack3},
}};

const std::map<std::string, CvarStatus> kCvarStatuses = {
	{"not_found", CvarStatus::NotFound},
	{"not_valid", CvarStatus::NotValid},
	{"protected", CvarStatus::Protected},
	{"unanswered", CvarStatus::Unanswered},
};

const std::vector<std::string> kTeams = {"red", "blue", "spectator", "auto"};
// The classes as --class names them, and as joinclass takes them.
const std::map<std::string, std::string> kClasses = {
	{"scout", "scout"},
	{"soldier", "soldier"},
	{"pyro", "pyro"},
	{"demoman", "demoman"},
	{"heavy", "heavyweapons"},
	{"engineer", "engineer"},
	{"medic", "medic"},
	{"sniper", "sniper"},
	{"spy", "spy"},
	{"random", "random"},
};

// The view angles look: takes, in degrees.
constexpr float kMaxPitch = 90.0f;
constexpr float kMaxYaw = 360.0f;
// The largest movement move: takes, in each direction.
constexpr float kMaxMovement = 10000.0f;

// The parts of text between `separator`s.
std::vector<std::string> split(const std::string &text, char separator) {
	std::vector<std::string> parts;
	std::size_t start = 0;
	for (std::size_t end = text.find(separator); end != std::string::npos; end = text.find(separator, start)) {
		parts.push_back(text.substr(start, end - start));
		start = end + 1;
	}
	parts.push_back(text.substr(start));
	return parts;
}

float float_in_range(const std::string &text, float limit, const char *what) {
	const std::optional<double> number = number_of(text);
	if (!number || !std::isfinite(*number) || std::fabs(*number) > limit) {
		throw BadValue(std::string(what) + " must be a number from " + std::to_string(-static_cast<int>(limit)) +
			" to " + std::to_string(static_cast<int>(limit)) + ", not \"" + text + "\"");
	}
	return static_cast<float>(*number);
}

// The milliseconds of hold: and silence:, from 1 up to 24 hours.
std::chrono::milliseconds positive_milliseconds_of(const std::string &text) {
	const std::optional<std::chrono::milliseconds> milliseconds = milliseconds_of(text, 1);
	if (!milliseconds) {
		throw BadValue("needs milliseconds from 1 to " + std::to_string(kMaxMilliseconds) + ", not \"" + text + "\"");
	}
	return *milliseconds;
}

// A command that runs `action` and reports nothing beyond its text.
template <class Action>
Command command_of(std::string text, Action action) {
	return {std::move(text), [action](SessionContext &context) {
				action(context);
				return CommandMembers();
			}};
}

// tfplayer's command of this prefix; std::nullopt for a prefix that is none
// of them. A BadValue for an argument it refuses.
std::optional<Command> player_command(PlayerState &state, const std::string &prefix, const std::string &rest) {
	if (prefix == "buttons") {
		const std::uint32_t buttons = buttons_of(rest);
		return command_of(
			"buttons:" + rest, [&state, buttons](SessionContext &context) { state.hold_buttons(context, buttons); });
	}
	if (prefix == "hold") {
		const std::size_t colon = rest.rfind(':');
		if (colon == std::string::npos) {
			throw BadValue("needs BUTTONS:MS");
		}
		const std::uint32_t buttons = buttons_of(rest.substr(0, colon));
		const std::chrono::milliseconds duration = positive_milliseconds_of(rest.substr(colon + 1));
		return command_of("hold:" + rest.substr(0, colon) + ":" + std::to_string(duration.count()),
			[&state, buttons, duration](SessionContext &context) { state.hold_for(context, buttons, duration); });
	}
	if (prefix == "look") {
		const std::vector<std::string> angles = split(rest, ':');
		if (angles.size() != 2) {
			throw BadValue("needs PITCH:YAW");
		}
		const float pitch = float_in_range(angles[0], kMaxPitch, "the pitch");
		const float yaw = float_in_range(angles[1], kMaxYaw, "the yaw");
		return command_of(
			"look:" + rest, [&state, pitch, yaw](SessionContext &context) { state.look(context, pitch, yaw); });
	}
	if (prefix == "move") {
		if (rest.empty()) {
			return command_of("move:", [&state](SessionContext &context) { state.move(context, std::nullopt); });
		}
		const std::vector<std::string> parts = split(rest, ':');
		if (parts.size() != 3) {
			throw BadValue("needs FORWARD:SIDE:UP, or nothing for the movement of the buttons");
		}
		const tfdemo::Vector movement{float_in_range(parts[0], kMaxMovement, "the forward movement"),
			float_in_range(parts[1], kMaxMovement, "the side movement"),
			float_in_range(parts[2], kMaxMovement, "the up movement")};
		return command_of(
			"move:" + rest, [&state, movement](SessionContext &context) { state.move(context, movement); });
	}
	if (prefix == "weapon") {
		const std::optional<int> index = integer_of(rest);
		if (!index || *index < 1 || *index >= tfdemo::kMaxEdicts) {
			throw BadValue("needs a weapon's entity index from 1 to " + std::to_string(tfdemo::kMaxEdicts - 1) +
				", not \"" + rest + "\"");
		}
		const int weapon_index = *index;
		return command_of("weapon:" + std::to_string(weapon_index),
			[&state, weapon_index](SessionContext &context) { state.select_weapon(context, weapon_index); });
	}
	if (prefix == "menu") {
		if (rest.empty()) {
			throw BadValue("needs the text of an item");
		}
		return command_of(
			"menu:" + rest, [&state, rest](SessionContext &context) { state.choose_menu_item(context, rest); });
	}
	if (prefix == "cvar") {
		auto answer = cvar_answer_of(rest);
		return command_of("cvar:" + rest, [answer = std::move(answer)](SessionContext &context) {
			context.connection().set_cvar_answer(answer.first, answer.second);
		});
	}
	if (prefix == "silence") {
		const std::chrono::milliseconds duration = positive_milliseconds_of(rest);
		return command_of("silence:" + std::to_string(duration.count()), [duration](SessionContext &context) {
			context.connection().silence(duration);
			context.delay_next_command(duration);
		});
	}
	return std::nullopt;
}

// The button of a lower case name; null for none.
const ButtonName *button_named(const std::string &name) {
	for (const ButtonName &button : kButtonNames) {
		if (name == button.name) {
			return &button;
		}
	}
	return nullptr;
}

}  // namespace

std::uint32_t buttons_of(const std::string &text) {
	if (text.empty()) {
		throw BadValue("needs buttons, such as forward+jump");
	}
	std::uint32_t buttons = 0;
	for (const std::string &name : split(text, '+')) {
		const ButtonName *const found = button_named(name);
		if (!found) {
			throw BadValue("unknown button \"" + name + "\"");
		}
		buttons |= found->bit;
	}
	return buttons;
}

std::vector<std::string> button_names_of(std::uint32_t buttons) {
	std::vector<std::string> names;
	for (const ButtonName &button : kButtonNames) {
		if (buttons & button.bit) {
			names.emplace_back(button.name);
		}
	}
	return names;
}

std::pair<std::string, CvarAnswer> cvar_answer_of(const std::string &text) {
	const std::size_t separator = text.find_first_of("=:");
	if (separator == std::string::npos || separator == 0) {
		throw BadValue("needs NAME=VALUE or NAME:STATUS, not \"" + text + "\"");
	}
	const std::string name = text.substr(0, separator);
	const std::string rest = text.substr(separator + 1);
	if (text[separator] == '=') {
		return {name, CvarAnswer(rest)};
	}
	const auto status = kCvarStatuses.find(rest);
	if (status == kCvarStatuses.end()) {
		throw BadValue("unknown status \"" + rest + "\" (not_found, not_valid, protected, unanswered)");
	}
	return {name, CvarAnswer(status->second)};
}

std::uint64_t steam_id_of(const std::string &text) {
	std::uint64_t id = 0;
	const char *end = text.data() + text.size();
	const auto result = std::from_chars(text.data(), end, id);
	const auto universe = id >> 56;
	const auto account_type = (id >> 52) & 0xF;
	const auto account = id & 0xFFFFFFFFu;
	const bool individual = universe >= 1 && universe <= 4 && account_type == 1 && account != 0;
	if (result.ec != std::errc() || result.ptr != end || !individual) {
		throw BadValue("needs an individual account's SteamID64, such as 76561197960265729, not \"" + text + "\"");
	}
	return id;
}

// ------------------------------------------------------------ PlayerState

void PlayerState::hold_buttons(SessionContext &context, std::uint32_t buttons) {
	buttons_ = buttons;
	apply(context);
}

void PlayerState::look(SessionContext &context, float pitch, float yaw) {
	pitch_ = pitch;
	yaw_ = yaw;
	apply(context);
}

void PlayerState::move(SessionContext &context, std::optional<tfdemo::Vector> movement) {
	movement_ = movement;
	apply(context);
}

void PlayerState::hold_for(SessionContext &context, std::uint32_t buttons, std::chrono::milliseconds duration) {
	hold_ = Hold{buttons, Clock::now() + duration};
	apply(context);
	context.delay_next_command(duration);
}

void PlayerState::select_weapon(SessionContext &context, int weapon_index) {
	Controls controls = controls_of(held_now());
	controls.weapon_select = weapon_index;
	context.connection().set_controls(controls);
}

void PlayerState::on_poll(SessionContext &context) {
	if (!hold_ || Clock::now() < hold_->until) {
		return;
	}
	hold_.reset();
	apply(context);
}

void PlayerState::choose_menu_item(SessionContext &context, const std::string &text) {
	if (!menu_) {
		throw CommandError("no menu to choose from");
	}
	const auto &items = menu_->items;
	const auto item = std::find_if(items.begin(), items.end(), [&text](const MenuItem &candidate) {
		return candidate.selectable && candidate.text.find(text) != std::string::npos;
	});
	if (item == items.end()) {
		throw CommandError("no item of the last menu that can be chosen contains \"" + text + "\"");
	}
	// The tenth item's key is 0; menuselect counts it as 10.
	const int slot = item->key == 0 ? 10 : item->key;
	context.connection().send_command("menuselect " + std::to_string(slot));
	menu_.reset();
}

Controls PlayerState::controls_of(const Held &held) {
	Controls controls;
	controls.buttons = held.buttons;
	controls.view_angles = tfdemo::Vector{held.pitch, held.yaw, 0.0f};
	controls.movement = held.movement;
	return controls;
}

PlayerState::Held PlayerState::held_now() const {
	return Held{buttons_ | (hold_ ? hold_->buttons : 0u), pitch_, yaw_, movement_};
}

void PlayerState::apply(SessionContext &context) {
	const Held held = held_now();
	context.connection().set_controls(controls_of(held));
	if (held == reported_) {
		return;
	}
	reported_ = held;
	JsonWriter &json = context.output().begin("controls");
	json.key("buttons").begin_array();
	for (const std::string &name : button_names_of(held.buttons)) {
		json.value(name);
	}
	json.end_array();
	json.key("button_bits").value(static_cast<std::int64_t>(held.buttons));
	json.key("pitch").value(held.pitch);
	json.key("yaw").value(held.yaw);
	json.key("movement");
	if (held.movement) {
		json.begin_array().value(held.movement->x).value(held.movement->y).value(held.movement->z).end_array();
	} else {
		json.null();
	}
	context.output().end();
}

// -------------------------------------------------------- PlayerExtension

bool PlayerExtension::take_option(OptionCursor &options) {
	const std::string option = options.word();
	try {
		if (option == "--password") {
			password_ = options.value();
		} else if (option == "--steam-id") {
			steam_id_ = steam_id_of(options.value());
		} else if (option == "--cvar") {
			auto answer = cvar_answer_of(options.value());
			cvar_answers_[answer.first] = std::move(answer.second);
		} else if (option == "--menus") {
			state_.report_menus(true);
		} else if (option == "--team") {
			const std::string team = options.value();
			if (std::find(kTeams.begin(), kTeams.end(), team) == kTeams.end()) {
				throw BadValue("needs red, blue, spectator or auto, not \"" + team + "\"");
			}
			team_ = team;
		} else if (option == "--class") {
			const std::string name = options.value();
			const auto found = kClasses.find(name);
			if (found == kClasses.end()) {
				throw BadValue("needs scout, soldier, pyro, demoman, heavy, engineer, medic, sniper, spy or random, "
							   "not \"" +
					name + "\"");
			}
			class_ = found->second;
		} else {
			return false;
		}
	} catch (const BadValue &error) {
		throw UsageError(option + " " + error.what());
	}
	return true;
}

void PlayerExtension::check_arguments() {
	if (class_ && team_ == "spectator") {
		throw UsageError("--class needs a team to play in: a spectator has no class");
	}
}

std::optional<ParsedCommand> PlayerExtension::parse_command(const std::string &text) const {
	if (text == "release") {
		return ParsedCommand{
			command_of("release", [&state = state_](SessionContext &context) { state.hold_buttons(context, 0); }), ""};
	}
	if (const std::optional<Subscribe> subscription = subscription_of(text);
		subscription && subscription->source == "menus" && subscription->argument.empty()) {
		return ParsedCommand{command_of(command_text_of(*subscription),
								 [&state = state_, on = subscription->on](SessionContext &context) {
									 (void)context;
									 state.report_menus(on);
								 }),
			""};
	}
	const std::size_t colon = text.find(':');
	if (colon == std::string::npos) {
		return std::nullopt;
	}
	const std::string prefix = text.substr(0, colon);
	try {
		std::optional<Command> command = player_command(state_, prefix, text.substr(colon + 1));
		if (!command) {
			return std::nullopt;
		}
		return ParsedCommand{std::move(command), ""};
	} catch (const BadValue &error) {
		return ParsedCommand{std::nullopt, prefix + ": " + error.what()};
	}
}

void PlayerExtension::configure(ConnectOptions &options) const {
	options.password = password_;
	if (steam_id_) {
		options.steam_id = *steam_id_;
	}
	options.cvar_answers = cvar_answers_;
}

void PlayerExtension::on_event(SessionContext &context, const Event &event) {
	if (std::holds_alternative<InGameEvent>(event)) {
		join(context);
	} else if (const auto *menu = std::get_if<MenuEvent>(&event)) {
		state_.remember_menu(*menu);
	} else if (std::holds_alternative<LevelChangeEvent>(event)) {
		state_.forget_menu();
	}
}

void PlayerExtension::on_connected(SessionContext &context) { context.connection().subscriptions().menus = true; }

bool PlayerExtension::handle_event(SessionContext &context, const Event &event) {
	(void)context;
	return std::holds_alternative<MenuEvent>(event) && !state_.menus_reported();
}

void PlayerExtension::on_poll(SessionContext &context) { state_.on_poll(context); }

void PlayerExtension::join(SessionContext &context) const {
	const auto send = [&context](const std::string &command) {
		context.connection().send_command(command);
		context.output().begin("command").key("command").value("raw:" + command);
		context.output().end();
	};
	if (team_) {
		send("jointeam " + *team_);
	}
	if (class_) {
		send("joinclass " + *class_);
	}
}

}  // namespace tfdemo::cli
